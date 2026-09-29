/* Opening voices: font DLL loading, OpenSpeech /
   ChangeSpeech / CloseSpeech (SPEECH.C; FBVTV32.DLL 0x10001b50-0x10001f5f,
   0x10006ed0-0x10007ca7, 0x1000c6e0).  Fonts are found in the voices
   folder (src/voices.c), not the registry. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../include/fbv.h"

/* A message thread per OpenSpeech (the previous handle is simply
   overwritten).  Its parameter points into this frame, unused. */
// @10001f10
void __cdecl msg_thread_start(void)
{
    DWORD param;
    g_msg_thread = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)msg_thread_proc, &param, 0, &g_msg_thread_id);
}

// @10001f40
void __cdecl msg_thread_kill(HANDLE h, DWORD unused)
{
    (void)unused;
    TerminateThread(h, 0);
    WaitForSingleObject(h, INFINITE);
    CloseHandle(h);
}

/* Frees the buffers other threads post to it (message g_speech_msg,
   wParam 0x70c, lParam = memory). */
// @1000c6e0
void __cdecl msg_thread_proc(void)
{
    MSG m;
    while (GetMessageA(&m, NULL, 0, 0))
        if (m.message == g_speech_msg && (WORD)m.wParam == 0x70c && m.lParam)
            mem_free((void *)m.lParam);
}

// @10006ed0
BOOL __stdcall DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reason;
    (void)reserved;
    g_hinst = inst;
    g_speech_msg = RegisterWindowMessageA("Speech Engine");
    return TRUE;
}

/* The font version check, kept as the original x87 sequence: minor * 0.1,
   scaled by 0.1 until <= 1, plus major must not exceed 2.11 (minor 11 sits
   right on that boundary, so the exact rounding matters). */
static int version_ok(const int *major, const int *minor)
{
    static const double c01 = 0.1, c1 = 1.0, c211 = 2.11;
    double tmp;
    unsigned short sw;
    __asm__ volatile(
        "fildl %[mi]\n\t"
        "fmull %[c01]\n\t"
        "fcoml %[c1]\n\t"
        "fstpl %[tmp]\n\t"
        "fnstsw %%ax\n\t"
        "testb $0x41, %%ah\n\t"
        "jne 2f\n\t"
        "fldl %[tmp]\n\t"
        "fldl %[c1]\n"
        "1:\n\t"
        "fldl %[c01]\n\t"
        "fmul %%st(2), %%st\n\t"
        "fst %%st(2)\n\t"
        "fcomp %%st(1)\n\t"
        "fnstsw %%ax\n\t"
        "testb $0x41, %%ah\n\t"
        "je 1b\n\t"
        "fstp %%st(0)\n\t"
        "fstpl %[tmp]\n"
        "2:\n\t"
        "fildl %[ma]\n\t"
        "faddl %[tmp]\n\t"
        "fcompl %[c211]\n\t"
        "fnstsw %%ax\n\t"
        : "=a"(sw), [tmp] "=m"(tmp)
        : [mi] "m"(*minor), [ma] "m"(*major), [c01] "m"(c01), [c1] "m"(c1), [c211] "m"(c211)
        : "cc", "st", "st(1)", "st(2)");
    return (sw >> 8) & 0x41;                      /* C0|C3: version <= 2.11 */
}

static HGLOBAL res(HMODULE m, WORD id, const char *type)
{
    return LoadResource(m, FindResourceA(m, MAKEINTRESOURCE(id), type));
}

static void load_prosody(BYTE *scb)
{
    HMODULE m = SCBF(scb, HMODULE, 0x15c);
    if (res_load_dword(m, "PRIMSTRESSPITCHINCR", MAKEINTRESOURCE(10), (DWORD *)&g_prim_pitch)) {
        g_prim_pitch = 60;
        g_sec_pitch = 30;
        g_de_pitch = -30;
        g_prim_speed = -60;
        g_sec_speed = -40;
        g_de_speed = 40;
        return;
    }
    res_load_dword(m, "SECSTRESSPITCHINCR", MAKEINTRESOURCE(10), (DWORD *)&g_sec_pitch);
    res_load_dword(m, "DESTRESSPITCHINCR", MAKEINTRESOURCE(10), (DWORD *)&g_de_pitch);
    res_load_dword(m, "PRIMSTRESSSPEEDINCR", MAKEINTRESOURCE(10), (DWORD *)&g_prim_speed);
    res_load_dword(m, "SECSTRESSSPEEDINCR", MAKEINTRESOURCE(10), (DWORD *)&g_sec_speed);
    res_load_dword(m, "DESTRESSSPEEDINCR", MAKEINTRESOURCE(10), (DWORD *)&g_de_speed);
}

