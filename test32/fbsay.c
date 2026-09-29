/* fbsay FONT "text" out.wav -- render text through a ProVoice 32-bit speech
   font into a WAV file via the ProVoice engine's backend (no sound card
   involved).  The engine is FBVTV32.DLL (ProVoice 2.12, June 1997), the
   newest 32-bit build.  The copy beside fbsay is patched by tools/fbvpatch.py
   to open the registry read-only, so it works without admin rights; the
   unpatched original fails with status -112 for a normal user.

   Prototypes follow the ProVoice SDK header (Fbprimo.h, no longer kept
   here; see include/fbv.h); calling conventions were checked against the
   ret instructions in the DLL: the front-end calls are stdcall, the
   backend/PCM calls (OpenBackend, GetPCMdata, CloseBackend,
   GetFontWaveFormat) are cdecl.

   Build: i686-w64-mingw32-gcc -O1 -o fbsay.exe fbsay.c */
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>

typedef void *SCB;
typedef SCB   (WINAPI *OpenSpeech_t)(HWND, WORD, LPSTR);
typedef void  (WINAPI *CloseSpeech_t)(SCB);
typedef LPSTR (WINAPI *TextToPhonetics_t)(SCB, LPSTR, WORD);
typedef int   (WINAPI *FreePhoneticsBuffer_t)(LPSTR);
typedef int   (WINAPI *DictAdd_t)(SCB, LPSTR);
typedef LONG  (__cdecl *OpenBackend_t)(SCB, LPSTR);
typedef int   (__cdecl *CloseBackend_t)(SCB);
typedef LONG  (__cdecl *GetPCMdata_t)(SCB, LPSTR, LONG);
typedef int   (__cdecl *GetFontWaveFormat_t)(SCB, WAVEFORMATEX *);

#define GET(name) name##_t name = (name##_t)GetProcAddress(dll, #name); \
    if (!name) { fprintf(stderr, "missing export " #name "\n"); return 2; }

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: fbsay FONT \"text\" out.wav\n");
        return 2;
    }
    /* FBSAY_ENGINE overrides the engine DLL (any build with the ProVoice API) */
    char engine[MAX_PATH] = "FBVTV32.DLL";
    GetEnvironmentVariableA("FBSAY_ENGINE", engine, sizeof engine);
    HMODULE dll = LoadLibraryA(engine);
    if (!dll) { fprintf(stderr, "LoadLibrary %s failed: %lu\n", engine, GetLastError()); return 2; }
    printf("engine: %s\n", engine);
    GET(OpenSpeech) GET(CloseSpeech) GET(TextToPhonetics) GET(FreePhoneticsBuffer)
    GET(OpenBackend) GET(CloseBackend) GET(GetPCMdata) GET(GetFontWaveFormat) GET(DictAdd)

    SCB scb = OpenSpeech(NULL, 0, argv[1]);
    if (!scb) { fprintf(stderr, "OpenSpeech returned NULL\n"); return 1; }
    int status = *(int *)((char *)scb + 0x4c);   /* error slot set by OpenSpeech */
    printf("OpenSpeech(%s): status %d\n", argv[1], status);
    if (status < 0) return 1;

    /* FBSAY_DICT=file.DIC adds a user dictionary on top of the font's default */
    char dict[MAX_PATH];
    if (GetEnvironmentVariableA("FBSAY_DICT", dict, sizeof dict))
        printf("DictAdd(%s): %d\n", dict, DictAdd(scb, dict));

    WAVEFORMATEX wf = {0};
    GetFontWaveFormat(scb, &wf);
    printf("format: %lu Hz, %u-bit, %u ch\n", wf.nSamplesPerSec, wf.wBitsPerSample, wf.nChannels);

    /* "=phonetics" speaks a ProVoice phonetic string as given */
    LPSTR phon = argv[2][0] == '=' ? argv[2] + 1 : TextToPhonetics(scb, argv[2], 0);
    if (!phon) { fprintf(stderr, "TextToPhonetics failed\n"); return 1; }
    printf("phonetics: %s\n", phon);

    LONG r = OpenBackend(scb, phon);
    printf("OpenBackend: %ld\n", r);
    if (r != 0) return 1;

    static char pcm[16 << 20];
    DWORD total = 0;
    for (int calls = 0; calls < 100000 && total + 4096 <= sizeof pcm; calls++) {
        LONG n = GetPCMdata(scb, pcm + total, 4096);
        if (calls < 3 || n <= 0) printf("GetPCMdata #%d -> %ld\n", calls, n);
        if (n <= 0) break;
        total += n;
    }
    CloseBackend(scb);
    if (argv[2][0] != '=') FreePhoneticsBuffer(phon);
    CloseSpeech(scb);

    FILE *f = fopen(argv[3], "wb");
    if (!f) { perror(argv[3]); return 1; }
    DWORD fmtlen = 16, riff = 4 + 8 + fmtlen + 8 + total;
    fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    fwrite(&fmtlen, 4, 1, f); fwrite(&wf, 1, fmtlen, f);
    fwrite("data", 1, 4, f); fwrite(&total, 4, 1, f); fwrite(pcm, 1, total, f);
    fclose(f);
    printf("wrote %lu bytes of PCM to %s\n", total, argv[3]);
    return total ? 0 : 1;
}
