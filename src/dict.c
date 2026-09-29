/* User dictionaries: memory-mapped .DIC files and in-memory edits, kept as a
   stack of DICTSLOTs per SCB with the top one mirrored in the SCB
   (FBVTV32.DLL 0x10003710-0x10003a19, 0x10006160-0x10006ec1,
   0x10008e30-0x100096fb). */
#include <string.h>
#include "../include/fbv.h"

#define CUR(scb, type, off) SCBF((scb), type, off)

static DICTSLOT *slots(BYTE *scb)
{
    return SCBF(scb, DICTSLOT *, SCB_D_SLOTS);
}

/* the SCB's current-dictionary fields -> slot s */
static void slot_store(BYTE *scb, DICTSLOT *s)
{
    s->entries = CUR(scb, BYTE *, SCB_D_ENTRIES);
    s->pool = CUR(scb, char *, SCB_D_POOL);
    s->count = CUR(scb, DWORD, SCB_D_COUNT);
    s->poolsize = CUR(scb, DWORD, SCB_D_POOLSIZE);
    s->base = CUR(scb, BYTE *, SCB_D_BASE);
    s->mapname = CUR(scb, char *, SCB_D_MAPNAME);
    s->hfile = CUR(scb, DWORD, SCB_D_HFILE);
    s->hmap = CUR(scb, HANDLE, SCB_D_HMAP);
    s->heap = CUR(scb, DWORD, SCB_D_HEAP);
}

/* slot s -> the SCB's current-dictionary fields */
static void slot_load(BYTE *scb, const DICTSLOT *s)
{
    CUR(scb, BYTE *, SCB_D_ENTRIES) = s->entries;
    CUR(scb, char *, SCB_D_POOL) = s->pool;
    CUR(scb, DWORD, SCB_D_COUNT) = s->count;
    CUR(scb, DWORD, SCB_D_POOLSIZE) = s->poolsize;
    CUR(scb, BYTE *, SCB_D_BASE) = s->base;
    CUR(scb, HANDLE, SCB_D_HMAP) = s->hmap;
    CUR(scb, char *, SCB_D_MAPNAME) = s->mapname;
    CUR(scb, DWORD, SCB_D_HFILE) = s->hfile;
    CUR(scb, DWORD, SCB_D_HEAP) = s->heap;
}

static void cur_clear(BYTE *scb)
{
    CUR(scb, BYTE *, SCB_D_ENTRIES) = NULL;
    CUR(scb, char *, SCB_D_POOL) = NULL;
    CUR(scb, DWORD, SCB_D_COUNT) = 0;
    CUR(scb, DWORD, SCB_D_POOLSIZE) = 0;
    CUR(scb, BYTE *, SCB_D_BASE) = NULL;
    CUR(scb, char *, SCB_D_MAPNAME) = NULL;
    CUR(scb, DWORD, SCB_D_HFILE) = 0;
    CUR(scb, HANDLE, SCB_D_HMAP) = NULL;
    CUR(scb, DWORD, SCB_D_HEAP) = 0;
}

static void case_convert(BYTE *scb, char *s, int upper_first)
{
    if (upper_first) {
        if (CUR(scb, int, 0x278) == 1)
            CharUpperA(s);
        if (CUR(scb, int, 0x278) == 2)
            CharLowerA(s);
    } else {
        if (CUR(scb, int, 0x278) == 2)
            CharLowerA(s);
        if (CUR(scb, int, 0x278) == 1)
            CharUpperA(s);
    }
}

// @10003710
void __cdecl dict_unmap(BYTE *scb)
{
    if (!UnmapViewOfFile(CUR(scb, void *, SCB_D_BASE)))
        report_error(scb, -108);
    CloseHandle(CUR(scb, HANDLE, SCB_D_HMAP));
    _lclose(CUR(scb, HFILE, SCB_D_HFILE));
}

/* 1 if `path` names the font's kernel dictionary (compared upper-case,
   file name only).  (The copy leaks when there is no kernel.) */
