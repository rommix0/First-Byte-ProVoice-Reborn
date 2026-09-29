/* The text rule interpreter (TMG_EXEC.C): executes the speech font's RULE
   programs, a backtracking pattern language, over the text at g_pos and
   records what matched as nodes (FBVTV32.DLL 0x10009700-0x10009801,
   0x10009f40-0x1000b0a7). */
#include <stdio.h>
#include <string.h>
#include "../include/fbv.h"

#define RW(p) ((WORD)((p)[0] | (p)[1] << 8))     /* little-endian WORD in a rule program */

/* Binary search of `n` packed dictionary entries for the `keylen` characters
   at key (an entry matches when its word is exactly those characters).
   Returns the index; if absent, -1 in mode 0, else the insertion point. */
// @10009700
int __stdcall dict_bsearch(const char *key, int mode, int keylen, BYTE *entries, int n, char *pool)
{
    int lo = 0, hi, mid, r;
    const char *w;

    if (!entries) {
        if (mode == 0)
            return -1;
        if (mode == 1)
            return 0;
    }
    hi = n - 1;
    do {
        mid = (hi + lo) / 2;
        w = pool + *(DWORD *)(entries + mid * 10 + 2);
        r = strncmp(w, key, keylen);
        if (r == 0) {
            if (w[keylen] == 0)
                return mid;
            r = 1;
        }
        if (r > 0)
            hi = mid - 1;
        if (r < 0)
            lo = mid + 1;
    } while (lo < hi);
    mid = (hi + lo) / 2;
    w = pool + *(DWORD *)(entries + mid * 10 + 2);
    r = strncmp(w, key, keylen);
    if (r == 0) {
        if (w[keylen] == 0)
            return mid;
        r = 1;
    }
    if (mode == 0)
        return -1;
    return r > 0 ? mid : mid + 1;
}

/* Hash bucket of a rule table for the character at g_pos. */
static const BYTE *rule_bucket(WORD tbl)
{
    signed char c = g_view[g_pos];
    int h = ((c >> 5) + c) & 0x1f;
    const BYTE *slot = g_rule_tab + tbl + h * 2;
    WORD off = RW(slot);
    return off == 0xffff ? NULL : g_rule_tab + off;
}

/* Sorted list of length-prefixed patterns: take the last (longest) one that
   matches at g_pos.  After its NUL, an optional ')' introduces the data
   returned in *out. */
// @1000ab20
int __cdecl rule_match_list(WORD tbl, void **out)
{
    const BYTE *cur = (const BYTE *)g_view + g_pos;
    const BYTE *e = rule_bucket(tbl), *next, *s, *t, *best_end = NULL;
    WORD rem, n, best = 0;
    int d;

    if (!e)
        return 0;
    rem = (WORD)(g_end - g_pos + 1);
    while (*e) {
        next = e + *e;
        s = e + 1;
        t = cur;
        n = 0;
        if (!*s) {
            best = n;
            best_end = s;
        } else
            for (;;) {
                d = (int)*t - (int)*s;
                if (d > 0)
                    break;                        /* try the next pattern */
                if (d < 0)
                    goto done;                    /* sorted: nothing further matches */
                if (rem <= n)
                    break;
                n++;
                s++;
                t++;
                if (!*s) {
                    best = n;
                    best_end = s;
                    break;
                }
            }
        e = next;
    }
done:
    if (!best)
        return 0;
    g_pos += best;
    best_end++;
    *out = NULL;
    if (*best_end++ == ')')
        *out = (void *)best_end;
    return 1;
}

/* Bucket of '(' pattern entries (others skipped): the first that matches at
   g_pos; optional ')' data after it goes to *out. */
// @1000ac40
int __cdecl rule_match_group(WORD tbl, void **out)
{
    const BYTE *e = rule_bucket(tbl), *s, *t;
    WORD rem, n;
    BYTE m;

    if (!e)
        return 0;
    for (;;) {
        m = *e++;
        if (!m)
            return 0;
        if (m == '(') {
            rem = (WORD)(g_end - g_pos + 1);
            t = (const BYTE *)g_view + g_pos;
            s = e;
            n = 0;
            if (*s)
                for (;;) {
                    if (rem <= n || *t != *s) {
                        n = 0;
                        goto skip;
                    }
                    n++;
                    s++;
                    t++;
                    if (!*s)
                        break;
                }
            g_pos += n;
            n++;
            if (n) {
                e += strlen((const char *)e) + 1;
                *out = NULL;
                if (*e == ')')
                    *out = (void *)(e + 1);
                return 1;
            }
        }
    skip:
        e += strlen((const char *)e) + 1;
    }
}

