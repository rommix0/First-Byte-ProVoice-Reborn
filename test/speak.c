/* Speak text aloud through an FBVTV32 engine (real waveOut playback).

     speak ENGINE.DLL FONT "text" [volume 0-9]

   Say() waits for the completion message on the SCB's notification window,
   so a (hidden) window is registered for it. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

typedef void *SCB;
typedef SCB (WINAPI *OpenSpeech_t)(HWND, WORD, LPSTR);
typedef int (WINAPI *CloseSpeech_t)(SCB);
typedef int (WINAPI *Say_t)(SCB, LPSTR);
typedef int (WINAPI *SetSpeechParameter_t)(SCB, WORD, LONG);

int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage: speak ENGINE.DLL FONT \"text\" [volume]\n"); return 2; }
    HMODULE dll = LoadLibraryA(argv[1]);
    if (!dll) { fprintf(stderr, "LoadLibrary %s failed: %lu\n", argv[1], GetLastError()); return 2; }
    OpenSpeech_t OpenSpeech = (OpenSpeech_t)GetProcAddress(dll, "OpenSpeech");
    CloseSpeech_t CloseSpeech = (CloseSpeech_t)GetProcAddress(dll, "CloseSpeech");
    Say_t Say = (Say_t)GetProcAddress(dll, "Say");
    SetSpeechParameter_t SetSpeechParameter = (SetSpeechParameter_t)GetProcAddress(dll, "SetSpeechParameter");
    if (!OpenSpeech || !CloseSpeech || !Say || !SetSpeechParameter) { fprintf(stderr, "missing exports\n"); return 2; }

    HWND win = CreateWindowA("STATIC", "", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, NULL, NULL);
    char font[256], text[4096];
    lstrcpynA(font, argv[2], sizeof font);         /* (the engine writes to these) */
    lstrcpynA(text, argv[3], sizeof text);
    SCB scb = OpenSpeech(NULL, 0, font);
    int status = scb ? *(int *)((char *)scb + 0x4c) : -1;
    printf("OpenSpeech(%s): %s status %d\n", argv[2], scb ? "ok" : "NULL", status);
    if (!scb || status < 0) return 1;
    SetSpeechParameter(scb, 4, (LONG)win);          /* completion: window, message, wParam */
    SetSpeechParameter(scb, 5, WM_APP);
    SetSpeechParameter(scb, 6, 1);
    if (argc > 4) SetSpeechParameter(scb, 1, atoi(argv[4]));
    DWORD t = GetTickCount();
    int r = Say(scb, text);
    printf("Say: %d after %lu ms, status %d\n", r, GetTickCount() - t, *(int *)((char *)scb + 0x4c));
    CloseSpeech(scb);
    return r ? 1 : 0;
}
