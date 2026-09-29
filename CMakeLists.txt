# Recompiled ProVoice engine (FBVTV32.DLL) and its test programs.
#
#   cmake -S . -B cmake-build -G Ninja
#   cmake --build cmake-build
#
# Needs a 32-bit MinGW-w64 toolchain (GCC or Clang): the engine is x86-only
# and uses GCC inline assembly.  The generated sources (include/globals.h,
# standalone/*) are checked in; to regenerate them from the original DLL,
# configure with -DFBV_ORIGINAL_DLL=path/to/Fbvtv32.dll and build `regen`.
cmake_minimum_required(VERSION 3.16)
project(ProVoice LANGUAGES C RC)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "FBVTV32 is a 32-bit DLL: use an i686 MinGW-w64 toolchain")
endif()
if(NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    message(FATAL_ERROR "FBVTV32 needs GCC or Clang (MinGW-w64); MSVC is not supported")
endif()

option(FBV_BUILD_TESTS "Build the test programs (fbvtest, playtest, pausetest, speak, voicetest)" ON)
set(FBV_ORIGINAL_DLL "" CACHE FILEPATH "Original Fbvtv32.dll, for the `regen` target")

# the flags the engine was verified with (build.sh), whatever the build type
set(FBV_CFLAGS -O2 -Wall -Wno-unused-function -Wno-pointer-sign)

# ---- the engine
file(GLOB FBV_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/*.c)
add_library(fbvtv32 SHARED
    ${FBV_SOURCES}
    standalone/globals.c
    standalone/fbvtv32.def
    standalone/fbvtv32.rc)
set_target_properties(fbvtv32 PROPERTIES OUTPUT_NAME FBVTV32 PREFIX "" SUFFIX ".DLL")
# (C only: windres cannot take an -I path containing spaces)
target_include_directories(fbvtv32 PRIVATE $<$<COMPILE_LANGUAGE:C>:${CMAKE_SOURCE_DIR}/include>)
target_compile_options(fbvtv32 PRIVATE ${FBV_CFLAGS})
# Base 0x10000000 is required: two data tables hold pointer bytes of the
# original image (see src/ctype.c, src/data.c).
target_link_options(fbvtv32 PRIVATE -Wl,--image-base,0x10000000 -static-libgcc -s)
target_link_libraries(fbvtv32 PRIVATE winmm)

# ---- test programs (they load an engine DLL by path)
if(FBV_BUILD_TESTS)
    foreach(t fbvtest playtest pausetest speak voicetest)
        add_executable(${t} test/${t}.c)
        target_compile_options(${t} PRIVATE ${FBV_CFLAGS})
    endforeach()
endif()

# ---- regenerate include/globals.h and standalone/* (needs Python)
if(FBV_ORIGINAL_DLL)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_custom_target(regen
        COMMAND Python3::Interpreter tools/fbvgen.py
        COMMAND Python3::Interpreter tools/fbvsa.py ${FBV_ORIGINAL_DLL}
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMENT "Regenerating globals.h and standalone/ from ${FBV_ORIGINAL_DLL}")
endif()

install(TARGETS fbvtv32 RUNTIME DESTINATION .)