#define SPEECH_C "C:\\SPEECH\\NT\\CUSTOM\\SRC\\SPEECH.C"

/* Load the speech font DLL <Path>\<name>.DLL into the SCB: rules, tables,
   waveforms, prosody, kernel and default dictionaries. */
// @10007090
int __cdecl font_load(BYTE *scb, char *name)
{
    char path[0x80], dict[0x80] = "", full[0x200];
    HMODULE m;
    HRSRC r;
    HGLOBAL h, kern;
    const short *ver;
    const SPEECHHDR *hdr;
    const char *dictpath = NULL, *kname;
    DWORD n, dcase;
    int i;

    if (!voice_dir(path, 0x80)) {
        SCBF(scb, int, 0x4c) = -112;
        SCBF(scb, HMODULE, 0x15c) = NULL;
        return -112;
    }
    strcpy((char *)scb + 0x5c, path);
    strcpy(full, (char *)scb + 0x5c);
    strcat(full, "\\");
    strcat(full, name);
    strcat(full, ".DLL");
    strcpy((char *)scb + 0xdc, full);
    m = LoadLibraryA(full);
    SCBF(scb, HMODULE, 0x15c) = m;
    if ((DWORD)m < 0x20) {
        SCBF(scb, int, 0x4c) = -112;
        SCBF(scb, HMODULE, 0x15c) = NULL;
        return -112;
    }
    h = NULL;
    r = FindResourceA(m, "VERSIONNUMBER", MAKEINTRESOURCE(10));
    if (r)
        h = LoadResource(SCBF(scb, HMODULE, 0x15c), r);
    if (r && h) {
        ver = LockResource(h);
        SCBF(scb, int, 0x50) = ver[0];
        SCBF(scb, int, 0x54) = ver[1];
        FreeResource(h);
    } else {
        SCBF(scb, int, 0x50) = -1;
        SCBF(scb, int, 0x54) = -1;
    }
    if (!version_ok(&SCBF(scb, int, 0x50), &SCBF(scb, int, 0x54))) {
        SCBF(scb, int, 0x4c) = -112;
        SCBF(scb, HMODULE, 0x15c) = NULL;
        return -112;
    }
    if (res_load_dword(SCBF(scb, HMODULE, 0x15c), "NUMRULEPASSES", MAKEINTRESOURCE(10), &n)) {
        FreeLibrary(SCBF(scb, HMODULE, 0x15c));
        SCBF(scb, HMODULE, 0x15c) = NULL;
        return -111;
    }
    SCBF(scb, DWORD, 0x230) = n;
    for (i = 0; i < (int)n; i++) {
        ((HGLOBAL *)(scb + 0x160))[i] = res(SCBF(scb, HMODULE, 0x15c), (WORD)(300 + i), "RULE");
        if (!((HGLOBAL *)(scb + 0x160))[i])
            assert_fail("lpSCB->hRULE[counter] != NULL", 0x126, SPEECH_C);
    }
    m = SCBF(scb, HMODULE, 0x15c);
    SCBF(scb, HGLOBAL, 0x22c) = res(m, 350, "RULE");
    m = SCBF(scb, HMODULE, 0x15c);
    r = FindResourceA(m, MAKEINTRESOURCE(354), "RULE");
    SCBF(scb, HGLOBAL, 0x228) = r ? LoadResource(SCBF(scb, HMODULE, 0x15c), r) : NULL;
    SCBF(scb, HGLOBAL, SCB_H_DEMI) = res(SCBF(scb, HMODULE, 0x15c), 258, "DEMI");
    if (!SCBF(scb, HGLOBAL, SCB_H_DEMI))
        assert_fail("lpSCB->hDEMI != (HGLOBAL)NULL", 0x13b, SPEECH_C);
    SCBF(scb, HGLOBAL, 0x234) = res(SCBF(scb, HMODULE, 0x15c), 256, "SPEECH_HDR");
    if (!SCBF(scb, HGLOBAL, 0x234))
        assert_fail("lpSCB->hSPEECH_HDR != (HMODULE)NULL", 0x140, SPEECH_C);
    SCBF(scb, HGLOBAL, SCB_H_REC238) = res(SCBF(scb, HMODULE, 0x15c), 257, "MOUTH_SHAPES");
    load_pcmd(scb);
    load_inst(scb);
    SCBF(scb, HGLOBAL, SCB_H_DELTA) = NULL;
    hdr = LockResource(SCBF(scb, HGLOBAL, 0x234));
    SCBF(scb, const SPEECHHDR *, SCB_HDR) = hdr;
    if (hdr->flags & 4) {
        SCBF(scb, HGLOBAL, SCB_H_DELTA) = res(SCBF(scb, HMODULE, 0x15c), 259, "DELTA_TABLE");
        if (!SCBF(scb, HGLOBAL, SCB_H_DELTA))
            assert_fail("lpSCB->hDeltaTable != (HMODULE)NULL", 0x17a, SPEECH_C);
    }
    hdr = SCBF(scb, const SPEECHHDR *, SCB_HDR);
    SCBF(scb, DWORD, 0x3b8) = hdr->rate / hdr->f4;
    load_prosody(scb);

    r = FindResourceA(SCBF(scb, HMODULE, 0x15c), MAKEINTRESOURCE(100), "KERNEL_DIC");
    if (r)
        kern = LoadResource(SCBF(scb, HMODULE, 0x15c), r);
    else {
        kern = NULL;
        SCBF(scb, int, SCB_D_KERNEL) = 0;
    }
    SCBF(scb, int, SCB_D_INAPI) = 0;
    if (kern) {
        kname = LockResource(kern);
        strcpy((char *)scb + SCB_KERNEL_NAME, kname);
        wsprintfA(full, "%s\\%s", (char *)scb + 0x5c, kname);
        FreeResource(kern);
        dict_push(full, 1);
        SCBF(scb, int, SCB_D_KERNEL) = 1;
        SCBF(scb, BYTE *, SCB_D_ENTRIES) = NULL;
        SCBF(scb, char *, SCB_D_POOL) = NULL;
        SCBF(scb, DWORD, SCB_D_COUNT) = 0;
        SCBF(scb, DWORD, SCB_D_POOLSIZE) = 0;
        SCBF(scb, BYTE *, SCB_D_BASE) = NULL;
        SCBF(scb, char *, SCB_D_MAPNAME) = NULL;
        SCBF(scb, DWORD, SCB_D_HFILE) = 0;
        SCBF(scb, HANDLE, SCB_D_HMAP) = NULL;
        SCBF(scb, DWORD, SCB_D_HEAP) = 0;
    }
    if (voice_default_dict(dict, 0x80, name) == 1) {
        strcpy((char *)scb + SCB_D_PATH, dict);
        strcpy(full, (char *)scb + 0x5c);
        strcat(full, "\\");
        strcat(full, dict);
        dictpath = full;
    }
    if (res_load_dword(SCBF(scb, HMODULE, 0x15c), "DICTIONARYCASE", MAKEINTRESOURCE(10), &dcase))
        SCBF(scb, int, 0x278) = 1;
    else
        SCBF(scb, int, 0x278) = (int)dcase;
    i = dict_push(dictpath, 1);
    if (i == -106 || i == -105 || i == -109)
        i = -200;                                 /* W_NO_DICTIONARY */
    return i;
}