// @10003750
int __cdecl dict_is_kernel(BYTE *scb, const char *path)
{
    const char *base;
    char *s;
    size_t n, size;

    if (!CUR(scb, int, SCB_D_INAPI) || !path || !*path)
        return 0;
    n = strlen(path);
    while (n && path[n - 1] != '\\')
        n--;
    base = path + n;
    size = strlen(base) + 1;
    s = mem_alloc(size);
    strcpy(s, base);
    s[size - 1] = 0;
    CharUpperA(s);
    if (!CUR(scb, int, SCB_D_KERNEL))
        return 0;
    if (strcmp((char *)scb + SCB_KERNEL_NAME, s) == 0) {
        mem_free(s);
        return 1;
    }
    mem_free(s);
    return 0;
}

/* 1 if the file is a 32-bit dictionary (format word bit 0x8000). */
// @10003850
int __cdecl dict_check_format(BYTE *scb, const char *path)
{
    WORD w;
    HFILE h = OpenFile(path, &g_ofs, 0);
    (void)scb;
    if (h == HFILE_ERROR) {
        _lclose(h);
        return 0;
    }
    _lread(h, &w, 2);
    _lread(h, &w, 2);
    _llseek(h, 0, 0);
    _lclose(h);
    return (w & 0x8000) != 0;
}

/* Map a dictionary file read-only under the shared name "FB_<path>". */
// @100038c0
int __cdecl dict_map(BYTE *scb, const char *path, DWORD *size)
{
    char name[128];
    int i = 0, r = 0;
    HFILE h;
    HANDLE m;

    for (; path[i]; i++)
        name[i] = path[i] == '\\' ? '/' : path[i];
    name[i] = 0;
    strcpy(CUR(scb, char *, SCB_D_MAPNAME), "FB_");
    strcat(CUR(scb, char *, SCB_D_MAPNAME), name);
    h = OpenFile(path, &g_ofs, 0);
    if (h == HFILE_ERROR)
        return -109;
    CUR(scb, HFILE, SCB_D_HFILE) = h;
    *size = GetFileSize((HANDLE)SCBF(g_err_scb, HFILE, SCB_D_HFILE), NULL);   /* (the global SCB) */
    m = OpenFileMappingA(FILE_MAP_READ, FALSE, CUR(scb, char *, SCB_D_MAPNAME));
    CUR(scb, HANDLE, SCB_D_HMAP) = m;
    if (!m) {
        m = CreateFileMappingA((HANDLE)h, NULL, PAGE_READONLY, 0, 0, CUR(scb, char *, SCB_D_MAPNAME));
        CUR(scb, HANDLE, SCB_D_HMAP) = m;
        if (!m)
            return -106;
    }
    CUR(scb, BYTE *, SCB_D_BASE) = MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0);
    if (!CUR(scb, BYTE *, SCB_D_BASE)) {
        _lclose(CUR(scb, HFILE, SCB_D_HFILE));
        r = -106;
    }
    return r;
}

// @10008e30
void __cdecl dict_close_current(void)
{
    BYTE *scb = g_err_scb;
    if (!CUR(scb, int, SCB_D_HEAP)) {
        if (!CUR(scb, BYTE *, SCB_D_BASE))
            goto clear;
        dict_unmap(scb);
        CUR(scb, DWORD, SCB_D_HFILE) = 0;
    } else {
        if (CUR(scb, void *, SCB_D_ENTRIES))
            mem_free(CUR(scb, void *, SCB_D_ENTRIES));
        if (CUR(scb, void *, SCB_D_POOL))
            mem_free(CUR(scb, void *, SCB_D_POOL));
        CUR(scb, int, SCB_D_HEAP) = 0;
    }
    CUR(scb, int, SCB_D_NSLOTS)--;
clear:
    CUR(scb, char *, SCB_D_POOL) = NULL;
    CUR(scb, BYTE *, SCB_D_ENTRIES) = NULL;
    CUR(scb, DWORD, SCB_D_COUNT) = 0;
    CUR(scb, DWORD, SCB_D_POOLSIZE) = 0;
    CUR(scb, BYTE *, SCB_D_BASE) = NULL;
    CUR(scb, HANDLE, SCB_D_HMAP) = NULL;
    if (CUR(scb, void *, SCB_D_MAPNAME))
        mem_free(CUR(scb, void *, SCB_D_MAPNAME));
    CUR(scb, char *, SCB_D_MAPNAME) = NULL;
}

