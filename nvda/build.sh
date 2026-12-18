#!/bin/sh
# Build the NVDA add-on build/nvda/provoice.nvda-addon from dist/ (run
# `sh build.sh` first): the 32-bit host, the engine and every voice.
set -e
cd "$(dirname "$0")/.."
STAGE=build/nvda/stage
ENG=$STAGE/synthDrivers/_provoice
rm -rf $STAGE
mkdir -p $ENG
/c/winlibs/mingw32/bin/gcc -O2 -Wall -s -o $ENG/fbvhost.exe nvda/fbvhost.c
cp dist/FBVTV32.DLL $ENG/
cp -r dist/Voices $ENG/     # copies, never links: see AGENTS.md
cp nvda/manifest.ini $STAGE/
cp nvda/provoice.py $STAGE/synthDrivers/
rm -f build/nvda/provoice.nvda-addon
(cd $STAGE && python -m zipfile -c ../provoice.nvda-addon manifest.ini synthDrivers)
echo "build/nvda/provoice.nvda-addon"
