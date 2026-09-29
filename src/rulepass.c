/* Rule passes over the text and TextToPhonetics (TMG_EXEC.C and SPEECH.C;
   FBVTV32.DLL 0x10007cd0-0x10008085, 0x10009810-0x10009f3a, 0x1000b0b0). */
#include <string.h>
#include "../include/fbv.h"

#define RW(p) ((WORD)((p)[0] | (p)[1] << 8))

/* Start a pass of the rule program `rules` (a RULE resource, version 2)
   over `text`.  The out-of-memory target is armed here (the original also
   arms it in a frame that has returned by the time it could fire). */
// @10009c30
int __stdcall rules_begin(char *text, BYTE *rules)
{
    WORD first;

    if (g_rules_busy)
        return -100;
    if (!rules)
        return -103;
    if (FBV_SETJMP(g_fe_jmp)) {
        ins_apply(NULL);
        nodes_free();
        work_free();
        g_rules_busy = 0;
        return -104;
    }
    if (rules[0] != 2 || rules[1] != 0)
        return -102;
    g_rule_hdr = rules + 10;
    g_rule_tab = g_rule_hdr + RW(rules + 2);
    g_rule_code = g_rule_tab + RW(rules + 4);
    first = RW(rules + 8);
    if (first == 0xffff)
        return -103;
    g_stmt = first;
    g_rules_busy = 1;
    g_view = text;
    g_text_len = (WORD)strlen(text);
    g_stmt_depth = 0;
    g_rep_depth = 0;
    g_pos = 0;
    g_alt_depth = 0;
    g_scope_start = 0;
    g_rule_ctx = 0;
    g_rule_result = 0x56;
    g_ae74 = 0xffff;
    g_end = g_text_len - 1;
    g_bt_depth = 0;
    g_be34 = 0;
    ins_init();
    nodes_init((DWORD)g_rule_hdr);
    work_init(g_text_len);
    return 0;
}

/* Finish the pass: the rebuilt text goes to *out (or is freed). */
// @10009de0
int __stdcall rules_end(char **out)
{
    char *text, *r;
    if (!g_rules_busy)
        return -101;
    g_rules_busy = 0;
    view_orig();
    text = g_view;
    view_unlock();
    view_work();
    r = ins_apply(text);
    nodes_free();
    work_free();
    if (out)
        *out = r;
    else if (r)
        mem_free(r);
    return 0;
}

// @10009e50
void __cdecl stmt_push(WORD ae70, WORD scope_start, WORD end, WORD stmt, DWORD scope_flag)
{
    STMTREC *s = &g_stmt_stack[g_stmt_depth++];
    s->ae70 = ae70;
    s->scope_start = scope_start;
    s->end = end;
    s->stmt = stmt;
    s->scope_flag = scope_flag;
    if (g_stmt_depth >= 30)
        assert_fail("StmtStackIndex < MAX_STATEMENT_NESTING", 0x4e0, "C:\\SPEECH\\NT\\CUSTOM\\SRC\\TMG_EXEC.C");
}

/* 1 (and no statement) when the stack is empty. */
// @10009ed0
int __cdecl stmt_pop(void)
{
    STMTREC *s;
    if (g_stmt_depth <= 0) {
        g_stmt = 0xffff;
        return 1;
    }
    s = &g_stmt_stack[--g_stmt_depth];
    g_ae70 = s->ae70;
    g_scope_start = s->scope_start;
    g_end = s->end;
    g_stmt = s->stmt;
    g_scope_flag = (int)s->scope_flag;
    return 0;
}

static void emit_span(WORD start, WORD len)
{
    ins_add(g_stmt, g_mark60, g_view + start, len);
}

/* A rule's output program: insert literals or matched text (by node) at
   g_mark60.  Returns the exit code (0x56 = continue with the next rule). */
// @1000b0b0
int __cdecl rule_emit(BYTE *p)
{
    BYTE op;
    WORD key, b, c;
    void *ptr = NULL;

    if (!p)
        return 0x56;
    while ((op = *p++) != 0) {
        key = RW(p);
        switch (op) {
        case 0x50:                                /* literal */
            ins_add(g_stmt, g_mark60, (char *)p, (WORD)strlen((char *)p));
            p += strlen((char *)p) + 1;
            break;
        case 0x51:                                /* text of a sub-rule match */
            node_find14(key, &b, &c);
            if (b != 0xffff)
                emit_span(b, c);
            p += 2;
            break;
        case 0x52:                                /* text of a class/pattern match */
            node_find15(key, &b, &c);
            if (b != 0xffff)
                emit_span(b, c);
            p += 2;
            break;
        case 0x53:                                /* its data if any, else its text */
            node_find15_ptr(key, &ptr);
            if (!ptr) {
                node_find15(key, &b, &c);
                if (b != 0xffff) {
                    p += 2;
                    emit_span(b, c);
                    break;
                }
            } else
                ins_add(g_stmt, g_mark60, ptr, (WORD)strlen(ptr));
            p += 2;
            break;
        case 0x57:                                /* text of the dictionary match */
            node_find15(0xfffe, &b, &c);
            if (b != 0xffff)
                emit_span(b, c);
            break;
        case 0x58:                                /* its phonetics, else its text */
            node_find15_ptr(0xfffe, &ptr);
            if (!ptr) {
                node_find15(0xfffe, &b, &c);
                if (b != 0xffff)
                    emit_span(b, c);
            } else
                ins_add(g_stmt, g_mark60, ptr, (WORD)strlen(ptr));
            break;
        case 0x06:                                /* exit with a code */
            op = *p++;
            rule_emit(p);
            return op;
        default:
            assert_fail("FALSE", 0xa33, "C:\\SPEECH\\NT\\CUSTOM\\SRC\\TMG_EXEC.C");
            break;
        }
    }
    return 0x56;
}

