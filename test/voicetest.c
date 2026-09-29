/* What an engine finds: the font OpenSpeech loads (by name, by NULL, and for
   an unknown name), with its font path and default dictionary.

     voicetest ENGINE.DLL [FONT...] */
#include <windows.h>
#include <stdio.h>
#include <string.h>

typedef void *SCB;
typedef SCB (WINAPI *OpenSpeech_t)(HWND, WORD, LPSTR);
typedef int (WINAPI *CloseSpeech_t)(SCB);

static OpenSpeech_t OpenSpeech;
static CloseSpeech_t CloseSpeech;

static void open(const char *font)
{
    char buf[256];
    if (font) lstrcpynA(buf, font, sizeof buf);
    SCB scb = OpenSpeech(NULL, 8, font ? buf : NULL);
    const char *s = scb;
    int status = *(const int *)(s + 0x4c);
    printf("%-12s status %4d  font '%s'  dict '%s'\n", font ? font : "(NULL)", status,
           status == -112 ? "" : s + 0xdc, status == -112 ? "" : s + 0x29c);
    fprintf(stderr, "  closing\n");
    CloseSpeech(scb);
    fprintf(stderr, "  closed\n");
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: voicetest ENGINE.DLL [FONT...]\n"); return 2; }
    HMODULE dll = LoadLibraryA(argv[1]);
    if (!dll) { fprintf(stderr, "LoadLibrary %s failed: %lu\n", argv[1], GetLastError()); return 2; }
    setvbuf(stdout, NULL, _IONBF, 0);
    OpenSpeech = (OpenSpeech_t)GetProcAddress(dll, "OpenSpeech");
    CloseSpeech = (CloseSpeech_t)GetProcAddress(dll, "CloseSpeech");
    open(NULL);
    for (int i = 2; i < argc; i++) open(argv[i]);
    return 0;
}
