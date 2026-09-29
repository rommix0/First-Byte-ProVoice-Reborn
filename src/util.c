/* Memory, error reporting and speech-font data access
   (FBVTV32.DLL 0x10001a20, 0x100023e0-0x10002861). */
#include <stdio.h>
#include "../include/fbv.h"

/* Show the message for an engine error code unless the SCB disabled error
   display (OpenSpeech mode flag DISABLE_ERR_DISPLAY). */
// @10001a20
void __cdecl report_error(BYTE *scb, int code)
{
    char msg[128];
    const char *text;

    if (SCBF(scb, DWORD, SCB_FLAGS) & 8)
        return;
    memset(msg, 0, sizeof msg);
    switch (code) {
    case -132: text = "Unable to create a thread"; break;
    case -128: text = "String Exceeded 8K Max. Unable to Convert String to Phonetics"; break;
    case -127: text = "Speech Font Error: Error Enumerating Registry Key"; break;
    case -126: text = "Speech Font Error: Error Querying Registry Key"; break;
    case -125: text = "Speech Font Error: Error Opening Registry Key"; break;
    case -116: text = "Speech Is In Progress. Unable to Change Speech Font.Abort Speech to Change Font"; break;
    case -112: text = "Cannot load the speech font"; break;
    case -109: text = "Cannot open dictionary file"; break;
    case -108: text = "Cannot unmap a dictionary"; break;
    case -106: text = "Cannot map of dictionary."; break;
    case -102: text = "Problem disposing memory"; break;
    case -101: text = "Problem allocating memory"; break;
    default:   text = "Unexpected error"; break;
    }
    lstrcpyA(msg, text);
    MessageBoxA(GetFocus(), msg, "ProVoice for Win32", MB_OK | MB_ICONHAND | MB_TASKMODAL);
}

// @100023e0
void *__stdcall mem_alloc(DWORD size)
{
    HGLOBAL h = GlobalAlloc(GHND, size);
    if (!h) {
        report_error(g_err_scb, -101);           /* E_MEM_ALLOC */
        return NULL;
    }
    return GlobalLock(h);
}

/* Memory handed to the caller (phonetics buffers): shareable. */
// @10002410
void *__stdcall mem_alloc_shared(DWORD size)
{
    return GlobalLock(GlobalAlloc(GMEM_DDESHARE | GHND, size));
}

/* 0 on success, -1 if GlobalFree failed. */
// @10002430
int __stdcall mem_free(void *p)
{
    HGLOBAL h = GlobalHandle(p);
    GlobalUnlock(h);
    return GlobalFree(h) == NULL ? 0 : -1;
}

// @10002460
void *__stdcall mem_realloc(void *p, DWORD size)
{
    HGLOBAL h;
    if (!p)
        return mem_alloc(size);
    h = GlobalHandle(p);
    GlobalUnlock(h);
    h = GlobalReAlloc(h, size, GMEM_MOVEABLE);
    if (!h) {
        report_error(g_err_scb, -101);
        return NULL;
    }
    return GlobalLock(h);
}

/* atoi without overflow checks; digits per the engine's ctype table. */
// @100024c0
int __stdcall str_atoi(const char *s)
{
    int neg = 0;
    unsigned v = 0;
    if (*s == '-') {
        s++;
        neg = 1;
    }
    if (*s == '+')
        s++;
    while (CRT_ISDIGIT(*s))
        v = v * 10 + (*s++ - '0');
    return neg ? -(int)v : (int)v;
}

/* Debug-build assertion box ("%s fails in %s(%d)"). */
// @10002540
int __stdcall assert_fail(const char *expr, int line, const char *file)
{
    sprintf(g_assert_buf, "%s fails in %s(%d)", expr, file, line);
    return MessageBoxA(GetFocus(), g_assert_buf, "ASSERT", MB_OK | MB_ICONHAND | MB_TASKMODAL);
}

/* Read the first DWORD of a resource (NUM*RESOURCES and similar). */
// @10002580
int __stdcall res_load_dword(HMODULE mod, LPCSTR name, LPCSTR type, DWORD *out)
{
    HRSRC r = FindResourceA(mod, name, type);
    HGLOBAL h;
    if (!r)
        return -1;
    h = LoadResource(mod, r);
    if (!h)
        return -1;
    *out = *(DWORD *)LockResource(h);
    FreeResource(h);
    return 0;
}