/* Run a zero-terminated element sequence starting at `pat` once; the view
   is restored afterwards.  0 on failure. */
static int run_seq(BYTE *pat, char *view)
{
    BYTE *q = pat;
    do
        if (!rule_exec(&q))
            return 0;
    while (q && *q);
    g_view = view;
    return 1;
}

/* Lazy repetition: `pat` at least min times, then more (up to max) only
   while the continuation `cont` does not yet match. */
// @1000ad40
int __cdecl rep_lazy(BYTE *pat, WORD cont, WORD min, WORD max)
{
    WORD saved = g_pos, i = 0, pos, mark;
    char *view;
    BYTE *c;
    int r;

    for (; i < min; i++) {
        view = g_view;
        if (!run_seq(pat, view)) {
            g_view = view;
            g_pos = saved;
            return 0;
        }
    }
    if (cont == 0xffff || min == max)
        return 1;
    c = g_rule_code + cont;
    for (; i < max; i++) {
        pos = g_pos;
        mark = g_mark30;
        view = g_view;
        r = run_seq(c, view);
        g_view = view;
        g_pos = pos;
        g_mark30 = mark;
        if (r == 1)
            return 1;
        if (!run_seq(pat, view)) {
            g_view = view;
            g_pos = saved;
            return 0;
        }
    }
    return 1;
}

/* Greedy repetition with backtracking: as many matches of `pat` as
   possible (max), then give back one at a time until the continuation
   matches (checked as a lookahead). */
// @1000aed0
int __cdecl rep_greedy(BYTE *pat, WORD cont, WORD min, WORD max)
{
    WORD saved_depth = g_bt_depth, saved_pos = g_pos, i = 0, pos, start;
    char *view;
    BYTE *c;

    if (max) {
        for (;;) {
            if (g_bt_depth < 2000)
                g_bt_stack[g_bt_depth++] = g_pos;
            start = g_pos;
            view = g_view;
            if (!run_seq(pat, view)) {
                g_pos = start;
                g_view = view;
                if (g_bt_depth)
                    g_bt_depth--;
                break;
            }
            i++;
            if (i >= max)
                break;
        }
    }
    if (i < min) {
        g_pos = saved_pos;
        g_bt_depth = saved_depth;
        return 0;
    }
    if (cont == 0xffff || i == min) {
        g_bt_depth = saved_depth;
        return 1;
    }
    c = g_rule_code + cont;
    for (;;) {
        pos = g_pos;
        view = g_view;
        if (run_seq(c, view)) {
            g_view = view;
            g_pos = pos;
            g_bt_depth = saved_depth;
            return 1;
        }
        g_view = view;
        if (i == min) {
            g_pos = saved_pos;
            g_bt_depth = saved_depth;
            return 0;
        }
        if (g_bt_depth)
            g_bt_depth--;
        i--;
        g_pos = g_bt_stack[g_bt_depth];
    }
}

/* Execute one element of a rule program at *pp and advance *pp (NULL when
   the element ends the sequence).  Returns 1 if it matched. */
