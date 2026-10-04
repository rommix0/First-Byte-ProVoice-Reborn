/* Speak text aloud, or save it as a WAV file, with FBVTV32.DLL.

     speak [-o out.wav] [-p ms] VOICE text...
     speak -t VOICE < lines.txt

   -p sets the pause after each sentence (parameter 22; default 500 ms,
   -1 = the original engine's pauses).  -t prints the phonetics of each
   input line instead (TextToPhonetics mode 1: dictionary style, no
   intonation), one line out per line in; tools/fbvbuild.py uses it to
   label a speech corpus with a voice's own front-end.  The engine is
   loaded from speak.exe's own folder (then the usual DLL search path); it
   finds its voices in the Voices folder beside it. */
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void *SCB;
typedef SCB   (WINAPI *OpenSpeech_t)(HWND, WORD, LPSTR);
typedef void  (WINAPI *CloseSpeech_t)(SCB);
typedef int   (WINAPI *SpeechStatus_t)(SCB);
typedef int   (WINAPI *Say_t)(SCB, LPSTR);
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

int main(int argc, char **argv)
{
    const char *wav = NULL;
    LONG pause = 500;
    int phon = 0, a = 1;
    while (a < argc && argv[a][0] == '-' && argv[a][1] && !argv[a][2]) {
        if (argv[a][1] == 't') { phon = 1; a++; }
        else if (a + 1 < argc && argv[a][1] == 'o') { wav = argv[a + 1]; a += 2; }
        else if (a + 1 < argc && argv[a][1] == 'p') { pause = atol(argv[a + 1]); a += 2; }
        else break;
    }
    if (argc - a < (phon ? 1 : 2)) {
        fprintf(stderr, "usage: speak [-o out.wav] [-p ms] VOICE text...\n"
                        "       speak -t VOICE < lines.txt\n");
        return 2;
    }

    char path[MAX_PATH], *slash;
    GetModuleFileNameA(NULL, path, sizeof path);
    if ((slash = strrchr(path, '\\'))) strcpy(slash + 1, "FBVTV32.DLL");
    if (!(dll = LoadLibraryA(path)) && !(dll = LoadLibraryA("FBVTV32.DLL"))) {
        fprintf(stderr, "cannot load FBVTV32.DLL (error %lu)\n", GetLastError());
        return 2;
    }
    GET(OpenSpeech) GET(CloseSpeech) GET(SpeechStatus) GET(Say) GET(SetSpeechParameter)
    GET(NextSentence) GET(TextToPhonetics) GET(FreePhoneticsBuffer)
    GET(OpenBackend) GET(CloseBackend) GET(GetPCMdata) GET(GetFontWaveFormat)

    /* the engine writes to both strings: pass copies */
    char voice[256];
    lstrcpynA(voice, argv[a++], sizeof voice);
    size_t len = 1;
    for (int i = a; i < argc; i++) len += strlen(argv[i]) + 1;
    char *text = calloc(len, 1);
    for (int i = a; i < argc; i++) {
        if (i > a) strcat(text, " ");
        strcat(text, argv[i]);
    }

    SCB scb = OpenSpeech(NULL, 8, voice);         /* 8: errors as codes, no message boxes */
    int status = scb ? SpeechStatus(scb) : -112;
    if (status < 0 && status != -200) {           /* -200: voice without its dictionary */
        fprintf(stderr, "cannot open voice %s (error %d)\n", argv[a - 1], status);
        return 1;
    }
    if (phon) {
        /* parameter 22 stays unset: mode 1 is wanted exactly as the
           original engine produces it */
        static char line[8192];               /* TextToPhonetics takes < 8192 chars */
        while (fgets(line, sizeof line, stdin)) {
            line[strcspn(line, "\r\n")] = 0;
            LPSTR p = line[0] ? TextToPhonetics(scb, line, 1) : NULL;
            puts(p ? p : "");
            if (p) FreePhoneticsBuffer(p);
        }
        CloseSpeech(scb);
        free(text);
        return 0;
    }
    if (SetSpeechParameter(scb, 22, pause))
        fprintf(stderr, "sentence pause %ld ignored (-1..10000 ms)\n", pause);

    int r = 0;
    if (!wav) {
        /* Say returns on the completion message, sent to a window of ours */
        HWND win = CreateWindowA("STATIC", "", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
        SetSpeechParameter(scb, 4, (LONG)win);
        SetSpeechParameter(scb, 5, WM_APP);
        SetSpeechParameter(scb, 6, 1);
        r = Say(scb, text);
        if (r) fprintf(stderr, "speech failed (error %d)\n", r);
    } else {
        FILE *f = fopen(wav, "wb");
        if (!f) { perror(wav); return 1; }
        WAVEFORMATEX wf = {0};
        GetFontWaveFormat(scb, &wf);
        DWORD fmtlen = 16, data = 0, riff;
        fwrite("RIFF\0\0\0\0WAVEfmt ", 1, 16, f);   /* sizes are filled in at the end */
        fwrite(&fmtlen, 4, 1, f);
        fwrite(&wf, 1, fmtlen, f);
        fwrite("data\0\0\0\0", 1, 8, f);

        /* sentence by sentence, as Say does */
        static BYTE buf[32768];
        for (LPSTR s = NextSentence(scb, text); s; s = NextSentence(scb, NULL)) {
            LPSTR phon = TextToPhonetics(scb, s, 0);
            if (!phon) continue;
            if ((r = OpenBackend(scb, phon)) == 0) {
                LONG n;
                while ((n = GetPCMdata(scb, buf, sizeof buf)) > 0) {
                    fwrite(buf, 1, n, f);
                    data += n;
                }
                CloseBackend(scb);
            } else
                fprintf(stderr, "rendering failed (error %d)\n", r);
            FreePhoneticsBuffer(phon);
            if (r) break;
        }
        riff = 4 + 8 + fmtlen + 8 + data;
        fseek(f, 4, SEEK_SET);
        fwrite(&riff, 4, 1, f);
        fseek(f, 12 + 8 + fmtlen + 4, SEEK_SET);
        fwrite(&data, 4, 1, f);
        fclose(f);
        if (!r)
            printf("%s: %.1f s, %lu Hz %u-bit\n", wav,
                   wf.nAvgBytesPerSec ? (double)data / wf.nAvgBytesPerSec : 0.0,
                   wf.nSamplesPerSec, wf.wBitsPerSample);
    }
    CloseSpeech(scb);
    free(text);
    return r ? 1 : 0;
}