/* Replace the current dictionary: map `path`, or (NULL) go back to the one
   on top of the slot stack. */
// @10008f20
int __stdcall dict_open_current(const char *path)
{
    BYTE *scb, *base;
    DWORD size, n;

    dict_close_current();
    scb = g_err_scb;
    if (!path) {
        n = CUR(scb, DWORD, SCB_D_NSLOTS);
        if (n) {
            SCBF(scb, DICTSLOT *, SCB_D_SLOTS) = mem_realloc(slots(scb), n * sizeof(DICTSLOT));
            slot_load(scb, &slots(scb)[n - 1]);
            return 0;
        }
        mem_free(slots(scb));
        SCBF(scb, DICTSLOT *, SCB_D_SLOTS) = NULL;
        cur_clear(scb);
        return 0;
    }
    CUR(scb, char *, SCB_D_MAPNAME) = mem_alloc(0x80);
    n = dict_map(g_err_scb, path, &size);
    if (n)
        return (int)n;
    base = CUR(scb, BYTE *, SCB_D_BASE);
    CUR(scb, DWORD, SCB_D_COUNT) = (WORD)(base[0] | base[1] << 8);
    n = CUR(scb, DWORD, SCB_D_COUNT) * 10;
    CUR(scb, DWORD, SCB_D_POOLSIZE) = size - n - 4;
    if (n && CUR(scb, DWORD, SCB_D_POOLSIZE)) {
        CUR(scb, BYTE *, SCB_D_ENTRIES) = CUR(scb, BYTE *, SCB_D_BASE) + 4;
        CUR(scb, char *, SCB_D_POOL) = (char *)CUR(scb, BYTE *, SCB_D_BASE) + n + 4;
    } else {
        CUR(scb, BYTE *, SCB_D_ENTRIES) = NULL;
        CUR(scb, char *, SCB_D_POOL) = NULL;
    }
    strcpy((char *)scb + SCB_D_PATH, path);
    return 0;
}

/* Push a dictionary: map `path` into a new slot (create) or into the current
   one; with create and no path, a new empty in-memory dictionary. */
// @10009250
int __stdcall dict_push(const char *path, int create)
{
    BYTE *scb = g_err_scb;
    DICTSLOT *s;
    DWORD n;
    int r, heap;

    if (path && !dict_check_format(g_err_scb, path))
        return -109;
    if (create) {
        s = mem_realloc(slots(scb), (CUR(scb, DWORD, SCB_D_NSLOTS) + 1) * sizeof(DICTSLOT));
        SCBF(scb, DICTSLOT *, SCB_D_SLOTS) = s;
        if (!s)
            return -101;
        CUR(scb, BYTE *, SCB_D_ENTRIES) = NULL;
        CUR(scb, char *, SCB_D_POOL) = NULL;
        CUR(scb, DWORD, SCB_D_COUNT) = 0;
        CUR(scb, DWORD, SCB_D_POOLSIZE) = 0;
        CUR(scb, BYTE *, SCB_D_BASE) = NULL;
        CUR(scb, char *, SCB_D_MAPNAME) = NULL;
        CUR(scb, DWORD, SCB_D_HFILE) = 0;
        CUR(scb, HANDLE, SCB_D_HMAP) = NULL;
        CUR(scb, DWORD, SCB_D_HEAP) = path ? 0 : 1;
        if (!path) {
            r = 0;
            goto store;
        }
    }
    r = dict_open_current(path);
    if (!path)
        return r;
    if (r) {                                      /* failed: back to the top slot */
        n = CUR(scb, DWORD, SCB_D_NSLOTS);
        if ((int)n > 0)
            slot_load(scb, &slots(scb)[n - 1]);
        else
            cur_clear(scb);
        return r;
    }
store:
    s = &slots(scb)[CUR(scb, DWORD, SCB_D_NSLOTS)];
    s->entries = CUR(scb, BYTE *, SCB_D_ENTRIES);
    s->pool = CUR(scb, char *, SCB_D_POOL);
    s->count = CUR(scb, DWORD, SCB_D_COUNT);
    s->poolsize = CUR(scb, DWORD, SCB_D_POOLSIZE);
    s->base = CUR(scb, BYTE *, SCB_D_BASE);
    s->mapname = CUR(scb, char *, SCB_D_MAPNAME);
    s->hfile = CUR(scb, DWORD, SCB_D_HFILE);
    s->hmap = CUR(scb, HANDLE, SCB_D_HMAP);
    heap = create && !path;
    s->heap = (DWORD)heap;
    CUR(scb, DWORD, SCB_D_HEAP) = (DWORD)heap;
    CUR(scb, DWORD, SCB_D_NSLOTS)++;
    return r;
}

