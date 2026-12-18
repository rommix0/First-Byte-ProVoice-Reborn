![](decal.png)

# First Byte's ProVoice (Reborn)

ProVoice covers these classic synthesizers created by First Byte in the 80s and 90s:

- **Smooth Talker** (includes the v2 and Dr Sbaitso voices)
- **Monologue** (includes all known voices, 16-bit voices converted to 32-bit for the
  first time ever. well known for being using in devices like the DoubleTalk)

First Byte's ProVoice 2.12 speech engine (`FBVTV32.DLL`, June 1997: the text-to-speech
behind Monologue for Windows), decompiled to C and rebuilt. Two changes from the
original:

- **No registry.** Voices are read from a `Voices` folder next to the DLL, so nothing
  needs installing and no admin rights are needed.
- **More voices.** Tools in `tools/` convert the 16-bit Monologue voices, and the
  DOS voices of Dr. Sbaitso and SmoothTalker 2.2, into 32-bit ProVoice voices.

Otherwise the engine behaves exactly like the original: same 39 exports, same output.
The one addition, an adjustable sentence pause, is off by default.
Its test suite checks the recompiled DLL against the original byte for byte (every
voice, phonetic command, dictionary operation, playback and the settings dialogs).

For programming against the DLL, see **[API.md](API.md)**.

## How it works

1. **Text → phonetics** (`src/rulepass.c`, `rules.c`, `textedit.c`, `dict.c`,
   `intonation.c`). Each voice carries its own rule programs (RULE resources). They
   split text into sentences, expand numbers and abbreviations, and apply
   letter-to-sound rules, after looking words up in the dictionaries. An intonation
   pass then adds stress, pitch and timing commands.
2. **Phonetics → audio** (`src/synth.c`, `render.c`, `phon.c`, `backend.c`). The
   synthesizer strings together the voice's recorded speech units and bends each
   waveform period to the target pitch and speed. It also emits sync events: mouth
   shapes, words and bookmarks.
3. **Playback** (`src/output.c`, `playback.c`). A thread streams the audio through
   `waveOut`, and an event thread posts each sync event to the application at the
   moment it is heard.
4. **Voices** (`src/fontload.c`, `voices.c`). A voice is a resource-only DLL: phoneme
   set, rules, recordings and prosody values, with an optional `.INI` for its default
   dictionary and description.

## Layout

| Path                       | Contents                                                                                   |
| -------------------------- | ------------------------------------------------------------------------------------------ |
| `src/`, `include/`         | The engine in C                                                                            |
| `standalone/`              | Export table (`.def`), resources (`.rc`), global variables; generated                      |
| `test/`                    | Test programs: `fbvtest` (engine), `playtest` (playback and dialogs), `speak`, `voicetest` |
| `tools/`                   | Voice/dictionary converters and the decompilation tools                                    |
| `nvda/`                    | The NVDA add-on: synth driver, 32-bit engine host, packaging                               |
| `test32/`                  | Scripts for testing against the original engine                                            |
| `names.txt`, `globals.txt` | Every function and global of the original, with its address                                |
| `patents/`                 | First Byte's speech patents                                                                |

## Building

