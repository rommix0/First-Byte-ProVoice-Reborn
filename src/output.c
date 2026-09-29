/* Sentences, WAV files and starting playback (SPEECH.C; FBVTV32.DLL
   0x10001f60-0x100023df, 0x10007cb0, 0x10008090-0x100080d7,
   0x100081c0-0x100082dc). */
#include <string.h>
#include "../include/fbv.h"

/* The next sentence of `text` (NULL: continue the previous text), found by
   the font's sentence rules (RULE 350).  The returned buffer belongs to the
   SCB until the next call. */
// @100081c0
char *__stdcall NextSentence(BYTE *scb, char *text)
{
    char *p = text, *cut, *out;
    char saved = 0;
    int n, i;

    g_err_scb = scb;
    if (SCBF(scb, char *, 0x260)) {
        mem_free(SCBF(scb, char *, 0x260));
        SCBF(scb, char *, 0x260) = NULL;
    }
    if (!p) {
        p = SCBF(scb, char *, 0x25c);
        if (!p)
            goto none;
    }
    for (;;) {
        if (!*p)
            goto none;
        cut = NULL;
        if (strlen(p) >= 0x7d00) {                /* very long text: cut at whitespace */
            cut = p + 0x7d00;
            for (i = 0; i < 0x80; i++, cut++)
                if (*cut == '\r' || *cut == '\n' || *cut == '\t' || *cut == ' ')
                    break;
            saved = *cut;
            *cut = 0;
        }
        rule_pass(p, LockResource(SCBF(scb, HGLOBAL, 0x22c)), &out);
        if (cut)
            *cut = saved;
        n = (int)strlen(out);
        if (SCBF(scb, int, 0x50) == -1)          /* old fonts: rule padding */
            n -= 2;
        if (n)
            break;
        p++;                                      /* (the empty result leaks) */
    }
    p = n < (int)strlen(p) ? p + n : NULL;
    SCBF(scb, char *, 0x25c) = p;
    SCBF(scb, char *, 0x260) = out;
    return out;
none:
    SCBF(scb, char *, 0x25c) = NULL;
    return NULL;
}

/* Speak text synchronously, sentence by sentence: each next sentence is
   converted while the current one plays; waits for SPEECH_COMPLETE. */
// @10001f60
int __cdecl say_text(BYTE *scb, char *text)
{
    char *copy, *s, *ph, *next = NULL;
    HWND own;
    MSG m;

    if (!text)
        return 0;
    copy = mem_alloc(lstrlenA(text) + 10);
    strcpy(copy, text);
    s = NextSentence(scb, copy);
    if (!s)
        return 0;                                 /* (copy leaks) */
    ph = TextToPhonetics(scb, s, 0);
    if (!ph)
        return SCBF(scb, int, 0x4c);
    SpeakPhonetics(scb, ph);
    own = SCBF(scb, HWND, 0x10);
    if (!own)
        SCBF(scb, HWND, 0x10) = GetActiveWindow();
    s = NextSentence(scb, NULL);
    if (s)
        next = TextToPhonetics(scb, s, 0);
    for (;;) {
        do
            while (!PeekMessageA(&m, SCBF(scb, HWND, 0x10), SCBF(scb, UINT, 0x14), SCBF(scb, UINT, 0x14), PM_REMOVE))
                ;
        while ((WPARAM)SCBF(scb, int, 0x18) != m.wParam);
        if (SCBF(scb, int, 0x4c) < 0)
            break;
        if (ph)
            mem_free(ph);
        ph = next;
        next = NULL;
        if (!ph)
            break;
        SpeakPhonetics(scb, ph);
        s = NextSentence(scb, NULL);
        if (s)
            next = TextToPhonetics(scb, s, 0);
    }
    mem_free(copy);
    if (!own)
        SCBF(scb, HWND, 0x10) = NULL;
    return SCBF(scb, int, 0x4c) < 0 ? SCBF(scb, int, 0x4c) : 0;
}

