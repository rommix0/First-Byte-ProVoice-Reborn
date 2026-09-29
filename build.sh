#!/bin/sh
# Build the decompiled FBVTV32 engine and check it against the original.
#   sh build.sh            full check; if everything is identical, copies the
#                          engine and speak.exe to dist/ (the deliverable:
#                          FBVTV32.DLL, speak.exe, Voices\)
#   sh build.sh --quick    short corpus (one text per font), no playback/dialogs,
#                          dist/ left alone
#
# The recompiled engine is build/standalone/FBVTV32.DLL.  Each oracle runs
# against the original (build/FBVTV32.DLL, fonts from the registry) and the
# recompiled DLL (fonts from a Voices folder); the outputs must be identical.
set -e
cd "$(dirname "$0")"
BIN=/c/winlibs/mingw32/bin
CFLAGS="-O2 -Wall -Wno-unused-function -Wno-pointer-sign -Iinclude"
ENGINE=test32/Fbvtv32.dll          # the read-only-registry patched original
QUICK=; [ "$1" = "--quick" ] && QUICK=1

python tools/fbvgen.py
python tools/fbvsa.py $ENGINE
mkdir -p build/standalone

# the test programs (they load an engine DLL by path)
for t in fbvtest playtest voicetest pausetest; do
    $BIN/gcc $CFLAGS -o build/$t.exe test/$t.c
done
# speak uses the FBVTV32.DLL beside it
$BIN/gcc $CFLAGS -o build/standalone/speak.exe test/speak.c

# the recompiled engine
$BIN/windres standalone/fbvtv32.rc -O coff -o build/standalone/fbvtv32.res.o
$BIN/gcc $CFLAGS -shared -s -o build/standalone/FBVTV32.DLL src/*.c standalone/globals.c \
    standalone/fbvtv32.def build/standalone/fbvtv32.res.o \
    -Wl,--image-base,0x10000000 -static-libgcc -lwinmm
cp -f $ENGINE build/FBVTV32.DLL

# the recompiled engine finds its fonts in Voices\ next to the DLL (no
# registry): the registered test fonts, with their registry settings as .INI
# sidecars
python tools/mkvoices.py test32/Voice32 build/standalone/Voices --reg test32/provoice_test_install.reg --link

check() {   # check NAME REFERENCE OTHER
    if cmp -s "$2" "$3"; then
        echo "  $1: IDENTICAL ($(wc -l < "$2") lines)"
    else
        echo "  $1: DIFFERENT"; diff "$2" "$3" | head -20; exit 1
    fi
}

echo "engine oracle:"
build/fbvtest.exe "$@" build/FBVTV32.DLL > build/digest_orig.txt
build/fbvtest.exe "$@" build/standalone/FBVTV32.DLL > build/digest_standalone.txt
check standalone build/digest_orig.txt build/digest_standalone.txt
# additions to the original (off by default, so not covered above)
echo "additions:"
build/pausetest.exe build/standalone/FBVTV32.DLL > build/pausetest.txt ||
    { cat build/pausetest.txt; exit 1; }
echo "  sentence pauses: $(tail -1 build/pausetest.txt)"
if [ -z "$QUICK" ]; then
    echo "playback + dialog oracle:"
    build/playtest.exe build/FBVTV32.DLL > build/play_orig.txt
    build/playtest.exe build/standalone/FBVTV32.DLL > build/play_standalone.txt
    check standalone build/play_orig.txt build/play_standalone.txt
    # every check passed (check exits otherwise): publish the engine
    cp -f build/standalone/FBVTV32.DLL build/standalone/speak.exe dist/
    echo "dist/FBVTV32.DLL, dist/speak.exe updated"
else
    echo "(--quick: dist/ not updated)"
fi