/* One rule pass: interpret the statement list over `text`; the rewritten
   text goes to *out. */
// @10009810
int __stdcall rule_pass(char *text, BYTE *rules, char **out)
{
    BYTE *q, *t, kind;
    WORD next;
    char *view;
    int r;

    *out = NULL;
    r = rules_begin(text, rules);
    if (r)
        return r;
    if (FBV_SETJMP(g_fe_jmp)) {
        ins_apply(NULL);
        nodes_free();
        work_free();
        g_rules_busy = 0;
        return -104;
    }
    while (g_stmt != 0xffff) {
    stmt:
        q = g_rule_code + g_stmt;
        kind = *q++;
        next = RW(q);
        q += 2;
        g_mark30 = 0xffff;
        g_mark60 = 0xffff;
        switch (kind) {
        case 0:                                   /* end of scope */
            stmt_pop();
            g_pos = g_scope_start;
            continue;
        case 1:                                   /* enter scope (flagged) */
            stmt_push(g_ae70, g_scope_start, g_end, next, (DWORD)g_scope_flag);
            g_scope_flag = 1;
            g_ae70 = g_scope_start;
            g_stmt += 3;
            continue;
        case 2:                                   /* enter scope */
            stmt_push(g_ae70, g_scope_start, g_end, next, (DWORD)g_scope_flag);
            g_ae70 = g_scope_start;
            g_scope_flag = 0;
            g_stmt += 3;
            continue;
        case 3:                                   /* rewrite rule */
            nodes_clear();
            g_rule_result = 0x56;
            g_ae68 = g_mark78 = g_pos + 1;
            view_unlock();
            if (rule_exec(&q)) {
                work_delete(g_stmt, g_mark60, (WORD)(g_mark30 - g_mark60));
                r = rule_emit(q);
                g_pos = g_mark78;
                g_rule_result = r;
            } else
                g_pos = g_ae68;
            if (g_pos > g_end || g_scope_flag) {
                g_pos = g_scope_start;
                g_stmt = next;
            }
            if (g_rule_result != 0x56)
                g_stmt = 0xffff;
            if (g_stmt != 0xffff)
                goto stmt;
            stmt_pop();
            g_pos = g_scope_start;
            continue;
        case 4:                                   /* narrow to the next match */
            if (g_rule_result == 0x54 || g_pos > g_end)
                goto pop_scopes;
            nodes_clear();
            g_ae68 = g_mark78 = g_pos + 1;
            view_lock_orig();
            t = q;
            view = g_view;
            for (;;) {
                if (!rule_exec(&t)) {
                    g_pos = g_ae68;
                    g_view = view;
                    if (g_pos <= g_end)
                        goto next_stmt;
                    while (!stmt_pop() && (g_end < g_scope_start || g_stmt == 0xffff))
                        ;
                    g_pos = g_scope_start;
                    goto next_stmt;
                }
                if (!t || !*t)
                    break;
            }
            g_view = view;
            stmt_push(g_ae70, g_mark78, g_end, g_stmt, (DWORD)g_scope_flag);
            g_pos = g_scope_start = g_ae70 = g_mark60;
            g_end = g_mark30 - 1;
            g_stmt = next;
            continue;
        pop_scopes:
            while (!stmt_pop() && (g_end < g_scope_start || g_stmt == 0xffff))
                ;
            g_rule_result = 0x56;
            g_pos = g_scope_start;
            continue;
        default:
            if (kind == 0x64 || kind == 0x65)
                g_stmt += 3;
            continue;                             /* (other kinds: the original loops forever) */
        }
    next_stmt:;
    }
    return rules_end(out);
}

/* Which kinds of text occur (until a bit of `mask` is found): 1 letters,
   2 digits, 8 <<~...> markup, 0x10 dictionary references; bits 0xffe0 are
   always set. */
