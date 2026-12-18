/* fbvhost: runs FBVTV32.DLL for a 64-bit program, which cannot load the 32-bit
   engine itself (NVDA has been 64-bit since 2026.1; see nvda/provoice.py).
   It renders to memory and pipes the audio back; the caller plays it.

   Commands on stdin, one per line:
     v NAME         open voice NAME; replies int32 status, int32 sample rate
     p ID VALUE     SetSpeechParameter(ID, VALUE); no reply
     g PERCENT      output gain 0..100; no reply
     s TEXT         speak TEXT (ANSI); replies blocks of int32 byte count +
                    16-bit mono PCM at the voice's rate, then a count of 0, or
                    of a negative error code if no voice is open
   Exits when stdin closes.  The engine is loaded from this exe's folder and
   finds its voices in the Voices folder beside it. */
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include <fcntl.h>

typedef void *SCB;
typedef SCB   (WINAPI *OpenSpeech_t)(HWND, WORD, LPSTR);
typedef void  (WINAPI *CloseSpeech_t)(SCB);
typedef int   (WINAPI *SpeechStatus_t)(SCB);
typedef int   (WINAPI *SetSpeechParameter_t)(SCB, WORD, LONG);
typedef LPSTR (WINAPI *NextSentence_t)(SCB, LPSTR);
typedef LPSTR (WINAPI *TextToPhonetics_t)(SCB, LPSTR, WORD);
typedef int   (WINAPI *FreePhoneticsBuffer_t)(LPSTR);
typedef LONG  (__cdecl *OpenBackend_t)(SCB, LPSTR);
typedef int   (__cdecl *CloseBackend_t)(SCB);
typedef LONG  (__cdecl *GetPCMdata_t)(SCB, BYTE *, LONG);
typedef int   (__cdecl *GetFontWaveFormat_t)(SCB, WAVEFORMATEX *);

static HMODULE dll;
#define GET(name) name##_t name = (name##_t)GetProcAddress(dll, #name); \
    if (!name) { fprintf(stderr, "FBVTV32.DLL has no " #name "\n"); return 2; }

static void put32(LONG v) { fwrite(&v, 4, 1, stdout); }

static int bits = 16, gain = 100;

/* one block of engine PCM (8-bit unsigned or 16-bit) out as 16-bit, scaled */
static void emit(const BYTE *in, LONG n)
{
    static short out[32768];
    LONG count = bits == 8 ? n : n / 2;
    for (LONG i = 0; i < count; i++) {
        int s = bits == 8 ? (in[i] - 128) << 8 : ((const short *)in)[i];
        out[i] = (short)(s * gain / 100);
    }
    put32(count * 2);
    fwrite(out, 2, count, stdout);
    fflush(stdout);
}

int main(void)
{
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);

    char path[MAX_PATH], *slash;
    GetModuleFileNameA(NULL, path, sizeof path);
    if ((slash = strrchr(path, '\\'))) strcpy(slash + 1, "FBVTV32.DLL");
    if (!(dll = LoadLibraryA(path))) {
        fprintf(stderr, "cannot load %s (error %lu)\n", path, GetLastError());
        return 2;
    }
    GET(OpenSpeech) GET(CloseSpeech) GET(SpeechStatus) GET(SetSpeechParameter)
    GET(NextSentence) GET(TextToPhonetics) GET(FreePhoneticsBuffer)
    GET(OpenBackend) GET(CloseBackend) GET(GetPCMdata) GET(GetFontWaveFormat)

    static char line[65536], voice[256];
    /* small blocks (at most 0.2 s): a block already handed to the player
       when speech is cancelled is what may still be heard */
    static BYTE buf[2048];
    SCB scb = NULL;
    int ok = 0;
    while (fgets(line, sizeof line, stdin)) {
        line[strcspn(line, "\r\n")] = 0;
        char *arg = line[0] && line[1] == ' ' ? line + 2 : line + 1;
        switch (line[0]) {
        case 'v': {
            if (scb) CloseSpeech(scb);
            lstrcpynA(voice, arg, sizeof voice);      /* the engine upper-cases it in place */
            scb = OpenSpeech(NULL, 8, voice);         /* 8: error codes, no message boxes */
            int status = scb ? SpeechStatus(scb) : -112;
            if (status == -200) status = 0;           /* voice without its dictionary: usable */
            WAVEFORMATEX wf = {0};
            ok = status >= 0;
            if (ok) {
                GetFontWaveFormat(scb, &wf);
                bits = wf.wBitsPerSample;
            }
            put32(status);
            put32(wf.nSamplesPerSec);
            fflush(stdout);
            break;
        }
        case 'p': {
            long id, value;
            if (scb && sscanf(arg, "%ld %ld", &id, &value) == 2)
                SetSpeechParameter(scb, (WORD)id, value);
            break;
        }
        case 'g':
            gain = atoi(arg);
            if (gain < 0) gain = 0;
            if (gain > 100) gain = 100;
            break;
        case 's':
            if (ok) {
                /* sentence by sentence, as Say does */
                for (LPSTR s = NextSentence(scb, arg); s; s = NextSentence(scb, NULL)) {
                    LPSTR phon = TextToPhonetics(scb, s, 0);
                    if (!phon) continue;
                    if (OpenBackend(scb, phon) == 0) {
                        LONG n;
                        while ((n = GetPCMdata(scb, buf, sizeof buf)) > 0)
                            emit(buf, n);
                        CloseBackend(scb);
                    }
                    FreePhoneticsBuffer(phon);
                }
            }
            put32(ok ? 0 : -110);
            fflush(stdout);
            break;
        }
    }
    if (scb) CloseSpeech(scb);
    return 0;
}