static int load_handles(BYTE *scb, const char *countname, int off_list, int off_n, WORD first, const char *type,
                        int line)
{
    HGLOBAL *list;
    int i;
    if (res_load_dword(SCBF(scb, HMODULE, 0x15c), countname, MAKEINTRESOURCE(10), &SCBF(scb, DWORD, off_n)))
        return -111;
    list = mem_alloc(SCBF(scb, DWORD, off_n) * 4);
    SCBF(scb, HGLOBAL *, off_list) = list;
    if (!list)
        return -101;
    for (i = 0; i < SCBF(scb, int, off_n); i++, list++) {
        *list = res(SCBF(scb, HMODULE, 0x15c), (WORD)(first + i), type);
        if (!*list)
            assert_fail("*lpH != (HGLOBAL)NULL", line, SPEECH_C);
    }
    return 0;
}

// @10007820
int __cdecl load_inst(BYTE *scb)
{
    return load_handles(scb, "NUMINSTRESOURCES", SCB_P_H_INST, 0x248, 400, "INST", 0x86);
}

// @100078d0
int __cdecl load_pcmd(BYTE *scb)
{
    return load_handles(scb, "NUMPCMRESOURCES", SCB_P_H_PCMD, 0x250, 500, "PCMD", 0xae);
}

static void free_handles(BYTE *scb, int off_list, int off_n)
{
    HGLOBAL *list = SCBF(scb, HGLOBAL *, off_list);
    int i;
    if (!list)
        return;
    for (i = 0; i < SCBF(scb, int, off_n); i++)
        FreeResource(*list++);
    mem_free(SCBF(scb, HGLOBAL *, off_list));
    SCBF(scb, HGLOBAL *, off_list) = NULL;
}

