/* fbvtest -- equivalence oracle for the FBVTV32 decompilation.

   Drives the engine through a fixed corpus and prints a digest: phonetics,
   PCM length + FNV-1a hash, parameter and dictionary results.  Run it once
   against the original DLL and once against the recompiled one; the two
   digests must be identical.

     fbvtest [--quick] ENGINE.DLL > digest.txt

   Fonts come from the ProVoice SpeechFonts registry key (read-only). */
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define DISABLE_ERR_DISPLAY 0x0008   /* OpenSpeech mode: no message boxes */

/* long enough to make the engine's internal queues compact and grow */
#define LONG_TEXT \
    "Four score and seven years ago our fathers brought forth on this continent a new nation, " \
    "conceived in liberty, and dedicated to the proposition that all men are created equal. " \
    "Now we are engaged in a great civil war, testing whether that nation, or any nation so " \
    "conceived and so dedicated, can long endure. We are met on a great battlefield of that war. " \
    "We have come to dedicate a portion of that field, as a final resting place for those who " \
    "here gave their lives that that nation might live. It is altogether fitting and proper that " \
    "we should do this. But, in a larger sense, we can not dedicate, we can not consecrate, we can " \
    "not hallow this ground. The brave men, living and dead, who struggled here, have consecrated " \
    "it, far above our poor power to add or detract. The world will little note, nor long remember " \
    "what we say here, but it can never forget what they did here. It is for us the living, rather, " \
    "to be dedicated here to the unfinished work which they who fought here have thus far so nobly " \
    "advanced. It is rather for us to be here dedicated to the great task remaining before us, that " \
    "from these honored dead we take increased devotion to that cause for which they gave the last " \
    "full measure of devotion, that we here highly resolve that these dead shall not have died in " \
    "vain, that this nation, under God, shall have a new birth of freedom, and that government of " \
    "the people, by the people, for the people, shall not perish from the earth. Supercalifragilistic" \
    "expialidocious antidisestablishmentarianism pneumonoultramicroscopicsilicovolcanoconiosis " \
    "1234567890123456789 $9,876,543.21 12:34:56 1/2/3456 A.B.C.D.E.F.G. XYZZY PLUGH"

typedef void *SCB;
#pragma pack(push, 1)   /* the engine returns the on-disk entry layout */
typedef struct { WORD type; LPSTR word; LPSTR phon; } DICTREC;
#pragma pack(pop)
typedef SCB   (WINAPI *OpenSpeech_t)(HWND, WORD, LPSTR);
typedef void  (WINAPI *CloseSpeech_t)(SCB);
typedef int   (WINAPI *ChangeSpeech_t)(SCB, WORD, LPSTR);
typedef LPSTR (WINAPI *TextToPhonetics_t)(SCB, LPSTR, WORD);
typedef int   (WINAPI *FreePhoneticsBuffer_t)(LPSTR);
typedef int   (WINAPI *SetSpeechParameter_t)(SCB, WORD, LONG);
typedef int   (WINAPI *GetSpeechParameter_t)(SCB, WORD, LONG *);
typedef int   (WINAPI *DictAdd_t)(SCB, LPSTR);
typedef DICTREC *(WINAPI *DictFind_t)(SCB, LPSTR);
typedef DICTREC *(WINAPI *DictGetEntry_t)(SCB, WORD);
typedef int   (WINAPI *DictInsert_t)(SCB, LPSTR, LPSTR, DWORD);
typedef int   (WINAPI *DictDelete_t)(SCB, LPSTR);
typedef DWORD (WINAPI *DictNumEntries_t)(SCB);
typedef int   (WINAPI *DictSave_t)(SCB, LPSTR);
typedef int   (WINAPI *DictActivate_t)(SCB, BOOL);
typedef int   (WINAPI *DictNew_t)(SCB, LPSTR);
typedef int   (WINAPI *WritePhonetics_t)(SCB, LPSTR, LPSTR);
typedef LPSTR (WINAPI *NextSentence_t)(SCB, LPSTR);
typedef WORD  (WINAPI *SpeechVersion_t)(void);
typedef LONG  (__cdecl *OpenBackend_t)(SCB, LPSTR);
typedef int   (__cdecl *CloseBackend_t)(SCB);
typedef LONG  (__cdecl *GetPCMdata_t)(SCB, LPSTR, LONG);
typedef int   (__cdecl *GetFontWaveFormat_t)(SCB, WAVEFORMATEX *);
typedef int   (__cdecl *ConvertSpeechParam_t)(SCB, WORD, WORD, WORD *);
typedef int   (__cdecl *ConvertToAttrib_t)(SCB, WORD, WORD, WORD *);
typedef int   (__cdecl *GetEvents_t)(SCB, BYTE *, DWORD, int *, int);

