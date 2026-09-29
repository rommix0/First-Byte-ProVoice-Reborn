#!/bin/sh
# Line coverage of the decompiled C under the oracle corpus: which parts of
# src/*.c the engine oracle actually executes (unexecuted code is unverified).
#   sh coverage.sh [--quick]
# Per-function summary on stdout; annotated sources in build/gcov/*.gcov
# (lines marked ##### never ran).
set -e
cd "$(dirname "$0")"
BIN=/c/winlibs/mingw32/bin
python tools/fbvgen.py >/dev/null
python tools/fbvsa.py test32/Fbvtv32.dll >/dev/null
rm -rf build/cov build/gcov && mkdir -p build/cov build/gcov
# an instrumented recompiled engine (writes its .gcda files when unloaded)
$BIN/windres standalone/fbvtv32.rc -O coff -o build/cov/fbvtv32.res.o
$BIN/gcc -O0 --coverage -Wno-pointer-sign -Iinclude -shared -o build/cov/FBVTV32.DLL \
    src/*.c standalone/globals.c standalone/fbvtv32.def build/cov/fbvtv32.res.o \
    -Wl,--image-base,0x10000000 -static-libgcc -lwinmm
$BIN/gcc -O2 -o build/cov/fbvtest.exe test/fbvtest.c
python tools/mkvoices.py test32/Voice32 build/cov/Voices --reg test32/provoice_test_install.reg --link >/dev/null
build/cov/fbvtest.exe "$@" build/cov/FBVTV32.DLL > /dev/null
for f in src/*.c; do
    b=$(basename "$f" .c)
    gcno=$(ls build/cov/*-"$b".gcno)
    $BIN/gcov -f -o "$gcno" "$f" 2>/dev/null |
        awk -v file="$b.c" '/^Function/ {fn=$2; gsub(/\x27/, "", fn)} /^Lines executed/ {if (fn) printf "  %-12s %-24s %s\n", file, fn, $0; fn=""}'
    mv -f "$b.c.gcov" build/gcov/ 2>/dev/null || true
done
rm -f *.gcov