// @10007ba0
void __cdecl free_inst(BYTE *scb)
{
    free_handles(scb, SCB_P_H_INST, 0x248);
}

// @10007bf0
void __cdecl free_pcmd(BYTE *scb)
{
    free_handles(scb, SCB_P_H_PCMD, 0x250);
}

/* Release the font and all dictionaries (each slot is reopened and closed
   again; the status field ends with the last result). */
// @10007a20
void __cdecl font_unload(BYTE *scb)
{
    HGLOBAL *h = (HGLOBAL *)(scb + 0x160);
    int i;

    for (i = 0; i < SCBF(scb, int, 0x230); i++, h++)
        if (*h) {
            FreeResource(*h);
            *h = NULL;
        }
    if (SCBF(scb, HGLOBAL, 0x22c)) {
        FreeResource(SCBF(scb, HGLOBAL, 0x22c));
        SCBF(scb, HGLOBAL, 0x22c) = NULL;
    }
    FreeResource(SCBF(scb, HGLOBAL, SCB_H_DEMI));
    FreeResource(SCBF(scb, HGLOBAL, 0x234));
    FreeResource(SCBF(scb, HGLOBAL, SCB_H_REC238));
    if (SCBF(scb, HGLOBAL, 0x228))
        FreeResource(SCBF(scb, HGLOBAL, 0x228));
    if (SCBF(scb, HGLOBAL, SCB_H_DELTA))
        FreeResource(SCBF(scb, HGLOBAL, SCB_H_DELTA));
    free_pcmd(scb);
    free_inst(scb);
    if (SCBF(scb, HMODULE, 0x15c)) {
        FreeLibrary(SCBF(scb, HMODULE, 0x15c));
        SCBF(scb, HMODULE, 0x15c) = NULL;
    }
    for (i = SCBF(scb, int, SCB_D_NSLOTS) - 1; i >= 0; i--) {
        DICTSLOT *s = &SCBF(scb, DICTSLOT *, SCB_D_SLOTS)[i];
        SCBF(scb, BYTE *, SCB_D_ENTRIES) = s->entries;
        SCBF(scb, char *, SCB_D_POOL) = s->pool;
        SCBF(scb, DWORD, SCB_D_COUNT) = s->count;
        SCBF(scb, DWORD, SCB_D_POOLSIZE) = s->poolsize;
        SCBF(scb, BYTE *, SCB_D_BASE) = s->base;
        SCBF(scb, HANDLE, SCB_D_HMAP) = s->hmap;
        SCBF(scb, char *, SCB_D_MAPNAME) = s->mapname;
        SCBF(scb, DWORD, SCB_D_HFILE) = s->hfile;
        SCBF(scb, DWORD, SCB_D_HEAP) = s->heap;
        SCBF(scb, int, 0x4c) = (short)dict_open_current(NULL);
    }
    SCBF(scb, BYTE *, SCB_D_ENTRIES) = NULL;
    SCBF(scb, char *, SCB_D_POOL) = NULL;
    SCBF(scb, DWORD, SCB_D_COUNT) = 0;
    SCBF(scb, DWORD, SCB_D_POOLSIZE) = 0;
    SCBF(scb, BYTE *, SCB_D_BASE) = NULL;
    SCBF(scb, char *, SCB_D_MAPNAME) = NULL;
    SCBF(scb, DWORD, SCB_D_HFILE) = 0;
    SCBF(scb, HANDLE, SCB_D_HMAP) = NULL;
    SCBF(scb, DWORD, SCB_D_HEAP) = 0;
}