#define API(name) static name##_t name;
API(OpenSpeech) API(CloseSpeech) API(ChangeSpeech) API(TextToPhonetics) API(FreePhoneticsBuffer)
API(SetSpeechParameter) API(GetSpeechParameter) API(DictAdd) API(DictFind) API(DictGetEntry)
API(DictInsert) API(DictDelete) API(DictNumEntries) API(DictSave) API(DictActivate) API(SpeechVersion) API(DictNew) API(WritePhonetics) API(NextSentence)
API(OpenBackend) API(CloseBackend) API(GetPCMdata) API(GetFontWaveFormat)
API(ConvertSpeechParam) API(ConvertToAttrib) API(GetEvents)

static unsigned long long fnv(const void *p, size_t n, unsigned long long h)
{
    const unsigned char *b = p;
    while (n--) h = (h ^ *b++) * 0x100000001b3ULL;
    return h;
}

static char pcm[16 << 20];

/* the engine writes into string arguments (e.g. CharUpperA on the font name),
   so every string passed in is a writable copy */
static char *W(const char *s)
{
    static char pool[16][16384];
    static int next;
    char *d = pool[next++ & 15];
    lstrcpynA(d, s, sizeof pool[0]);
    return d;
}

/* speak through the backend; print phonetics digest and PCM hash */
static void render(SCB scb, const char *tag, char *text)
{
    LPSTR phon = text[0] == '=' ? text + 1 : TextToPhonetics(scb, W(text), 0);
    if (!phon) { printf("  %s: TextToPhonetics NULL\n", tag); return; }
    printf("  %s: phon %s\n", tag, phon);
    LONG r = OpenBackend(scb, phon);
    DWORD total = 0;
    if (r == 0) {
        for (int calls = 0; calls < 200000 && total + 4096 <= sizeof pcm; calls++) {
            LONG n = GetPCMdata(scb, pcm + total, 4096);
            if (n <= 0) break;
            total += n;
        }
        CloseBackend(scb);
    }
    printf("  %s: backend %ld pcm %lu fnv %016llx\n", tag, r, total, fnv(pcm, total, 0xcbf29ce484222325ULL));
    if (text[0] != '=') FreePhoneticsBuffer(phon);
}

