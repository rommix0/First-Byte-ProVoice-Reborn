/* Small exported entry points (FBVTV32.DLL 0x10006f00, 0x100080e0-0x10008403,
   0x10008ab0). */
#include "../include/fbv.h"

/* 0x20c = version 2.12.  (Only ax is set in the original.) */
// @10006f00
WORD __cdecl SpeechVersion(void)
{
    return 0x20c;
}

/* Control messages to the playback thread. */
static int post_play(UINT code)
{
    PostThreadMessageA(g_play_thread_id, g_speech_msg, code, 0);
    return 0;
}

// @100080e0
int __stdcall AbortPhrase(BYTE *scb)
{
    (void)scb;
    return post_play(0x700);
}

// @10008100
int __stdcall PauseSpeech(BYTE *scb)
{
    (void)scb;
    if (!g_speaking)
        return -114;
    return post_play(0x701);
}

// @10008130
int __stdcall ResumeSpeech(BYTE *scb)
{
    (void)scb;
    if (!g_speaking)
        return -114;
    return post_play(0x702);
}

// @10008160
int __stdcall ResetSpeech(BYTE *scb)
{
    (void)scb;
    if (!g_speaking)
        return -114;
    return post_play(0x703);
}

// @10008190
int __stdcall MouthRedrawComplete(BYTE *scb)
{
    (void)scb;
    if (!g_speaking)
        return -114;
    return post_play(0x705);
}

/* The bookmark character.  (Only al is set: the rest of the return value is
   the SCB pointer.) */
// @100082e0
DWORD __stdcall GetMarkerType(BYTE *scb)
{
    return ((DWORD)scb & 0xffffff00u) | *(BYTE *)(scb + 0x58);
}

/* Characters the phonetic language uses cannot be the bookmark. */
// @100082f0
int __stdcall SetMarkerType(BYTE *scb, char c)
{
    switch (c) {
    case '\\': case 'S': case 'P': case '\'': case '"': case '-': case 'D': case 'V':
    case '[': case ']': case ' ': case '/': case 'i': case 'I': case '^':
        return 0;
    }
    SCBF(scb, DWORD, 0x58) = (BYTE)c;
    return 1;
}

// @10008350
int __stdcall FreePhoneticsBuffer(char *p)
{
    return mem_free(p);
}

// @10008360
int __stdcall SpeechStatus(BYTE *scb)
{
    return SCBF(scb, int, 0x4c);
}

/* Looks for the OLDER engine's file name. */
// @10008370
BOOL __cdecl ProVoicePresent(void)
{
    HMODULE m = LoadLibraryA("FBVSPCH.DLL");
    if ((DWORD)m < 0x20)
        return FALSE;
    FreeLibrary(m);
    return TRUE;
}

// @10008390
int __stdcall SpeechParameterDlg(BYTE *scb, HWND parent)
{
    g_dlg_scb = scb;
    if (!scb || !parent)
        return -131;
    return (int)DialogBoxParamA(g_hinst, MAKEINTRESOURCE(0x65), parent,
                                (DLGPROC)dlg_params_proc, 0);
}

/* (Takes two arguments, whatever the PrimoVOX header declares.) */
// @100083d0
int __stdcall SpeechParameterDlgEx(BYTE *scb, HWND parent)
{
    g_dlg_scb = scb;
    if (!scb || !parent)
        return -131;
    return (int)DialogBoxParamA(g_hinst, MAKEINTRESOURCE(0x67), parent,
                                (DLGPROC)dlg_params_ex_proc, 0);
}

/* PCM format of the font's output: mono, 8 or 16 bit.  (Fields are written
   one by one: nothing else of *wf is touched.) */
// @10008ab0
int __cdecl GetFontWaveFormat(BYTE *scb, WAVEFORMATEX *wf)
{
    const SPEECHHDR *hdr = SCBF(scb, SPEECHHDR *, SCB_HDR);
    wf->nSamplesPerSec = hdr->rate;
    if (hdr->bits == 16) {
        wf->nChannels = 1;
        wf->wFormatTag = WAVE_FORMAT_PCM;
        wf->nBlockAlign = 2;
        wf->wBitsPerSample = 16;
        wf->cbSize = 0;
        wf->nAvgBytesPerSec = hdr->rate * 2;
        return 1;
    }
    if (hdr->bits == 8) {
        wf->wFormatTag = WAVE_FORMAT_PCM;
        wf->nChannels = 1;
        wf->nBlockAlign = 1;
        wf->nAvgBytesPerSec = hdr->rate;
        wf->wBitsPerSample = 8;
        wf->cbSize = 0;
        return 1;
    }
    return 0;
}