/* Q15 crossfade: (b * (0x7fff - frac) + a * frac) * 2, rounded to 16 bits
   away from zero.  The doubling wraps like the original 32-bit arithmetic. */
// @100025e0
int __stdcall mix_q15(short a, short b, short frac)
{
    int x = (int)((unsigned)(b * (0x7fff - frac) + a * frac) * 2u);
    if (x > 0)
        return (x + 0x8000) >> 16;
    if (x < 0)
        return (x - 0x8000) >> 16;
    return 0;
}

/* 16-bit delta-compressed waveform: int16 start sample, then one 8-bit code
   per sample into the font's 256 x int16 DELTA_TABLE (US 4,617,645). */
// @10002630
void __cdecl wave_decode16(short *dst, const INSTREC *rec)
{
    const short *table = LockResource(SCBF(g_scb, HGLOBAL, SCB_H_DELTA));
    const BYTE *src = (const BYTE *)LockResource(*SCBF(g_scb, HGLOBAL *, SCB_P_H_PCMD)) + rec->off;
    int n = (int)(rec->len >> 1);
    short s = (short)(src[0] | src[1] << 8);
    src += 2;
    *dst++ = s;
    if (n > 1)
        for (n--; n; n--) {
            s += table[*src++];
            *dst++ = s;
        }
}

/* 8-bit delta-compressed waveform: u8 start sample, then two 4-bit codes per
   byte (low nibble first) into a byte table. */
// @100026a0
void __cdecl wave_decode8(BYTE *dst, const INSTREC *rec)
{
    const BYTE *table = LockResource(SCBF(g_scb, HGLOBAL, SCB_H_DELTA));
    const BYTE *src = (const BYTE *)LockResource(*SCBF(g_scb, HGLOBAL *, SCB_P_H_PCMD)) + rec->off;
    int len = (int)rec->len;
    BYTE s = *src++;
    *dst++ = s;
    if (len > 1)
        for (unsigned n = (unsigned)len >> 1; n; n--) {
            BYTE b = *src++;
            *dst++ = s += table[b & 0xf];
            *dst++ = s += table[b >> 4];
        }
}

// @10002710
void __cdecl font_copy_rec238(void *dst, DWORD size, DWORD index)
{
    const BYTE *p = LockResource(SCBF(g_scb, HGLOBAL, SCB_H_REC238));
    memcpy(dst, p + index * size, size);
}

// @10002750
void __cdecl font_copy_inst(void *dst, DWORD size, DWORD index)
{
    const BYTE *p = LockResource(*SCBF(g_scb, HGLOBAL *, SCB_P_H_INST));
    memcpy(dst, p + index * size, size);
}

/* Fetch one waveform's samples, decoding delta-compressed fonts. */
// @10002790
void __cdecl wave_get(void *dst, const INSTREC *rec)
{
    const SPEECHHDR *hdr = SCBF(g_scb, SPEECHHDR *, SCB_HDR);
    if (hdr->flags & 4) {
        if (hdr->bits == 16)
            wave_decode16(dst, rec);
        else
            wave_decode8(dst, rec);
        return;
    }
    memcpy(dst, (const BYTE *)LockResource(*SCBF(g_scb, HGLOBAL *, SCB_P_H_PCMD)) + rec->off, rec->len);
}

/* DEMI: two P x P tables of u32 (left then right demi-diphone), [prev*P+cur]. */
// @10002800
DWORD __cdecl demi_left(DWORD prev, DWORD cur)
{
    DWORD n = SCBF(g_scb, SPEECHHDR *, SCB_HDR)->nphon;
    const DWORD *t = LockResource(SCBF(g_scb, HGLOBAL, SCB_H_DEMI));
    return t[prev * n + cur];
}

// @10002830
DWORD __cdecl demi_right(DWORD prev, DWORD cur)
{
    DWORD n = SCBF(g_scb, SPEECHHDR *, SCB_HDR)->nphon;
    const DWORD *t = LockResource(SCBF(g_scb, HGLOBAL, SCB_H_DEMI));
    return t[n * n + prev * n + cur];
}