/* Entry of `word` (first len chars) in the current dictionary, or NULL. */
// @100096a0
BYTE *__stdcall dict_find_user(const char *word, int len)
{
    BYTE *scb = g_err_scb;
    int i;
    if (!CUR(scb, int, 0x274))
        return NULL;
    i = dict_bsearch(word, 0, len, CUR(scb, BYTE *, SCB_D_ENTRIES), (int)CUR(scb, DWORD, SCB_D_COUNT),
                     CUR(scb, char *, SCB_D_POOL));
    if (i == -1)
        return NULL;
    return CUR(g_err_scb, BYTE *, SCB_D_ENTRIES) + i * 10;
}

// @10006160
int __stdcall DictNew(BYTE *scb, char *path)
{
    int r = 0;
    DWORD n;

    g_err_scb = scb;
    CUR(scb, int, SCB_D_INAPI) = 1;
    if (dict_is_kernel(scb, path))
        r = -134;
    else {
        n = CUR(scb, DWORD, SCB_D_NSLOTS);
        if (n == 0 || (n == 1 && CUR(scb, int, SCB_D_KERNEL))) {
            if (path)
                r = dict_push(path, 1);
        } else
            r = dict_push(path, 0);
    }
    CUR(scb, int, SCB_D_INAPI) = 0;
    return r;
}

// @100061d0
DICTREC *__stdcall DictFind(BYTE *scb, char *word)
{
    char *s;
    BYTE *e;

    g_err_scb = scb;
    s = mem_alloc(strlen(word) + 1);
    if (!s)
        return NULL;
    strcpy(s, word);
    case_convert(scb, s, 0);
    e = dict_find_user(s, (int)strlen(s));
    mem_free(s);
    if (!e)
        return NULL;
    g_dict_found.type = *(WORD *)e;
    g_dict_found.word = CUR(scb, char *, SCB_D_POOL) + *(DWORD *)(e + 2);
    g_dict_found.phon = CUR(scb, char *, SCB_D_POOL) + *(DWORD *)(e + 6);
    return &g_dict_found;
}

// @100062a0
int __stdcall DictActivate(BYTE *scb, BOOL on)
{
    CUR(scb, BOOL, 0x274) = on;
    return 0;
}

/* Remove `word`; a mapped dictionary first becomes an in-memory copy.
   (The entry shift moves one entry too many, as in the original.) */
