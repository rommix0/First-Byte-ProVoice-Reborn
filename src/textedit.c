/* Text-editing scaffolding of the rule interpreter: node array, recorded
   insertions, rebuilt text, and the working copy with deletions
   (FBVTV32.DLL 0x10004910-0x100051b0, 0x1000b3f0, 0x1000c740-0x1000c8b1).
   Out of memory longjmps to g_fe_jmp. */
#include <string.h>
#include "../include/fbv.h"

// @10004910
void __stdcall nodes_init(DWORD arg)
{
    g_nodes_cap = 0x100;
    g_nodes_count = 0;
    g_nodes_arg = arg;
    g_nodes = mem_alloc(0xc00);
    if (!g_nodes)
        FBV_LONGJMP(g_fe_jmp, -1);
}

static void nodes_release_strings(void)
{
    WORD i;
    BYTE *p;
    for (i = 0; i < g_nodes_count; i++) {
        p = g_nodes[i].ptr;
        if (p && (*p == 0x1b || *p == 0x1c))
            mem_free(p);
    }
}

// @10004950
void __cdecl nodes_clear(void)
{
    if (g_nodes)
        nodes_release_strings();
    g_nodes_count = 0;
}

// @100049b0
void __cdecl nodes_free(void)
{
    if (g_nodes) {
        nodes_release_strings();
        mem_free(g_nodes);
    }
    g_nodes = NULL;
}

static TNODE *node_new(BYTE type)
{
    TNODE *n;
    if (g_nodes_count >= g_nodes_cap) {
        g_nodes_cap += 0x100;
        g_nodes = mem_realloc(g_nodes, (DWORD)g_nodes_cap * 12);
        if (!g_nodes)
            FBV_LONGJMP(g_fe_jmp, -1);
    }
    n = &g_nodes[g_nodes_count];
    n->type = type;
    return n;
}

// @10004a10
void __stdcall node_add14(WORD a, WORD b, WORD c)
{
    TNODE *n = node_new(0x14);
    n->a = a;
    n->b = b;
    n->c = c;
    g_nodes_count++;
}

// @10004aa0
void __stdcall node_add15(WORD a, WORD b, WORD c, void *ptr)
{
    TNODE *n = node_new(0x15);
    n->a = a;
    n->b = b;
    n->c = c;
    n->ptr = ptr;
    g_nodes_count++;
}

/* Latest node of `type` whose a == key. */
static TNODE *node_find(BYTE type, WORD key)
{
    WORD i;
    TNODE *n = g_nodes + g_nodes_count - 1;
    for (i = 0; i < g_nodes_count; i++, n--)
        if (n->type == type && n->a == key)
            return n;
    return NULL;
}

// @10004b30
void __stdcall node_find14(WORD key, WORD *b, WORD *c)
{
    TNODE *n = node_find(0x14, key);
    *b = n ? n->b : 0xffff;
    *c = n ? n->c : 0;
}

// @10004ba0
void __stdcall node_find15(WORD key, WORD *b, WORD *c)
{
    TNODE *n = node_find(0x15, key);
    *b = n ? n->b : 0xffff;
    *c = n ? n->c : 0;
}

// @10004c10
void __stdcall node_find15_ptr(WORD key, void **ptr)
{
    TNODE *n = node_find(0x15, key);
    *ptr = n ? n->ptr : NULL;
}

// @10004c70
void __cdecl ins_init(void)
{
    g_ins_count = 0;
    g_ins_cap = 0x200;
    g_ins = mem_alloc(0x1000);
    g_ins_sorted = NULL;
    g_tb = NULL;
    if (!g_ins)
        FBV_LONGJMP(g_fe_jmp, -1);
}

static void ins_release(void)
{
    WORD i;
    for (i = 0; i < g_ins_count; i++)
        mem_free(g_ins[i].s);
    mem_free(g_ins);
}

/* text == NULL: free everything.  Otherwise rebuild `text` with the recorded
   insertions (sorted by position) and without the deleted characters;
   returns the new text (g_tb). */
// @10004cc0
char *__stdcall ins_apply(const char *text)
{
    INSENT **p, **end;
    WORD len, i;

    if (!text) {
        if (g_ins)
            ins_release();
        g_ins = NULL;
        if (g_ins_sorted)
            mem_free(g_ins_sorted);
        g_ins_sorted = NULL;
        if (g_tb)
            mem_free(g_tb);
        g_tb = NULL;
        return NULL;
    }
    g_ins_sorted = mem_alloc(g_ins_count ? (DWORD)g_ins_count * 4 : 4);
    if (!g_ins_sorted)
        FBV_LONGJMP(g_fe_jmp, -1);
    for (i = 0; i < g_ins_count; i++)
        g_ins_sorted[i] = &g_ins[i];
    hpsort_ptrs((void **)g_ins_sorted, g_ins_count, (int (__cdecl *)(const void *, const void *))ins_cmp);
    g_tb_cap = 0x800;
    g_tb_len = 0;
    g_tb = mem_alloc(0x800);
    if (!g_tb)
        FBV_LONGJMP(g_fe_jmp, -1);
    len = (WORD)strlen(text);
    p = g_ins_sorted;
    end = g_ins_sorted + g_ins_count;
    for (i = 0; i != len;) {
        while (end > p && (*p)->pos == i)
            tb_append((*p++)->s);
        if (!view_has_deleted(i, 1))
            tb_putc(text[i]);
        i++;
        if (len <= i)
            break;
    }
    while (end > p)
        tb_append((*p++)->s);
    tb_putc(0);
    mem_free(g_ins_sorted);
    g_ins_sorted = NULL;
    ins_release();
    g_ins = NULL;
    return g_tb;
}