/* Start a playback thread for SCB +0x258 (the phonetics). */
// @10002090
int __cdecl play_start(BYTE *scb)
{
    DWORD *arg;
    unsigned long h;

    if (!SCBF(scb, HMODULE, 0x15c))
        return -110;
    if (!SCBF(scb, char *, 0x258))
        return -113;
    arg = mem_alloc(8);
    arg[0] = (DWORD)scb;
    h = FBV_BEGINTHREAD((void (__cdecl *)(void *))play_thread, 0, arg);
    arg[1] = (DWORD)h;
    if (h == (unsigned long)-1) {
        report_error(scb, -132);
        mem_free(arg);
        return -132;
    }
    SuspendThread((HANDLE)h);
    SetThreadPriority((HANDLE)arg[1], THREAD_PRIORITY_TIME_CRITICAL);
    ResumeThread((HANDLE)arg[1]);
    g_speaking++;
    return 0;
}

static void wav_fail(int code)
{
    FBV_LONGJMP(g_wav_jmp, code);
}

/* Render `phon` into a RIFF WAVE file (8 KB at a time). */
// @10002120
int __cdecl wav_write(BYTE *scb, char *phon, char *file)
{
    volatile HMMIO h = NULL;
    MMCKINFO riff, ck;
    PCMWAVEFORMAT fmt;
    const SPEECHHDR *hdr;
    BYTE *volatile buf = NULL;
    int r, n;

    if (SCBF(scb, int, 0x3b0))
        return -133;
    if (!SCBF(scb, HMODULE, 0x15c))
        return -110;
    SCBF(scb, char *, 0x264) = file;
    r = FBV_SETJMP(g_wav_jmp);
    if (r) {
        SCBF(scb, int, 0x3b0) = 0;
        backend_close(&SCBF(scb, int, 0), &SCBF(scb, int, 4));
        SCBF(scb, int, 0x4c) = r;
        return 0;
    }
    h = mmioOpenA(SCBF(scb, char *, 0x264), NULL, MMIO_ALLOCBUF | MMIO_CREATE | MMIO_WRITE);
    if (!h)
        wav_fail(-119);
    riff.fccType = mmioFOURCC('W', 'A', 'V', 'E');
    if (mmioCreateChunk(h, &riff, MMIO_CREATERIFF))
        wav_fail(-120);
    ck.ckid = mmioFOURCC('f', 'm', 't', ' ');
    ck.cksize = 16;
    if (mmioCreateChunk(h, &ck, 0))
        wav_fail(-120);
    SCBF(scb, char *, 0x258) = phon;
    g_scb = scb;
    backend_open(SCBF(scb, char *, 0x258), SCBF(scb, int, 0), SCBF(scb, int, 4));
    fmt.wf.nChannels = 1;
    fmt.wf.wFormatTag = WAVE_FORMAT_PCM;
    SCBF(scb, int, 0x3b0) = 1;
    hdr = SCBF(scb, SPEECHHDR *, SCB_HDR);
    fmt.wf.nSamplesPerSec = hdr->rate;
    if (hdr->bits == 16) {
        fmt.wf.nBlockAlign = 2;
        fmt.wf.nAvgBytesPerSec = hdr->rate * 2;
    } else {
        fmt.wf.nBlockAlign = 1;
        fmt.wf.nAvgBytesPerSec = hdr->rate;
    }
    fmt.wBitsPerSample = (WORD)hdr->bits;
    if (mmioWrite(h, (char *)&fmt, 16) != 16)
        wav_fail(-120);
    if (mmioAscend(h, &ck, 0))
        wav_fail(-120);
    ck.ckid = mmioFOURCC('d', 'a', 't', 'a');
    if (mmioCreateChunk(h, &ck, 0))
        wav_fail(-120);
    buf = mem_alloc(0x2000);
    while ((n = synth_render(SCBF(scb, DWORD, SCB_FLAGS), buf, 0x2000)) != 0)
        mmioWrite(h, (char *)buf, n);
    if (mmioAscend(h, &ck, 0))
        wav_fail(-120);
    if (mmioAscend(h, &riff, 0))
        wav_fail(-120);
    if (h)
        mmioClose(h, 0);
    SCBF(scb, int, 0x3b0) = 0;
    backend_close(&SCBF(scb, int, 0), &SCBF(scb, int, 4));
    if (buf)
        mem_free(buf);
    return 0;
}

// @10007cb0
int __stdcall Say(BYTE *scb, char *text)
{
    return say_text(scb, text);
}

// @10008090
int __stdcall SpeakPhonetics(BYTE *scb, char *phon)
{
    if (!phon)
        return -113;
    SCBF(scb, char *, 0x258) = phon;
    return play_start(scb);
}

// @100080c0
int __stdcall WritePhonetics(BYTE *scb, char *phon, char *file)
{
    return wav_write(scb, phon, file);
}