// @100062c0
int __stdcall DictDelete(BYTE *scb, char *word)
{
    DWORD n = CUR(scb, DWORD, SCB_D_NSLOTS), count, ps;
    BYTE *e;
    char *s, *p;
    int i;

    if (n == 0 || (n == 1 && CUR(scb, int, SCB_D_KERNEL)))
        return -200;                              /* W_NO_DICTIONARY */
    if (!CUR(scb, BYTE *, SCB_D_ENTRIES) || !CUR(scb, char *, SCB_D_POOL) || !word)
        return -103;
    s = mem_alloc(strlen(word) + 1);
    if (!s)
        return -101;
    g_err_scb = scb;
    strcpy(s, word);
    case_convert(scb, s, 1);
    i = dict_bsearch(s, 0, (int)strlen(s), CUR(scb, BYTE *, SCB_D_ENTRIES), (int)CUR(scb, DWORD, SCB_D_COUNT),
                     CUR(scb, char *, SCB_D_POOL));
    mem_free(s);
    if (i == -1)
        return -103;
    if (!CUR(scb, int, SCB_D_HEAP)) {
        e = mem_alloc(CUR(scb, DWORD, SCB_D_COUNT) * 10);
        if (!e)
            return -101;
        memcpy(e, CUR(scb, BYTE *, SCB_D_ENTRIES), CUR(scb, DWORD, SCB_D_COUNT) * 10);
        p = mem_alloc(CUR(scb, DWORD, SCB_D_POOLSIZE));
        if (!p) {
            mem_free(e);
            return -101;
        }
        memcpy(p, CUR(scb, char *, SCB_D_POOL), CUR(scb, DWORD, SCB_D_POOLSIZE));
        ps = CUR(scb, DWORD, SCB_D_POOLSIZE);
        count = CUR(scb, DWORD, SCB_D_COUNT);
        dict_close_current();
        CUR(scb, DWORD, SCB_D_NSLOTS)++;
        CUR(scb, BYTE *, SCB_D_ENTRIES) = e;
        CUR(scb, char *, SCB_D_POOL) = p;
        CUR(scb, DWORD, SCB_D_POOLSIZE) = ps;
        CUR(scb, DWORD, SCB_D_COUNT) = count;
        CUR(scb, DWORD, SCB_D_HEAP) = 1;
    }
    e = CUR(scb, BYTE *, SCB_D_ENTRIES) + i * 10;
    memmove(e, e + 10, (CUR(scb, DWORD, SCB_D_COUNT) - i) * 10);
    if (--CUR(scb, DWORD, SCB_D_COUNT) == 0)
        CUR(scb, DWORD, SCB_D_POOLSIZE) = 0;
    CUR(scb, BYTE *, SCB_D_ENTRIES) = mem_realloc(CUR(scb, BYTE *, SCB_D_ENTRIES), CUR(scb, DWORD, SCB_D_COUNT) * 10);
    slot_store(scb, &slots(scb)[CUR(scb, DWORD, SCB_D_NSLOTS) - 1]);
    return 0;
}

// @10006630
DICTREC *__stdcall DictGetEntry(BYTE *scb, WORD n)
{
    BYTE *e;
    if ((WORD)CUR(scb, DWORD, SCB_D_COUNT) <= n)
        return NULL;
    e = CUR(scb, BYTE *, SCB_D_ENTRIES) + n * 10;
    if (!e)
        return NULL;
    g_dict_entry.type = *(WORD *)e;
    g_dict_entry.word = *(DWORD *)(e + 2) + CUR(scb, char *, SCB_D_POOL);
    g_dict_entry.phon = *(DWORD *)(e + 6) + CUR(scb, char *, SCB_D_POOL);
    return &g_dict_entry;
}

/* Only the low word is the count: the original returns the SCB pointer's
   high word above it. */
// @10006690
DWORD __stdcall DictNumEntries(BYTE *scb)
{
    return ((DWORD)scb & 0xffff0000u) | (WORD)CUR(scb, DWORD, SCB_D_COUNT);
}

/* Add or replace `word` (case-converted per the SCB) with `phon`.  (The
   original leaks its copy of the word on success.) */