/* By position, then by address. */
// @10004f10
int __cdecl ins_cmp(const INSENT *a, const INSENT *b)
{
    if (b->pos > a->pos)
        return -1;
    if (b->pos < a->pos)
        return 1;
    if (b > a)
        return -1;
    return b < a ? 1 : 0;
}

// @10004f50
void __cdecl tb_append(const char *s)
{
    WORD n = (WORD)strlen(s);
    if ((int)n + g_tb_len + 1 >= (int)g_tb_cap) {
        g_tb_cap += 0x800;
        g_tb = mem_realloc(g_tb, g_tb_cap);
        if (!g_tb)
            FBV_LONGJMP(g_fe_jmp, -1);
    }
    memcpy(g_tb + g_tb_len, s, strlen(s) + 1);
    g_tb_len += n;
}

// @10005000
void __cdecl tb_putc(int c)
{
    if ((int)g_tb_len + 1 >= (int)g_tb_cap) {
        g_tb_cap += 0x800;
        g_tb = mem_realloc(g_tb, g_tb_cap);
        if (!g_tb)
            FBV_LONGJMP(g_fe_jmp, -1);
    }
    g_tb[g_tb_len++] = (char)c;
}

/* Record `len` characters of `s` to insert at `pos`; appended to the
   previous record if that one has the same (a, pos). */
// @10005070
void __stdcall ins_add(WORD a, WORD pos, const char *s, WORD len)
{
    INSENT *e;
    char *t;

    if (!len)
        return;
    if (g_ins_count >= g_ins_cap) {
        g_ins_cap += 0x200;
        g_ins = mem_realloc(g_ins, (DWORD)g_ins_cap * 8);
        if (!g_ins)
            FBV_LONGJMP(g_fe_jmp, -1);
    }
    if (g_ins_count) {
        e = &g_ins[g_ins_count - 1];
        if (e->a == a && e->pos == pos) {
            e->s = mem_realloc(e->s, strlen(e->s) + len + 2);
            if (!e->s)
                FBV_LONGJMP(g_fe_jmp, -1);
            strncat(e->s, s, len);
            return;
        }
    }
    e = &g_ins[g_ins_count];
    t = mem_alloc((DWORD)len + 1);
    if (!t)
        FBV_LONGJMP(g_fe_jmp, -1);
    e->s = t;
    e->a = a;
    e->pos = pos;
    memcpy(t, s, len);                            /* mem_alloc zero-fills: terminated */
    g_ins_count++;
}

/* Heapsort (Numerical Recipes hpsort, 1-based) of n pointers.  Not stable:
   equal elements come out in this exact algorithm's order. */
// @1000b3f0
void __cdecl hpsort_ptrs(void **arr, WORD n, int (__cdecl *cmp)(const void *, const void *))
{
    void **ra = arr - 1, *rra;
    int l, ir, i, j;

    if (n < 2)
        return;
    l = (n >> 1) + 1;
    ir = n;
    for (;;) {
        if (l > 1)
            rra = ra[--l];
        else {
            rra = ra[ir];
            ra[ir] = ra[1];
            if (--ir == 1) {
                ra[1] = rra;
                return;
            }
        }
        i = l;
        j = l + l;
        while (j <= ir) {
            if (j < ir && cmp(ra[j], ra[j + 1]) < 0)
                j++;
            if (cmp(rra, ra[j]) < 0) {
                ra[i] = ra[j];
                i = j;
                j += j;
            } else
                j = ir + 1;
        }
        ra[i] = rra;
    }
}

/* Working copy of the current view for deletions. */
// @1000c740
void __stdcall work_init(WORD len)
{
    char *orig = g_view;
    g_work_len = len;
    g_work = mem_alloc((DWORD)len + 1);
    if (!g_work)
        FBV_LONGJMP(g_fe_jmp, -1);
    strcpy(g_work, orig);
    g_orig_text = orig;
    g_view_locked = 0;
}

// @1000c7c0
void __cdecl work_free(void)
{
    if (g_work) {
        mem_free(g_work);
        g_work = NULL;
    }
}

// @1000c7e0
void __cdecl view_unlock(void)
{
    g_view_locked = 0;
}

// @1000c7f0
void __cdecl view_lock_orig(void)
{
    g_view_locked = 1;
    g_view = g_orig_text;
}

// @1000c810
void __cdecl view_work(void)
{
    if (!g_view_locked)
        g_view = g_work;
}

// @1000c830
void __cdecl view_orig(void)
{
    g_view = g_orig_text;
}

// @1000c840
void __stdcall work_delete(WORD unused, WORD start, WORD n)
{
    (void)unused;
    memset(g_work + start, 0, n);
}

/* 1 if any of the n characters at start is deleted in the current view. */
// @1000c880
int __stdcall view_has_deleted(WORD start, WORD n)
{
    const char *p = g_view + start;
    for (; n; n--, p++)
        if (!*p)
            return 1;
    return 0;
}