// @10009f40
int __cdecl rule_exec(BYTE **pp)
{
    BYTE *p = *pp, *q, op, saved_ctx, lo, hi, c, op2;
    char *view, *s;
    WORD start, pos, len, mn, mx, rem, n, tbl, cont;
    void *data;
    int r = 0, dn, idx = 0, v, q8;
    BYTE *scb, *entry;
    char *phon = NULL;
    DICTSLOT *d;

    op = *p++;
    switch (op) {
    case 0x05:                                    /* group */
        cont = RW(p);
        p += 2;
        saved_ctx = g_rule_ctx;
        pos = g_pos;
        g_rule_ctx = op;
        view = g_view;
        q = p;
        for (;;) {
            if (!rule_exec(&q)) {
                g_pos = pos;
                g_view = view;
                r = 0;
                break;
            }
            if (!q || !*q) {
                r = 1;
                g_view = view;
                break;
            }
        }
        g_rule_ctx = saved_ctx;
        p = cont == 0xffff ? NULL : g_rule_code + cont;
        break;

    case 0x3a:                                    /* character class */
    case 0x3b:
        if (g_pos > g_end)
            goto eof;
        start = g_pos;
        tbl = RW(p);
        if (g_rule_tab[tbl + (BYTE)g_view[start]] == 0)
            r = 0;
        else {
            g_pos++;
            r = 1;
        }
        if (r == 1 && g_rep_depth == 0 && op == 0x3b)
            node_add15(tbl, start, 1, NULL);
        p += 2;
        break;

    case 0x3c:                                    /* alternatives */
        cont = RW(p);
        p += 2;
        g_alt_depth++;
        start = g_pos;
        saved_ctx = g_rule_ctx;
        g_rule_ctx = op;
        for (;;) {
            r = rule_exec(&p);
            if (r == 1)
                break;
            g_pos = start;
            if (!p || !*p)
                break;
        }
        g_rule_ctx = saved_ctx;
        g_alt_depth--;
        p = cont == 0xffff ? NULL : g_rule_code + cont;
        break;

    case 0x3d:                                    /* greedy repetition */
    case 0x4c:                                    /* lazy repetition */
        start = g_pos;
        cont = RW(p);
        p += 2;
        mn = RW(p);
        p += 2;
        mx = RW(p);
        g_rep_depth++;
        p += 2;
        saved_ctx = g_rule_ctx;
        g_rule_ctx = op;
        if (op == 0x3d)
            r = rep_greedy(p, saved_ctx == 0x3c ? 0xffff : cont, mn, mx);
        else
            r = rep_lazy(p, saved_ctx == 0x3c ? 0xffff : cont, mn, mx);
        g_rule_ctx = saved_ctx;
        if (r && g_rep_depth == 1) {
            op2 = *p++;
            if (op2 == 0x40)
                node_add14(RW(p), start, (WORD)(g_pos - start));
            if (op2 == 0x4e || op2 == 0x3b || op2 == 0x41)
                node_add15(RW(p), start, (WORD)(g_pos - start), NULL);
        }
        g_rep_depth--;
        p = cont == 0xffff ? NULL : g_rule_code + cont;
        break;

    case 0x3e:                                    /* sub-rule */
    case 0x40:
        tbl = RW(p);
        start = g_pos;
        saved_ctx = g_rule_ctx;
        view = g_view;
        g_rule_ctx = op;
        q = g_rule_code + tbl;
        for (;;) {
            if (!rule_exec(&q)) {
                g_pos = start;
                g_view = view;
                r = 0;
                break;
            }
            if (!q || !*q) {
                g_view = view;
                r = 1;
                break;
            }
        }
        if (r == 1 && g_rep_depth == 0 && op == 0x40)
            node_add14(tbl, start, (WORD)(g_pos - start));
        g_rule_ctx = saved_ctx;
        p += 2;
        break;

    case 0x3f:                                    /* bucketed group patterns */
    case 0x41:
        if (g_pos > g_end)
            goto eof;
        start = g_pos;
        tbl = RW(p);
        r = rule_match_group(tbl, &data);
        if (r == 1 && g_rep_depth == 0 && op == 0x41)
            node_add15(tbl, start, (WORD)(g_pos - start), data);
        p += 2;
        break;

    case 0x42:                                    /* literal string */
        if (g_pos > g_end)
            goto eof;
        rem = (WORD)(g_end - g_pos + 1);
        s = g_view + g_pos;
        q = p;
        n = 0;
        if (*q)
            for (;;) {
                if (rem <= n || (BYTE)*s != *q) {
                    n = 0;
                    goto lit_done;
                }
                n++;
                q++;
                s++;
                if (!*q)
                    break;
            }
        g_pos += n;
        n++;
    lit_done:
        if (n) {
            r = 1;
            p += n;
        } else {
            r = 0;
            p += strlen((const char *)p) + 1;
        }
        break;

    case 0x43:                                    /* character range */
        if (g_pos > g_end)
            goto eof;
        lo = p[0];
        hi = p[1];
        p += 2;
        c = (BYTE)g_view[g_pos];
        r = c >= lo && c <= hi;
        g_pos++;
        break;

    case 0x44:
        g_mark78 = g_pos;
        r = 1;
        break;
    case 0x45:
        g_mark60 = g_pos;
        r = 1;
        view_work();
        break;
    case 0x46:
        g_mark30 = g_pos;
        r = 1;
        view_orig();
        break;

    case 0x47:                                    /* rest of the text undeleted */
        r = 1;
        if (!(g_mark60 > g_pos) && g_mark30 > g_pos &&
            view_has_deleted(g_pos, (WORD)(g_end - g_pos + 1)))
            r = 0;
        g_pos = g_end + 1;
        break;

    case 0x48:                                    /* scan forward for a sequence */
        cont = RW(p);
        p += 2;
        r = 0;
        saved_ctx = g_rule_ctx;
        start = g_pos;
        g_rule_ctx = op;
        if (!view_has_deleted(start, 1))
            for (;;) {
                start = g_pos;
                pos = start;
                view = g_view;
                q = p;
                for (;;) {
                    if (!rule_exec(&q)) {
                        g_pos = pos;
                        g_view = view;
                        r = 0;
                        break;
                    }
                    if (!q || !*q) {
                        r = 1;
                        g_view = view;
                        break;
                    }
                }
                if (r == 1 || g_pos > g_end)
                    break;
                g_pos++;
                if (view_has_deleted(g_pos, 1))
                    break;
            }
        g_pos = start;
        g_rule_ctx = saved_ctx;
        p = cont == 0xffff ? NULL : g_rule_code + cont;
        break;

    case 0x49:
        if (g_pos == g_ae70)
            r = 1;
        else {
            r = 0;
            if (g_alt_depth == 0)
                g_ae68 = g_end + 1;
        }
        break;

    case 0x4a:                                    /* at the end */
        r = g_end < g_pos;
        break;

    case 0x4b:                                    /* dictionary lookup of the rest */
        scb = g_err_scb;
        p += 2;
        r = 0;
        if (!SCBF(scb, int, 0x270))
            break;
        start = g_pos;
        len = (WORD)(g_end - start + 1);
        g_pos++;
        if (SCBF(scb, int, 0x228)) {
            c = (BYTE)g_view[start];
            if (c == 0x1b || c == 0x1c) {         /* already a dictionary reference */
                if (view_has_deleted(start, len))
                    break;
                s = g_view + start + 1;
                v = 0;
                while (CRT_ISDIGIT(*s))
                    v = v * 10 + *s++ - '0';
                q8 = v / 256;
                v -= q8 << 8;
                if (v < 0 || SCBF(scb, int, 0x3a8) <= v)
                    break;
                g_pos += len - 1;
                d = &SCBF(scb, DICTSLOT *, 0x3a4)[v];
                entry = d->entries + q8 * 10;
                phon = d->pool + *(DWORD *)(entry + 6);
                if (!entry)
                    break;
                r = 1;
                node_add15(0xfffe, start, len, phon);
                break;
            }
        }
        entry = NULL;
        dn = SCBF(scb, int, 0x3a8) - 1;
        if (g_view[start] != 0) {
            if (!SCBF(scb, int, 0x274))
                idx = -1;
            else
                for (; dn >= 0; dn--) {
                    d = &SCBF(scb, DICTSLOT *, 0x3a4)[dn];
                    idx = dict_bsearch(g_view + start, 0, len, d->entries, (int)d->count, d->pool);
                    if (idx != -1) {
                        entry = d->entries + idx * 10;
                        phon = d->pool + *(DWORD *)(entry + 6);
                        break;
                    }
                }
        }
        if (entry) {
            r = 1;
            if (view_has_deleted(start, len))
                r = 0;
        }
        if (!r)
            break;
        if (!SCBF(scb, int, 0x228))
            node_add15(0xfffe, start, len, phon);
        else {                                    /* encoded reference: idx*256 + dictionary */
            s = mem_alloc(10);
            sprintf(s, " %li", (long)((idx << 8) + dn));
            s[0] = *(WORD *)entry ? 0x1b : 0x1c;
            node_add15(0xfffe, start, len, s);
        }
        g_pos = g_end + 1;
        break;

    case 0x4d:                                    /* sorted pattern list */
    case 0x4e:
        if (g_pos > g_end)
            goto eof;
        start = g_pos;
        tbl = RW(p);
        r = rule_match_list(tbl, &data);
        if (r == 1 && g_rep_depth == 0 && op == 0x4e)
            node_add15(tbl, start, (WORD)(g_pos - start), data);
        p += 2;
        break;

    default:
        if (op > 0x4e)
            assert_fail("FALSE", 0x9ce, "C:\\SPEECH\\NT\\CUSTOM\\SRC\\TMG_EXEC.C");
        r = 0;
        break;
    }
    *pp = p;
    return r;
eof:
    *pp = NULL;
    return 0;
}