static void font_cases(const char *font, int quick)
{
    SCB scb = OpenSpeech(NULL, DISABLE_ERR_DISPLAY, W(font));
    int status = scb ? *(int *)((char *)scb + 0x4c) : -9999;
    printf("font %s: open %s status %d\n", font, scb ? "ok" : "NULL", status);
    if (!scb || status < 0) return;
    WAVEFORMATEX wf = {0};
    GetFontWaveFormat(scb, &wf);
    printf("  format %lu %u %u\n", wf.nSamplesPerSec, wf.wBitsPerSample, wf.nChannels);
    static char *texts[] = {
        "Hello, this is a test of the speech engine.",
        "Mr. Smith paid $42.50 on 3/14/1997 at 10:30. Isn't that interesting? The U.S.A. said NO!",
        "The quick brown fox jumps over the lazy dog; 1,234,567 times -- really?",
        LONG_TEXT,
    };
    for (int i = 0; i < (quick ? 1 : 4); i++) {
        char tag[16]; sprintf(tag, "t%d", i);
        render(scb, tag, texts[i]);
    }
    {   /* WritePhonetics: a WAV file through the mmio writer */
        char tmp[MAX_PATH];
        GetTempPathA(sizeof tmp, tmp);
        strcat(tmp, "fbvtest.wav");
        DeleteFileA(tmp);
        LPSTR ph = TextToPhonetics(scb, W(texts[0]), 0);
        int r = WritePhonetics(scb, ph, W(tmp));
        HANDLE h = CreateFileA(tmp, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        DWORD got = 0;
        if (h != INVALID_HANDLE_VALUE) { ReadFile(h, pcm, sizeof pcm, &got, NULL); CloseHandle(h); }
        printf("  wav: %d %lu bytes fnv %016llx status %d\n", r, got, fnv(pcm, got, 0xcbf29ce484222325ULL),
               *(int *)((char *)scb + 0x4c));
        /* an unwritable path: mmioOpen fails, the writer longjmps out (-119) */
        strcpy(tmp + strlen(tmp) - strlen("fbvtest.wav"), "no such dir\\x.wav");
        r = WritePhonetics(scb, ph, W(tmp));
        printf("  wav bad path: %d status %d busy %d\n", r, *(int *)((char *)scb + 0x4c),
               *(int *)((char *)scb + 0x3b0));
        *(int *)((char *)scb + 0x4c) = 0;
        if (ph) FreePhoneticsBuffer(ph);
    }
    if (!quick) {   /* NextSentence: the font's sentence splitter */
        LPSTR s = NextSentence(scb, W("Hello there. Mr. Smith paid $4.50 for 3.5 lbs! Is it 10:30 a.m. yet? "
                                      "Yes; it is... \"Quoted.\" (Aside.) Last one"));
        for (int i = 0; s && i < 20; i++, s = NextSentence(scb, NULL))
            printf("  sent%d: [%s]\n", i, s);
        s = NextSentence(scb, W(LONG_TEXT));
        int n = 0;
        unsigned long long hsh = 0xcbf29ce484222325ULL;
        for (; s && n < 200; n++, s = NextSentence(scb, NULL))
            hsh = fnv(s, strlen(s) + 1, hsh);
        printf("  long: %d sentences fnv %016llx\n", n, hsh);
    }
    if (!quick) {
        /* TextToPhonetics mode 1 (phonetics for a dictionary: no intonation) and
           sentence types for the intonation pass */
        static char *more[] = {
            "Is it raining? No, it is not! Well... maybe; I think so: yes.",
            "Why? Because! \"Quoted words,\" she said (softly) -- and left.",
            "One. Two? Three! Four, five; six: seven... eight -- nine.",
            /* Latin-1: the engine classifies bytes >= 0x80 through its ctype quirk */
            "Caf\xe9 na\xefve fa\xe7" "ade M\xfcller Stra\xdf" "e \xf1" "and\xfa \xa9" "1997 \xbd \xbc 12\xb0 \x80\x81\x85 \xfe\xff.",
        };
        for (int i = 0; i < 5; i++) {
            LPSTR ph = TextToPhonetics(scb, W(i < 4 ? more[i] : texts[1]), 1);
            printf("  m1.%d: %s\n", i, ph ? ph : "(null)");
            if (ph) FreePhoneticsBuffer(ph);
        }
        for (int i = 0; i < 4; i++) {
            char tag[16]; sprintf(tag, "s%d", i);
            render(scb, tag, more[i]);
        }
        /* phonetic strings exercising every command of the phonetic language */
        static char *phon[] = {
            "=\\120H h\\-El\\'o \\D2 w\\\"Rld \\D300M \\^ \\P50 \\S5 \\V5 t\\'Est",
            "=\\[3 h\\'El \\[3M o \\[ \\]4 w\\'R \\]4M ld \\] \\\\ \\| \\/ \\- \\-5 \\80 \\300H \\999H \\-20H \\250 a \\-150 a",
            "=\\Q7 h~\\'El#o \\Dx \\Px \\Sx \\Vx \\+12 \\40H \\ \\D0 \\D1M s\\'Ev\\-%n \\S9 \\S-3 \\V0 \\V9 \\P0 \\P99",
            "=\\S-9 f\\'Ast \\S9 sl\\'o \\S0 \\V1 kw\\'aY\\-%t \\V7 l\\'Ud \\P1 l\\'o \\P9 h\\'aY \\D4",
            "=\\\x80\x81 a \\\x85H a \\D\x80M b \\\xfe c \xe9\xfc",    /* high bytes after commands */
        };
        for (int i = 0; i < 5; i++) {
            char tag[16]; sprintf(tag, "ph%d", i);
            render(scb, tag, phon[i]);
        }
        static const struct { WORD id; LONG v; } set[] = { {0, 3}, {1, 180}, {2, 250}, {1, 40}, {2, 60}, {0, 9} };
        for (int i = 0; i < 6; i++) {
            int r = SetSpeechParameter(scb, set[i].id, set[i].v);
            char tag[16]; sprintf(tag, "p%d", i);
            printf("  set %u=%ld -> %d\n", set[i].id, set[i].v, r);
            render(scb, tag, texts[0]);
        }
        for (WORD id = 0; id < 33; id++) {
            if (id == 22)          /* an addition (sentence pause): see pausetest */
                continue;
            /* some ids (e.g. the wave format) fill more than a LONG */
            static LONG buf[64];
            memset(buf, 0x5a, sizeof buf);
            int r = GetSpeechParameter(scb, id, buf);
            LONG v = buf[0];
            if (id == 30 && r == 0) printf("  get %u -> %d \"%s\"\n", id, r, (char *)v);
            else if (id == 31) printf("  get %u -> %d\n", id, r);
            else printf("  get %u -> %d %ld\n", id, r, v);
        }
        for (WORD t = 1; t <= 3; t++)
            for (WORD v = 0; v <= 200; v += 25) {
                WORD a = 0xffff, b = 0xffff;
                int r1 = ConvertSpeechParam(scb, v, t, &a), r2 = ConvertToAttrib(scb, v, t, &b);
                printf("  conv t%u v%u -> %d %u / %d %u\n", t, v, r1, a, r2, b);
            }
    }
    CloseSpeech(scb);
}

/* sync events: open with mouth/word/user sync enabled and drain GetEvents
   after every chunk, alternating ms and byte positions */
static void sync_cases(const char *font, char *text)
{
    SCB scb = OpenSpeech(NULL, 0xf, W(font));
    printf("sync %s: open %s\n", font, scb ? "ok" : "NULL");
    if (!scb) return;
    LPSTR phon = text[0] == '=' ? text + 1 : TextToPhonetics(scb, W(text), 0);
    if (!phon) { CloseSpeech(scb); return; }
    LONG r = OpenBackend(scb, phon);
    DWORD total = 0;
    static BYTE ev[1200];
    for (int calls = 0; r == 0 && calls < 200000 && total + 4096 <= sizeof pcm; calls++) {
        LONG n = GetPCMdata(scb, pcm + total, 4096);
        int cnt = -1, ok = GetEvents(scb, ev, calls % 3 ? sizeof ev : 36, &cnt, calls & 1);
        if (cnt > 0 || !ok) {
            printf("  chunk %d: ok %d n %d:", calls, ok, cnt);
            for (int i = 0; i < cnt; i++) {
                DWORD *e = (DWORD *)(ev + 12 * i);
                printf(" [%lu %lu %08lx]", e[0], e[1], e[2]);
            }
            printf("\n");
        }
        if (n <= 0) break;
        total += n;
    }
    if (r == 0) CloseBackend(scb);
    printf("  backend %ld pcm %lu fnv %016llx\n", r, total, fnv(pcm, total, 0xcbf29ce484222325ULL));
    if (text[0] != '=') FreePhoneticsBuffer(phon);
    CloseSpeech(scb);
}

static int printable(const char *s);

/* dict_edit_cases inserts this word without phonetics: its phonetics
   pointer then runs past the dictionary's string pool (engine bug), into
   whatever the heap holds, which differs from run to run, even for the
   original.  Its phonetics are never printed or hashed. */
static const char *const UNDEFINED_WORD = "BANANA";

static const char *defined_phon(const char *word, const char *phon)
{
    return strcmp(word, UNDEFINED_WORD) ? phon : "(undefined)";
}

/* `canon`: the dictionary holds UNDEFINED_WORD, so DictSave writes heap
   bytes for it; hash each entry's type, word and printable phonetic prefix
   (none for UNDEFINED_WORD) instead of the raw file */
static void save_digest(SCB scb, const char *tag, int canon)
{
    char tmp[MAX_PATH];
    GetTempPathA(sizeof tmp, tmp);
    strcat(tmp, "fbvtest_");
    strcat(tmp, tag);
    strcat(tmp, ".dic");
    DeleteFileA(tmp);
    int r = DictSave(scb, W(tmp));
    HANDLE h = CreateFileA(tmp, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    DWORD got = 0;
    if (h != INVALID_HANDLE_VALUE) {
        ReadFile(h, pcm, sizeof pcm, &got, NULL);
        CloseHandle(h);
    }
    if (canon && got >= 4) {
        const BYTE *d = (const BYTE *)pcm;
        WORD n = *(const WORD *)d, i;
        DWORD pool = 4 + 10 * (DWORD)n;
        static char c[0x10000];
        int len = sprintf(c, "%u %04x", n, *(const WORD *)(d + 2));
        for (i = 0; i < n && pool + 10 <= got; i++) {
            const BYTE *e = d + 4 + 10 * i;
            DWORD w = pool + *(const DWORD *)(e + 2), p = pool + *(const DWORD *)(e + 6);
            if (w >= got || p >= got || len > (int)sizeof c - 600) break;
            const char *ph = defined_phon((const char *)d + w, (const char *)d + p);
            len += sprintf(c + len, "|%u %.200s=%.*s", *(const WORD *)e, (const char *)d + w,
                           printable(ph) > 200 ? 200 : printable(ph), ph);
        }
        printf("  save %s -> %d: %u entries fnv %016llx\n", tag, r, n, fnv(c, len, 0xcbf29ce484222325ULL));
        return;
    }
    printf("  save %s -> %d: %lu bytes fnv %016llx\n", tag, r, got, fnv(pcm, got, 0xcbf29ce484222325ULL));
}

static int printable(const char *s)
{
    int n = 0;
    while (s[n] >= 0x20 && s[n] < 0x7f) n++;
    return n;
}

static void list_dict(SCB scb, const char *tag)
{
    DWORD n = DictNumEntries(scb) & 0xffff;
    printf("  %s: %lu entries:", tag, n);
    for (DWORD i = 0; i <= n && i < 40; i++) {
        DICTREC *r = DictGetEntry(scb, (WORD)i);
        const char *ph = r ? defined_phon(r->word, r->phon) : NULL;
        if (r) printf(" %s=%.*s/%u", r->word, printable(ph), ph, r->type);
        else printf(" [%lu:null]", i);
    }
    printf("\n");
}

/* in-memory dictionaries, stacking, editing a mapped dictionary, saving */
static void dict_edit_cases(const char *dicdir, const char *voicedir)
{
    SCB scb = OpenSpeech(NULL, DISABLE_ERR_DISPLAY, W("ESNB1K8"));
    printf("dictedit: open %s\n", scb ? "ok" : "NULL");
    if (!scb) return;
    char path[MAX_PATH];
    printf("  new %d\n", DictNew(scb, NULL));
    static const char *ins[][2] = {
        {"zebra", "z\\'ibr%"}, {"apple", "\\'@p%l"}, {"Mango", "m\\'@Ngo"}, {"apple", "\\'ep%l"},
        {"kiwi", "k\\'iwi"}, {"banana", NULL}, {"ZEBRA", "z\\'Ebr%"}, {"yak", "y\\'@k"},
    };
    for (int i = 0; i < 8; i++)
        printf("  insert %s -> %d\n", ins[i][0], DictInsert(scb, W(ins[i][0]), ins[i][1] ? W(ins[i][1]) : NULL, i));
    list_dict(scb, "mem");
    render(scb, "memdict", "An apple, a mango and a zebra ate kiwi with a yak.");
    printf("  delete kiwi %d, nothing %d\n", DictDelete(scb, W("kiwi")), DictDelete(scb, W("nothing")));
    list_dict(scb, "mem2");
    save_digest(scb, "mem", 1);
    sprintf(path, "%s\\FBVW_EN.DIC", dicdir);
    printf("  add %d\n", DictAdd(scb, W(path)));
    list_dict(scb, "mapped");
    save_digest(scb, "mapped", 0);
    printf("  insert into mapped %d\n", DictInsert(scb, W("QUOKKA"), W("kw\\'ak%"), 3));
    printf("  delete from mapped %d\n", DictDelete(scb, W("ONE")));
    list_dict(scb, "mapped2");
    save_digest(scb, "mapped2", 0);
    render(scb, "stacked", "One quokka, two apples; you and me.");
    /* The engine refuses a kernel dictionary by file name alone (and only while
       the voice's kernel is loaded): if the voice failed to load, DictSave
       would overwrite the file.  So use a throwaway copy of the kernel. */
    char kernel[MAX_PATH];
    sprintf(kernel, "%s\\ENNBKERN.DIC", voicedir);
    GetTempPathA(sizeof path, path);
    strcat(path, "fbvtest_kernel");
    CreateDirectoryA(path, NULL);
    strcat(path, "\\ENNBKERN.DIC");
    CopyFileA(kernel, path, FALSE);
    printf("  add kernel %d, save kernel %d\n", DictAdd(scb, W(path)), DictSave(scb, W(path)));
    printf("  new over mapped %d\n", DictNew(scb, NULL));
    list_dict(scb, "new2");
    int a0 = DictActivate(scb, 0);
    printf("  activate0 %d find %s\n", a0, DictFind(scb, W("apple")) ? "found" : "(none)");
    printf("  activate1 %d find %s\n", DictActivate(scb, 1), DictFind(scb, W("QUOKKA")) ? "found" : "(none)");
    CloseSpeech(scb);
    /* a font without a kernel dictionary: DictNew with a file */
    scb = OpenSpeech(NULL, DISABLE_ERR_DISPLAY, W("XEN11K8"));
    sprintf(path, "%s\\FBV_EN.DIC", dicdir);
    printf("  xen new file %d\n", DictNew(scb, W(path)));
    list_dict(scb, "xenfile");
    printf("  xen new file again %d\n", DictNew(scb, W(path)));
    printf("  xen delete %d\n", DictDelete(scb, W("ACCURACY")));
    save_digest(scb, "xen", 0);
    CloseSpeech(scb);
}

static void dict_cases(const char *dicdir)
{
    SCB scb = OpenSpeech(NULL, DISABLE_ERR_DISPLAY, W("XEN11K8"));
    printf("dict: open %s\n", scb ? "ok" : "NULL");
    if (!scb) return;
    char path[MAX_PATH];
    sprintf(path, "%s\\FBV_EN.DIC", dicdir);
    printf("  add %d\n", DictAdd(scb, W(path)));
    DWORD n = DictNumEntries(scb) & 0xffff;     /* only ax is set; the high word is stale */
    printf("  entries %lu\n", n);
    for (DWORD i = 0; i < n && i < 600; i += 37) {
        DICTREC *r = DictGetEntry(scb, (WORD)i);
        printf("  entry %lu: %s\n", i, r ? r->word : "(null)");
    }
    static char *words[] = { "ACCURACY", "MR", "ZORBLAX", "HELLO", "LTD" };
    for (int i = 0; i < 5; i++) {
        DICTREC *r = DictFind(scb, W(words[i]));
        printf("  find %s: %s\n", words[i], r ? r->phon : "(none)");
    }
    printf("  insert %d\n", DictInsert(scb, W("ZORBLAX"), W("z\\'orbl@ks"), 1));
    DICTREC *r = DictFind(scb, W("ZORBLAX"));
    printf("  find ZORBLAX: %s\n", r ? r->phon : "(none)");
    render(scb, "zorblax", "Zorblax is accurate.");
    printf("  delete %d\n", DictDelete(scb, W("ACCURACY")));
    render(scb, "deleted", "Accuracy is accurate.");
    char tmp[MAX_PATH];
    GetTempPathA(sizeof tmp, tmp);
    strcat(tmp, "fbvtest_saved.dic");
    DeleteFileA(tmp);
    printf("  save %d\n", DictSave(scb, W(tmp)));
    HANDLE h = CreateFileA(tmp, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD got = 0;
        ReadFile(h, pcm, sizeof pcm, &got, NULL);
        CloseHandle(h);
        printf("  saved %lu bytes fnv %016llx\n", got, fnv(pcm, got, 0xcbf29ce484222325ULL));
    } else printf("  saved: no file\n");
    printf("  activate0 %d\n", DictActivate(scb, 0));
    render(scb, "inactive", "Accuracy is accurate.");
    printf("  activate1 %d\n", DictActivate(scb, 1));
    printf("  entries %lu\n", DictNumEntries(scb) & 0xffff);
    CloseSpeech(scb);
}

#define GETP(name) name = (name##_t)GetProcAddress(dll, #name); \
    if (!name) { fprintf(stderr, "missing " #name "\n"); return 2; }

int main(int argc, char **argv)
{
    int quick = 0, a = 1;
    for (; a < argc && argv[a][0] == '-'; a++) {
        if (!strcmp(argv[a], "--quick")) quick = 1;
    }
    if (a >= argc) { fprintf(stderr, "usage: fbvtest [--quick] ENGINE.DLL\n"); return 2; }
    setvbuf(stdout, NULL, getenv("FBVTEST_UNBUF") ? _IONBF : _IOFBF, 1 << 20);
    HMODULE dll = LoadLibraryA(argv[a]);
    if (!dll) { fprintf(stderr, "LoadLibrary %s failed %lu\n", argv[a], GetLastError()); return 2; }
    GETP(OpenSpeech) GETP(CloseSpeech) GETP(ChangeSpeech) GETP(TextToPhonetics) GETP(FreePhoneticsBuffer)
    GETP(SetSpeechParameter) GETP(GetSpeechParameter) GETP(DictAdd) GETP(DictFind) GETP(DictGetEntry)
    GETP(DictInsert) GETP(DictDelete) GETP(DictNumEntries) GETP(DictSave) GETP(DictActivate) GETP(SpeechVersion) GETP(DictNew) GETP(WritePhonetics) GETP(NextSentence)
    GETP(OpenBackend) GETP(CloseBackend) GETP(GetPCMdata) GETP(GetFontWaveFormat)
    GETP(ConvertSpeechParam) GETP(ConvertToAttrib) GETP(GetEvents)

    printf("version %u\n", SpeechVersion());
    HKEY k;
    char name[256];
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "Software\\FirstByte\\ProVoice\\SpeechFonts", 0,
                      KEY_READ | KEY_WOW64_32KEY, &k) == 0) {
        for (DWORD i = 0; RegEnumKeyA(k, i, name, sizeof name) == 0; i++)
            font_cases(name, quick);
        RegCloseKey(k);
    }
    font_cases("NOSUCHFONT", 1);
    SCB scb = OpenSpeech(NULL, DISABLE_ERR_DISPLAY, W("ESNB1K8"));
    if (scb) {
        printf("change %d\n", ChangeSpeech(scb, 0, W("XEN11K8")));
        render(scb, "changed", "Hello, this is a test of the speech engine.");
        render(scb, "phonetic", "=h\\-El\\'o \\^ w\\'Rld");
        CloseSpeech(scb);
    }
    /* the project root: the first folder above the exe that has dist\dictionary */
    char root[MAX_PATH], dicdir[MAX_PATH], voicedir[MAX_PATH], *slash;
    GetModuleFileNameA(NULL, root, sizeof root);
    while ((slash = strrchr(root, '\\'))) {
        *slash = 0;
        sprintf(dicdir, "%s\\dist\\dictionary", root);
        if (GetFileAttributesA(dicdir) != INVALID_FILE_ATTRIBUTES) break;
    }
    sprintf(voicedir, "%s\\test32\\Voice32", root);
    sync_cases("ESNB1K8", "Hello, this is a test of the speech engine. How are you today?");
    sync_cases("XEN11K8", LONG_TEXT);
    sync_cases("SBAITSO", "=h\\-El\\'o \\| w\\'Rld \\D200M \\^ \\| \\V4 b\\'ay \\|");
    dict_cases(dicdir);
    dict_edit_cases(dicdir, voicedir);
    return 0;
}