// @100066a0
int __stdcall DictInsert(BYTE *scb, char *word, char *phon, DWORD type)
{
    DWORD n, size, ps, count;
    char *s, *w = NULL, *p;
    BYTE *e, *slot;
    int i, found;

    g_err_scb = scb;
    n = CUR(scb, DWORD, SCB_D_NSLOTS);
    if (n == 0 || (n == 1 && CUR(scb, int, SCB_D_KERNEL)))
        dict_push(NULL, 1);
    if (!word)
        return 0;
    size = strlen(word) + 1;
    if (phon)
        size = strlen(phon) + 1 + size - 1;
    size++;
    s = mem_alloc(size);
    if (!s)
        return -101;
    memset(s, 0, size);
    strcpy(s, word);
    case_convert(scb, s, 1);
    i = dict_bsearch(s, 1, (int)strlen(s), CUR(scb, BYTE *, SCB_D_ENTRIES), (int)CUR(scb, DWORD, SCB_D_COUNT),
                     CUR(scb, char *, SCB_D_POOL));
    if (CUR(scb, BYTE *, SCB_D_ENTRIES) && (int)CUR(scb, DWORD, SCB_D_COUNT) > i) {
        w = CUR(scb, char *, SCB_D_POOL) + *(DWORD *)(CUR(scb, BYTE *, SCB_D_ENTRIES) + i * 10 + 2);
        if (strcmp(s, w) == 0) {                  /* already there: replace */
            DictDelete(scb, s);
            w = NULL;
            i = dict_bsearch(s, 1, (int)strlen(s), CUR(scb, BYTE *, SCB_D_ENTRIES),
                             (int)CUR(scb, DWORD, SCB_D_COUNT), CUR(scb, char *, SCB_D_POOL));
            if (CUR(scb, BYTE *, SCB_D_ENTRIES) && (int)CUR(scb, DWORD, SCB_D_COUNT) > i)
                w = CUR(scb, char *, SCB_D_POOL) + *(DWORD *)(CUR(scb, BYTE *, SCB_D_ENTRIES) + i * 10 + 2);
        }
    }
    found = w ? strcmp(s, w) == 0 : 0;
    if (i != (int)CUR(scb, DWORD, SCB_D_COUNT) && found)
        return 0;
    count = CUR(scb, DWORD, SCB_D_COUNT);
    if (!CUR(scb, int, SCB_D_HEAP)) {
        e = mem_alloc((count + 1) * 10);
        if (!e) {
            mem_free(s);
            return -101;
        }
        if (count)
            memcpy(e, CUR(scb, BYTE *, SCB_D_ENTRIES), count * 10);
        p = mem_alloc(CUR(scb, DWORD, SCB_D_POOLSIZE) + size);
        if (!p) {
            mem_free(s);
            mem_free(e);
            return -101;
        }
        if (CUR(scb, DWORD, SCB_D_POOLSIZE))
            memcpy(p, CUR(scb, char *, SCB_D_POOL), CUR(scb, DWORD, SCB_D_POOLSIZE));
        ps = CUR(scb, DWORD, SCB_D_POOLSIZE);
        count = CUR(scb, DWORD, SCB_D_COUNT);
        dict_close_current();
        CUR(scb, DWORD, SCB_D_NSLOTS)++;
        CUR(scb, BYTE *, SCB_D_ENTRIES) = e;
        CUR(scb, char *, SCB_D_POOL) = p;
        CUR(scb, DWORD, SCB_D_POOLSIZE) = ps;
        CUR(scb, DWORD, SCB_D_COUNT) = count;
        CUR(scb, DWORD, SCB_D_HEAP) = 1;
    } else {
        e = mem_realloc(CUR(scb, BYTE *, SCB_D_ENTRIES), (count + 1) * 10);
        if (!e) {
            mem_free(s);
            return -101;
        }
        p = mem_realloc(CUR(scb, char *, SCB_D_POOL), CUR(scb, DWORD, SCB_D_POOLSIZE) + size);
        if (!p) {
            mem_free(s);
            return -101;
        }
    }
    CUR(scb, BYTE *, SCB_D_ENTRIES) = e;
    CUR(scb, char *, SCB_D_POOL) = p;
    slot = e + i * 10;
    memmove(slot + 10, slot, (CUR(scb, DWORD, SCB_D_COUNT) - i) * 10);
    CUR(scb, DWORD, SCB_D_COUNT)++;
    *(WORD *)slot = (WORD)type;
    *(DWORD *)(slot + 2) = CUR(scb, DWORD, SCB_D_POOLSIZE);
    *(DWORD *)(slot + 6) = CUR(scb, DWORD, SCB_D_POOLSIZE) + strlen(word) + 1;
    p += CUR(scb, DWORD, SCB_D_POOLSIZE);
    memcpy(p, s, strlen(s) + 1);
    if (phon)
        memcpy(p + strlen(s) + 1, phon, strlen(phon) + 1);
    CUR(scb, DWORD, SCB_D_POOLSIZE) += size;
    slot_store(scb, &slots(scb)[CUR(scb, DWORD, SCB_D_NSLOTS) - 1]);
    return 0;
}

