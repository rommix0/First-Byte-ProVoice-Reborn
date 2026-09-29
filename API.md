# FBVTV32.DLL API

The recompiled First Byte ProVoice 2.12 engine: a 32-bit (x86) DLL with the same 39
exports and ordinals as the original, so programs written for ProVoice/Monologue for
Win32 work unchanged. The only difference: voices come from a `Voices` folder next to
the DLL instead of the registry.

## Setup

```
YourApp.exe
FBVTV32.DLL
Voices\
    ESNB1K8.DLL      speech font (voice)
    ESNB1K8.INI      optional settings for it
    FBVN_EN.DIC      dictionaries
```

A voice's name is its file name without `.DLL` (case-insensitive). Its optional
`<NAME>.INI`:

```ini
[SpeechFont]
DefaultDictionary=FBVN_EN.DIC
Description=US English Male #1 11kHz 8-Bit Font
```

Without an INI, the voice uses the dictionary named inside the font, and its
description comes from the font's version info. `tools/mkvoices.py` builds a Voices
folder from a voice directory and the old `.reg` files.

## Conventions

- Handles: `OpenSpeech` returns a speech control block pointer (`SCB`, `void *`).
- Strings are ANSI `char *`. **Pass writable buffers** for voice names: the engine
  upper-cases them in place.
- All functions are `__stdcall` (`WINAPI`), except these `__cdecl` ones:
  `OpenBackend`, `CloseBackend`, `GetPCMdata`, `GetFontWaveFormat`, `GetEvents`,
  `ConvertSpeechParam`, `ConvertToAttrib`, `SpeechVersion`, `ProVoicePresent`.