/* Create a speech control block for the font `font` (upper-cased
   in place).  Always returns the SCB; its status field (+0x4c) holds the
   error, e.g. -112 when no font could be loaded. */
// @10006f10
BYTE *__stdcall OpenSpeech(HWND hwnd, WORD mode, char *font)
{
    char pid[0x200], name[0x200];
    BYTE *scb;
    int r;

    _itoa((int)GetCurrentProcessId(), pid, 10);
    strcpy(g_proc_name, "FB_");
    strcat(g_proc_name, pid);
    msg_thread_start();
    scb = mem_alloc_shared(SCB_SIZE);             /* (0x3bc in the original) */
    g_err_scb = scb;
    SCBF(scb, int, SCB_SENT_PAUSE) = -1;          /* added: original sentence pauses */
    SCBF(scb, int, 0) = 5;                        /* pitch */
    SCBF(scb, int, 4) = 5;                        /* speed */
    SCBF(scb, int, 8) = -1;
    SCBF(scb, HWND, 0x3c) = hwnd;                 /* notification windows ... */
    SCBF(scb, HWND, 0x20) = hwnd;
    SCBF(scb, HWND, 0x2c) = hwnd;
    SCBF(scb, HWND, 0x10) = hwnd;
    SCBF(scb, UINT, 0x40) = g_speech_msg;         /* ... messages ... */
    SCBF(scb, UINT, 0x30) = g_speech_msg;
    SCBF(scb, UINT, 0x24) = g_speech_msg;
    SCBF(scb, UINT, 0x14) = g_speech_msg;
    SCBF(scb, int, 0x18) = 100;                   /* ... and wParams: SPEECH_COMPLETE */
    SCBF(scb, int, 0x28) = 101;                   /* SPEECH_MOUTH_SYNC */
    SCBF(scb, int, 0x34) = 102;                   /* SPEECH_WORD_SYNC */
    SCBF(scb, int, 0x44) = 103;                   /* SPEECH_USER_SYNC */
    SCBF(scb, int, 0x48) = 0;
    SCBF(scb, int, 0x38) = 0;
    SCBF(scb, int, 0x1c) = 0;
    SCBF(scb, int, 0x260) = 0;
    SCBF(scb, int, 0x58) = '|';                   /* bookmark character */
    SCBF(scb, int, 0x4c) = 0;
    SCBF(scb, int, 0xc) = -1;
    name[0] = 0;
    font_lookup(font, name, sizeof name);
    SCBF(scb, void *, 0x270) = (void *)dict_find_user;   /* (only tested for non-NULL) */
    SCBF(scb, int, 0x274) = 1;
    SCBF(scb, DWORD, SCB_FLAGS) = mode;
    SCBF(scb, int, SCB_D_NSLOTS) = 0;
    if (name[0]) {
        r = font_load(scb, name);
        if (r) {
            SCBF(scb, int, 0x4c) = r;
            return scb;
        }
    } else
        SCBF(scb, int, 0x4c) = -112;
    SCBF(scb, int, 0x3b0) = 0;
    return scb;
}

// @10007980
void __stdcall CloseSpeech(BYTE *scb)
{
    PostThreadMessageA(g_play_thread_id, g_speech_msg, 0x708, 0);
    g_err_scb = scb;
    while (g_speaking)
        Sleep(50);
    font_unload(scb);
    if (SCBF(scb, void *, SCB_D_SLOTS))
        mem_free(SCBF(scb, void *, SCB_D_SLOTS));
    if (SCBF(scb, void *, 0x260)) {
        mem_free(SCBF(scb, void *, 0x260));
        SCBF(scb, void *, 0x260) = NULL;
    }
    mem_free(scb);
    msg_thread_kill(g_msg_thread, g_msg_thread_id);
}

/* Switch the SCB to another font (no lookup: `font` is the font file's name
   itself, upper-cased in place). */
// @10007c40
int __stdcall ChangeSpeech(BYTE *scb, WORD mode, char *font)
{
    int r;
    SCBF(scb, DWORD, SCB_FLAGS) = mode;
    if (!font)
        return 0;
    if (g_speaking)
        return -116;
    font_unload(scb);
    CharUpperA(font);
    SCBF(scb, int, 0x4c) = 0;
    r = font_load(scb, font);
    if (r > -200)
        g_err_scb = scb;
    return r;
}