/* Write the current dictionary in the 32-bit format: count, 0x8000, entries,
   string pool (in-memory dictionaries get sequential offsets). */
// @10006c30
int __stdcall DictSave(BYTE *scb, char *path)
{
    OFSTRUCT ofs;
    HFILE h;
    WORD flag;
    BYTE rec[10];
    DWORD off = 0, i, n;
    const char *str;
    int r = 0;

    CUR(scb, int, SCB_D_INAPI) = 1;
    if (dict_is_kernel(scb, path)) {
        r = -134;
        goto out;
    }
    h = OpenFile(path, &ofs, OF_CREATE | OF_SHARE_EXCLUSIVE | OF_READWRITE);   /* 0x1012 */
    CUR(scb, int, SCB_D_INAPI) = 0;
    if (h == HFILE_ERROR)
        return -107;
    _lwrite(h, (char *)scb + SCB_D_COUNT, 2);
    flag = 0x8000;
    _lwrite(h, (char *)&flag, 2);
    if (!CUR(scb, int, SCB_D_HEAP)) {
        n = CUR(scb, DWORD, SCB_D_COUNT) * 10;
        if (n) {
            if (_lwrite(h, (char *)CUR(scb, BYTE *, SCB_D_ENTRIES), n) != n)
                return -104;
            n = CUR(scb, DWORD, SCB_D_POOLSIZE);
            if (_lwrite(h, CUR(scb, char *, SCB_D_POOL), n) != n)
                return -104;
        }
    } else {
        for (i = 0; (int)i < (int)CUR(scb, DWORD, SCB_D_COUNT); i++) {
            BYTE *e = CUR(scb, BYTE *, SCB_D_ENTRIES) + i * 10;
            *(WORD *)rec = *(WORD *)e;
            *(DWORD *)(rec + 2) = off;
            off += strlen(CUR(scb, char *, SCB_D_POOL) + *(DWORD *)(e + 2)) + 1;
            *(DWORD *)(rec + 6) = off;
            off += strlen(CUR(scb, char *, SCB_D_POOL) + *(DWORD *)(e + 6)) + 1;
            if (_lwrite(h, (char *)rec, 10) != 10)
                return -104;
        }
        for (i = 0; (int)i < (int)CUR(scb, DWORD, SCB_D_COUNT); i++) {
            BYTE *e = CUR(scb, BYTE *, SCB_D_ENTRIES) + i * 10;
            str = CUR(scb, char *, SCB_D_POOL) + *(DWORD *)(e + 2);
            n = strlen(str) + 1;
            if (_lwrite(h, str, n) != n)
                return -104;
            str = CUR(scb, char *, SCB_D_POOL) + *(DWORD *)(e + 6);
            n = strlen(str) + 1;
            if (_lwrite(h, str, n) != n)
                return -104;
        }
    }
    _lclose(h);
out:
    CUR(scb, int, SCB_D_INAPI) = 0;
    return r;
}

// @10006e80
int __stdcall DictAdd(BYTE *scb, char *path)
{
    int r;
    g_err_scb = scb;
    CUR(scb, int, SCB_D_INAPI) = 1;
    r = dict_is_kernel(scb, path) ? -134 : dict_push(path, 1);
    CUR(scb, int, SCB_D_INAPI) = 0;
    return r;
}