// @10007cd0
WORD __cdecl text_classify(const char *s, WORD mask)
{
    WORD f = 0xffe0;
    char c, a;

    while ((c = *s++) != 0) {
        if (mask & f)
            return f;
        if (CRT_ISDIGIT(c)) {
            while (CRT_ISDIGIT(*s))
                s++;
            f |= 2;
        } else if (CRT_ISALPHA(c)) {
            while (CRT_ISALPHA(*s))
                s++;
            f |= 1;
        } else if (c == '<' && s[0] == '<' && s[1] == '~') {
            f |= 8;
            if (s[2] == 0x1b || s[2] == 0x1c)
                f |= 0x10;
            do {
                a = *s;
                if (!a)
                    break;
                s++;
            } while (a != '>');
            if (*s)
                s++;
        } else if (c == 0x1b || c == 0x1c) {
            f |= 0x10;
            while (CRT_ISDIGIT(*s) || *s == '+' || CRT_ISALPHA(*s))
                s++;
        }
    }
    return f;
}

/* Text -> ProVoice phonetics: run the font's rule passes (each selected by
   the kinds of text present), then the intonation pass.  mode 1 gives
   dictionary-style phonetics without intonation.  The result is shared
   memory the caller frees with FreePhoneticsBuffer.  (The original
   TextToPhonetics; see below.) */
static char *text_to_phonetics(BYTE *scb, char *text, WORD mode)
{
    char *buf, *next = NULL, *res, *out;
    const WORD *sel, *mask;
    HGLOBAL *pass;
    int need_classify = 1, i;
    WORD kinds = 0;
    size_t len;

    if (!text || !*text)
        return NULL;
    if (!SCBF(scb, int, 0x15c))
        return NULL;
    len = strlen(text);
    if (len >= 0x2000) {
        if (!(SCBF(scb, DWORD, SCB_FLAGS) & 8))
            report_error(scb, -128);
        return NULL;
    }
    g_err_scb = scb;
    buf = mem_alloc(len + 10);
    buf[0] = ' ';
    strcpy(buf + 1, text);
    buf[len + 1] = ' ';
    sel = LockResource(SCBF(scb, HGLOBAL, 0x228));
    mask = sel;
    pass = &SCBF(scb, HGLOBAL, 0x160);
    for (i = 0; i < SCBF(scb, int, 0x230); i++, pass++, mask++) {
        if (sel) {
            if (need_classify) {
                kinds = text_classify(buf, *mask);
                need_classify = 0;
            }
            if (!(*mask & kinds))
                continue;
        }
        rule_pass(buf, LockResource(*pass), &next);
        mem_free(buf);
        need_classify = 1;
        buf = next;
    }
    res = fe_intonation(buf, mode);
    mem_free(buf);
    if (!res)
        return NULL;
    out = mem_alloc_shared(strlen(res) + 1);
    strcpy(out, res);
    mem_free(res);
    return out;
}

/* Added (parameter 22): convert `text` sentence by sentence, as Say does, so
   every sentence gets its contour and its end pause (the current voices'
   rules mark only the start of the whole text).  The sentences are found
   with the font's sentence rules like NextSentence, but without touching
   NextSentence's position in the SCB, which Say may be using. */
static char *text_to_phonetics_by_sentence(BYTE *scb, char *text)
{
    char *copy, *p, *cut, *ph, *all = NULL, *out;
    size_t len = 0, rest;
    int n;
    char saved;

    g_err_scb = scb;
    copy = mem_alloc(strlen(text) + 1);
    if (!copy)
        return NULL;
    strcpy(copy, text);
    for (p = copy; *p; p += n) {
        rule_pass(p, LockResource(SCBF(scb, HGLOBAL, 0x22c)), &cut);
        n = (int)strlen(cut);
        mem_free(cut);
        if (SCBF(scb, int, 0x50) == -1)          /* old fonts: rule padding */
            n -= 2;
        rest = strlen(p);
        if (n <= 0) {                             /* (NextSentence skips a character) */
            n = 1;
            continue;
        }
        if ((size_t)n > rest)
            n = (int)rest;
        saved = p[n];
        p[n] = 0;
        ph = text_to_phonetics(scb, p, 0);
        p[n] = saved;
        if (!ph)
            continue;
        all = mem_realloc(all, len + strlen(ph) + 2);
        if (!all) {
            mem_free(ph);
            break;
        }
        if (len)
            all[len++] = ' ';
        strcpy(all + len, ph);
        len += strlen(ph);
        mem_free(ph);
    }
    mem_free(copy);
    if (!all)
        return NULL;
    out = mem_alloc_shared(len + 1);
    strcpy(out, all);
    mem_free(all);
    return out;
}

/* With the sentence pause set (parameter 22), mode 0 converts sentence by
   sentence; otherwise exactly the original. */
// @10007ea0
char *__stdcall TextToPhonetics(BYTE *scb, char *text, WORD mode)
{
    if (mode == 0 && SCBF(scb, int, SCB_SENT_PAUSE) >= 0
        && text && *text && strlen(text) < 0x2000 && SCBF(scb, int, 0x15c))
        return text_to_phonetics_by_sentence(scb, text);
    return text_to_phonetics(scb, text, mode);
}