- Return values: `0` = success, negative = error (see [Errors](#errors)), unless
  noted otherwise.
- Only one voice speaks at a time per process; other voices wait their turn.

## Example

```c
typedef void *SCB;
SCB  (WINAPI *OpenSpeech)(HWND, WORD, char *);
int  (WINAPI *Say)(SCB, char *);
int  (WINAPI *SetSpeechParameter)(SCB, WORD, LONG);
void (WINAPI *CloseSpeech)(SCB);
int  (WINAPI *SpeechStatus)(SCB);

HMODULE dll = LoadLibraryA("FBVTV32.DLL");
/* ... GetProcAddress each function ... */

char voice[] = "ESNB1K8", text[] = "Hello, world.";
SCB scb = OpenSpeech(hwnd, 0, voice);           /* hwnd receives notifications */
if (SpeechStatus(scb) >= 0) {
    SetSpeechParameter(scb, 1, 7);              /* volume 7 */
    Say(scb, text);                             /* returns when speech is done */
}
CloseSpeech(scb);
```

`Say` waits for the completion message, so the notification window (`hwnd`, or
parameter 4) must belong to the calling thread. A message-only window
(`HWND_MESSAGE`) is fine. See `test/speak.c`.

## Functions

### Voices

| Function | Description |
|---|---|
| `SCB OpenSpeech(HWND hwnd, WORD mode, char *voice)` | Opens a voice. `voice` NULL = the first voice (by name); an unknown name falls back to the last. Always returns an SCB: check `SpeechStatus` (-112 = no voice, -200 = voice loaded but its dictionary is missing). `hwnd` receives all [notifications](#notifications). `mode` = [flags](#mode-flags). |
| `int ChangeSpeech(SCB, WORD mode, char *voice)` | Switches the SCB to another voice (exact name, no fallback); NULL keeps the voice and only sets `mode`. -116 while speaking. |
| `void CloseSpeech(SCB)` | Stops speech and frees the SCB. |
| `int SpeechStatus(SCB)` | 0 idle, 1 waiting for its turn, 2 speaking, negative = last error. |

### Speaking

| Function | Description |
|---|---|
| `int Say(SCB, char *text)` | Speaks text and returns when done. Converts sentence by sentence while playing. |
| `int SpeakPhonetics(SCB, char *phon)` | Starts speaking phonetics and returns at once; the completion message follows. Keep `phon` valid until then. |
| `int WritePhonetics(SCB, char *phon, char *file)` | Renders phonetics into a WAV file (mono PCM at the voice's rate). Returns 0; file errors (-119, -120) go to `SpeechStatus`. |
| `int PauseSpeech(SCB)` / `ResumeSpeech(SCB)` | Pause / resume (-114 if not speaking). |
| `int AbortPhrase(SCB)` | Stops the current speech. |
| `int ResetSpeech(SCB)` | Stops the current speech; if paused, resumes it instead (-114 if not speaking). |
| `int MouthRedrawComplete(SCB)` | Call after drawing a mouth shape; the next shape is only sent after this (the latest one wins). |

### Text and phonetics

| Function | Description |
|---|---|
| `char *TextToPhonetics(SCB, char *text, WORD mode)` | Text (under 8192 chars) to phonetics. `mode` 0 = for speaking, 1 = dictionary-style (no intonation). Free the result with `FreePhoneticsBuffer`. NULL on error. |
| `int FreePhoneticsBuffer(char *)` | Frees a `TextToPhonetics` result. |
| `char *NextSentence(SCB, char *text)` | Returns the first sentence of `text`, then the following ones with `text` = NULL; NULL at the end. The buffer is the engine's until the next call; `text` must stay valid. |

### Rendering to memory

For your own audio output or file format. Don't mix with speaking on the same SCB.

| Function | Description |
|---|---|
| `int GetFontWaveFormat(SCB, WAVEFORMATEX *)` | Fills in the voice's PCM format (mono, 8 or 16 bit). Returns 1. |
| `LONG OpenBackend(SCB, char *phon)` | Starts rendering phonetics (-133 if already open). |
| `LONG GetPCMdata(SCB, BYTE *buf, LONG size)` | Renders up to `size` (at most 65535) bytes; returns the count, 0 at the end. |
| `int CloseBackend(SCB)` | Ends rendering. |
| `int GetEvents(SCB, BYTE *buf, DWORD size, int *count, int ms)` | After rendering, drains the sync events as 12-byte records `{DWORD position, DWORD type, DWORD value}`, type 101 mouth / 102 word / 103 bookmark (as enabled by `mode`). `position` is in ms if `ms` is nonzero, else in bytes. Returns 0 if `buf` was too small. |

### Parameters

`int SetSpeechParameter(SCB, WORD id, LONG value)` / `int GetSpeechParameter(SCB, WORD id, LONG *value)`
return -1 for an unknown id, -2 for a value out of range, -3 for a read-only one.

| id | Parameter |
|---|---|
| 1 | Volume 0..9; -1 (default) = leave the device volume alone |
| 2 | Pitch -5..15 (default 5) |
| 3 | Speed -5..15 (default 5) |
| 4, 5, 6 | Completion notification: window, message, wParam |
| 8, 9, 10 | Mouth notification: window, message, wParam |
| 11, 12, 13, 14 | Word notification: window, message, wParam, lParam |
| 15, 16, 17 | Bookmark notification: window, message, wParam |
| 18 | Last bookmark reached |
| 19 | Font version (read-only; major in the high word) |
| 20 | Base pitch in Hz (up to 3× the voice's natural pitch) |
| 21 | Wave output device id (default -1 = `WAVE_MAPPER`) |
| 22 | Sentence pause in ms, 0..10000; default -1 = the original's behavior. *Not in the original engine.* |

**Sentence pauses (22).** The original pauses 500 ms only at the end of each
`TextToPhonetics` call. Sentences converted together run on, and in the older voices
(XEN11K8, XEM11K8, XEF11K8, XEN22K16, ENX22K16, EFX22K16) a period gets no pause at all.
With parameter 22 set, `TextToPhonetics` converts sentence by sentence, and every
sentence ends with a pause of that length. XGE11K8's rules don't mark sentences, so it
can't be fixed this way.

| Function | Description |
|---|---|
| `int ConvertSpeechParam(SCB, WORD raw, WORD type, WORD *out)` | Raw value to the 0..9 scale: `type` 2 = pitch in Hz (20..192), else speed (0..288). Returns 1, or 0 if out of range. |
| `int ConvertToAttrib(SCB, WORD v, WORD type, WORD *out)` | 0..9 to raw: `type` 1 = waveOut volume (0..0xFFFF), 2 = pitch in Hz, 3 = speed. Returns 1. |
| `int SpeechParameterDlg(SCB, HWND parent)` | Modal settings dialog: voice, pitch, speed, volume. 1 = OK, 2 = Cancel, -131 = NULL argument. |
| `int SpeechParameterDlgEx(SCB, HWND parent)` | The same without the voice list; applies its values with `SetSpeechParameter`. |

### Dictionaries

Each SCB has a stack of dictionaries: the voice's built-in kernel (read-only), then
its default dictionary, then any you add. Edits and lookups apply to the top one.

| Function | Description |
|---|---|
| `int DictAdd(SCB, char *path)` | Pushes a dictionary file on top. |
| `int DictNew(SCB, char *path)` | Starts a new top dictionary: empty (NULL) or loaded from `path`. |
| `int DictSave(SCB, char *path)` | Writes the top dictionary to a file. |
| `int DictInsert(SCB, char *word, char *phon, DWORD type)` | Adds or replaces an entry. |
| `int DictDelete(SCB, char *word)` | Removes an entry (-103 not found, -200 no dictionary). |
| `DICTREC *DictFind(SCB, char *word)` | Looks up a word; NULL if absent. |
| `DICTREC *DictGetEntry(SCB, WORD n)` | Entry `n` (0-based); NULL past the end. |
| `DWORD DictNumEntries(SCB)` | Entry count, **in the low word only**. |
| `int DictActivate(SCB, BOOL on)` | Turns dictionary lookup during conversion on or off. |

`DICTREC` is packed: `#pragma pack(1) struct { WORD type; char *word; char *phon; }`.
It is the engine's (overwritten by the next call). Kernel dictionaries can't be
opened with these (-134).

### Other

| Function | Description |
|---|---|
| `WORD SpeechVersion(void)` | `0x020C` (2.12). |
| `DWORD GetMarkerType(SCB)` | Bookmark character, **in the low byte** (default `\|`). |
| `int SetMarkerType(SCB, char c)` | Sets it; returns 0 if `c` is used by the phonetic language. |
| `BOOL ProVoicePresent(void)` | TRUE if the older engine `FBVSPCH.DLL` can be loaded (legacy). |

## Mode flags

`OpenSpeech` / `ChangeSpeech` `mode`: OR of

| Flag | Meaning |
|---|---|
| 1 | Send mouth-shape notifications |
| 2 | Send word notifications |
| 4 | Send bookmark notifications |
| 8 | No error message boxes (recommended for services and tools) |

## Notifications

Posted to the windows and messages set by parameters 4–17. By default they go to
`OpenSpeech`'s `hwnd` as the registered message `RegisterWindowMessage("Speech Engine")`:

| wParam | Event | lParam |
|---|---|---|
| 100 | Speech complete | the SCB |
| 101 | Mouth shape (flag 1) | 3 shape bytes (reply with `MouthRedrawComplete`) |
| 102 | Word start (flag 2) | parameter 14 (default 0) |
| 103 | Bookmark (flag 4) | the bookmark number |

## Phonetics

Phoneme symbols are defined by each voice (`TextToPhonetics` output is the best
reference). Commands start with a backslash:

| Command | Meaning |
|---|---|
| `\'` `\"` `\-` | Primary stress, secondary stress, unstressed |
| `\^` | Word boundary (word notification) |
| `\\|n` | Bookmark `n` (the character is set by `SetMarkerType`) |
| `\Dn`, `\DnM` | Pause of n quarter-seconds, of n milliseconds |
| `\Vn` | Volume 0..9 |
| `\Sn` | Speed |
| `\n`, `\nH` | Pitch relative to the voice, absolute pitch in Hz |

Example: `h\-El\'o \^ w\'Rld \D2 \|1 b\'ay`

## Errors

| Code | Meaning |
|---|---|
| -101, -102 | Memory allocation / release failed |
| -103 | Word not found / bad argument |
| -104, -107 | Dictionary write failed / cannot create file |
| -106, -108, -109 | Cannot map / unmap / open a dictionary |
| -110 | No voice loaded |
| -112 | Cannot load the voice (or no Voices folder) |
| -113 | No phonetics given |
| -114 | Not speaking |
| -116 | Speech in progress (cannot change voice) |
| -119, -120 | Cannot create / write the WAV file |
| -125, -127 | No Voices folder / voice not found (settings dialog) |
| -128 | Text longer than 8K |
| -131 | NULL SCB or parent window |
| -132 | Cannot create a thread |
| -133 | Backend already open |
| -134 | Kernel dictionaries are read-only |
| -200 | Warning: the voice loaded without its dictionary |

Unless mode flag 8 is set, errors also show a message box.
