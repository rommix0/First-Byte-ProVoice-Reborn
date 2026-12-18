# AGENTS.md

Notes for AI agents and contributors. For what the project is and how to build it, see
[README.md](README.md); for the DLL's interface, [API.md](API.md).

## What has been done

1. **Voices converted.** Every 16-bit Monologue voice and dictionary was converted to the
   32-bit format (`tools/fbvconv.py`, `tools/dicconv.py`). The converters reproduce First
   Byte's own 32-bit editions byte for byte, except where First Byte later re-tuned a
   voice. The DOS voices of Dr. Sbaitso and SmoothTalker 2.2
   were decoded and ported (`tools/dosport.py`; `sbemu.py` and `st22emu.py` run the real
   DOS engines under emulation to fit their prosody).
2. **Engine decompiled.** All 172 functions of `FBVTV32.DLL` (ProVoice 2.12) were
   rewritten in C, one at a time. Each was checked by hooking it into the running original
   and comparing output. The four C-runtime functions come from the C library.
3. **Registry removed.** Voices are found in `Voices\` next to the DLL, with `.INI`
   sidecars (`src/voices.c`, `tools/mkvoices.py`). The original's admin-rights bug
   (`KEY_ALL_ACCESS`) is gone with it; `tools/fbvpatch.py` fixes it in the original for
   testing.
4. **Standalone DLL.** Same exports, ordinals and resources as the original. `dist/` holds
   the DLL, `speak.exe` and all 36 voices.
5. **Voice builder.** `tools/fbvbuild.py` builds a font from an aligned corpus
   (CMU ARCTIC BDL first): the donor's front-end labels the recordings
   (`speak -t`), units are chosen per demi-diphone slot and cut at ZFF pitch
   marks (`tools/get_pitchmarks.py`, by the user). Tests:
   `python -m unittest discover -s tools -p "test_fbvbuild.py"`.
6. **NVDA add-on.** `nvda/`: a synth driver for 64-bit NVDA. The engine runs in a
   32-bit helper (`nvda/fbvhost.c`) that pipes PCM back. `sh nvda/build.sh` packages
   `dist/`; `python nvda/test_provoice.py` tests it with NVDA stubbed. Pitch only
   changes within engine values 1..13 and speed within -5..13 (measured): the
   driver maps NVDA's sliders onto those ranges.

## Rules

- **`sh build.sh` must print `IDENTICAL`** for both test suites after every engine change.
  It compares the recompiled DLL with the original (fonts from the registry) on every voice.
  Add test cases when `sh coverage.sh` shows untested code. Still untested:
  `rule_match_group` (opcodes 0x3f/0x41), `wave_decode8`, out-of-memory paths.
- **Reproduce the original exactly, bugs included.** Examples: `OpenSpeech`/`ChangeSpeech`
  upper-case the voice name in place; `DictNumEntries`/`GetMarkerType` set only the low
  word/byte; `DictDelete` shifts one entry too many; an entry inserted with NULL phonetics
  points past its string pool. Comments in `src/` mark each such case.
- **Additions are opt-in and off by default**, so the comparison with the original still
  holds. They are tested separately: parameter 22, the sentence pause (see `API.md`),
  is tested by `test/pausetest.c`. `fbvtest` skips it. Mark added code with "added" or
  "not in the original".
- **Voices are converted as-is**, for posterity: never clean up audio (8-bit hiss is in
  the recordings) or substitute First Byte's later retuned values.
- **Never write into a voice folder from a test.** The engine recognizes a kernel
  dictionary by file name only, and only while its voice is loaded. A test once overwrote
  `ENNBKERN.DIC` that way. Build and test `Voices` folders are hard links to
  `test32/Voice32`, so damage spreads.
- Keep `Monologue 32-bit/Fbvtv32.dll` untouched; tests use the patched copy in `test32/`.
- The voice builder writes to `build/voicebuild/` by default (`--out` changes it). It refuses
  `dist/`, `test32/` and `build/standalone/` and removes a file before rewriting it, so it
  never writes through a hard link.
- Out of scope: PrimoVOX / `fbvox20.dll` (a separate project), the 1992 PRODEMO. A SAPI 5
  wrapper is on hold. The `.INI` `ModeInfo`/`GUID` keys are kept for it.

## Conventions

- Each C function is preceded by `// @ADDRESS`, its address in the original.
  `tools/fbvgen.py` checks these against `names.txt` and writes `include/globals.h` from
  `globals.txt`. Globals marked `@src` are defined by hand in `src/data.c`; the rest start
  zeroed in `standalone/globals.c`.
- Generated, do not edit: `include/globals.h`, `standalone/*` (`tools/fbvsa.py` builds them
  from the original DLL).
- The speech control block is still reached by offset (`SCBF(scb, type, off)`); known
  offsets are named in `include/fbv.h` and `API.md`.
- Comments explain *why*, and mention the original's behavior where the C looks odd.

## Gotchas

- **Image base 0x10000000 is required**: `src/ctype.c` and `src/data.c` hold tables the
  engine reads past their start into bytes that are pointers in the original image.
- The toolchain is 32-bit MinGW-w64 at `C:\winlibs\mingw32\bin` (gcc, windres, cmake,
  ninja). `src/fontload.c` has x87 inline assembly, so GCC or Clang only.
- Without mode flag 8 the engine shows modal error boxes. A test with no Voices folder then
  looks hung.
- windres can't take an `-I` path with spaces (the project path has them); see
  `CMakeLists.txt`.
- Bash heredocs and `sed` mangle `\n` and `\\` in C strings: edit C files with an editor
  tool, not shell. Some files in `test/` have CRLF line endings.
- First Byte's and Creative's files are not in git (see `.gitignore`): `Monologue 16-bit/`,
  `Monologue 32-bit/`, `other voices/`, `test32/Voice32/`, `dist/`.

## Patents

First Byte's speech patents (`patents/`), background for how the engine and voices work.
All assigned to First Byte.

| Patent | Year | Title |
|---|---|---|
| [US 4,617,645](patents/US4617645.pdf) | 1986 | Compaction method for waveform storage |
| [US 4,692,941](patents/US4692941.pdf) | 1987 | Real-time text-to-speech conversion system |
| [US 4,805,220](patents/US4805220.pdf) | 1989 | Conversionless digital speech production |
| [US 4,833,718](patents/US4833718.pdf) | 1989 | Compression of stored waveforms for artificial speech |
| [US 4,852,168](patents/US4852168.pdf) | 1989 | Compression of stored waveforms for artificial speech |
| [US 5,029,213](patents/US5029213.pdf) | 1991 | Speech production by unconverted digital signals |
| [US 5,140,639](patents/US5140639.pdf) | 1992 | Speech generation using variable frequency oscillators |
| [US 5,163,110](patents/US5163110.pdf) | 1992 | Pitch control in artificial speech |

The text-to-speech system (4,692,941), stored-waveform compression (4,833,718, 4,852,168;
compare the delta-compressed "D" voices) and pitch control (5,163,110) are the ones closest
to what the engine does.