Requires a 32-bit (i686) MinGW-w64 toolchain, such as [WinLibs](https://winlibs.com).
The engine is x86-only and uses GCC inline assembly, so MSVC won't build it.

```sh
cmake -S . -B cmake-build -G Ninja
cmake --build cmake-build
```

This produces `cmake-build/FBVTV32.DLL` and the test programs. To use the DLL, put a
`Voices` folder next to it (see [API.md](API.md#setup)), then try it:

```sh
cmake-build/speak.exe ESNB1K8 "Hello, world."
cmake-build/speak.exe -o hello.wav ESNB1K8 "Hello, world."
```

`speak` uses the `FBVTV32.DLL` in its own folder. `-o` saves a WAV file instead of
playing, and `-p ms` sets the pause after each sentence (default 500; `-1` = the
original engine's pauses, see [API.md](API.md#parameters)).

## Verifying against the original

`build.sh` builds the engine and compares it with the original DLL. It needs files
that are not in this repository: the original `Fbvtv32.dll` and the voices, from
Monologue for Win32.

1. `python tools/fbvpatch.py ORIGINAL/Fbvtv32.dll test32/Fbvtv32.dll` — a copy of
   the original that works without admin rights.
2. Put the 32-bit voices and dictionaries in `test32/Voice32/`.
3. `python test32/make_reg.py` (reads `Monologue 32-bit/speech_fonts_install_64bit.reg`),
   then import `test32/provoice_test_install.reg` (admin). The original engine finds
   its voices in the registry.
4. `sh build.sh` (set `BIN` in it to your toolchain's `bin`). It prints `IDENTICAL` for both test suites, then copies the DLL to
   `dist/`. Add `--quick` for a shorter run; `sh coverage.sh` shows which code the
   tests exercise.

`python tools/fbvgen.py` checks `names.txt` against the `// @address` markers in
`src/`. `tools/fbvsa.py` regenerates `standalone/` from the original DLL (the CMake
target `regen`).

## Converting voices

| Tool                                          | Converts                                                                                 |
| --------------------------------------------- | ---------------------------------------------------------------------------------------- |
| `tools/fbvconv.py SRC.DLL DST.DLL`            | 16-bit Monologue voice → 32-bit                                                          |
| `tools/dicconv.py SRC.DIC DST.DIC`            | 16-bit dictionary → 32-bit                                                               |
| `tools/dosport.py VOICE DST.DLL DONOR.DLL`    | DOS voice (`sbaitso`, `st22male`, `st22female`) → 32-bit, using a ProVoice voice's rules |
| `tools/mkvoices.py SRC DEST [--reg FILE.reg]` | Voice directory → `Voices` folder with `.INI` settings                                   |

## Building a voice from recordings

`tools/fbvbuild.py` makes a new speech font from a phone-aligned corpus in
the CMU ARCTIC layout (`wav/<id>.wav`, `.txt`, `.TextGrid`):

```sh
python tools/fbvbuild.py C:/path/to/cmu_us_bdl_arctic
python tools/fbvbuild.py C:/path/to/cmu_us_bdl_arctic --rate 11025 --bits 8
```

The front-end (letter-to-sound rules, dictionaries, prosody) comes from a
donor font (`--donor`, default ESNA2K6). The demi-diphone units are cut from
the recordings: each transcript runs through the donor's own rules
(`speak -t`), is aligned to the TextGrid, and is cut at ZFF pitch marks
(`tools/get_pitchmarks.py`). The result, with a copy of the engine to try it,
goes to `build/voicebuild/<NAME>/`; `report.txt` there lists coverage, check
results and the units to listen to first. Copy `Voices/<NAME>.DLL` and
`.INI` into `dist/Voices` yourself once you like it.

The front-end phonetics and pitch marks are cached in
`build/voicebuild/cache/<SPEAKER>/`, tied to the corpus path, transcripts and
wav sizes and dates, so a second run is much faster. Utterances whose
phonetics use a symbol the font lacks are dropped; `report.txt` says which.

## NVDA add-on

`nvda/` makes the engine and every voice in `dist/` an NVDA synthesizer
("First Byte ProVoice"), with voice, rate, pitch and volume settings:

```sh
sh build.sh                      # dist/ must be current
sh nvda/build.sh                 # -> build/nvda/provoice.nvda-addon
python nvda/test_provoice.py     # the driver outside NVDA, against the build
```

NVDA is 64-bit since 2026.1 and can't load the 32-bit engine, so the driver
(`nvda/provoice.py`) runs it in a helper process, `fbvhost.exe`
(`nvda/fbvhost.c`). The helper renders to memory and pipes 16-bit PCM back,
and NVDA plays it. The add-on contains First Byte's voices: it is for
your own use, not for redistribution.
