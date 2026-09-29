/* Sentence intonation: turns the front end's marked-up phonetics into the
   final phonetic string with \nH pitch targets and \DnM pauses
   (FBVTV32.DLL 0x10001000-0x1000184c). */
#include <stdio.h>
#include <string.h>
#include "../include/fbv.h"

/* pitch_scale's twin for the front end's copy of the base pitch. */
// @10001000
int __cdecl fe_pitch_scale(int v)
{
    if (v > 200)
        v = 200;
    else if (v < -100)
        v = -100;
    return (v - 50) * g_fe_base * 70 / 15000 + g_fe_base;
}

/* Pitch attribute (0..9, 5 = normal) -> offset added to every target. */
// @10001050
void __cdecl fe_set_pitch_attr(int attr)
{
    int a = attr - 5;
    g_fe_attr = a > 0 ? a * 20 : a * 40;
    g_fe_attr = fe_pitch_scale(g_fe_attr + 50) - g_fe_base;
}

/* Append a character to the output buffer (2 KB, grown by 512 bytes);
   out of memory longjmps back to fe_intonation. */
// @10001590
int __cdecl out_putc(int c)
{
    char *p;
    if (!g_out_buf) {
        g_out_buf = mem_alloc(0x800);
        if (!g_out_buf)
            FBV_LONGJMP(g_out_jmp, -1);
        g_out_cap = 0x800;
        g_out_len = 0;
    }
    if ((int)g_out_len >= (int)g_out_cap) {
        g_out_cap += 0x200;
        p = mem_realloc(g_out_buf, g_out_cap);
        if (!p) {
            mem_free(g_out_buf);
            FBV_LONGJMP(g_out_jmp, -1);
        }
        g_out_buf = p;
    }
    if (g_out_buf)
        g_out_buf[g_out_len++] = (char)c;
    return 0;
}

// @10001650
int __cdecl out_puts(const char *s)
{
    while (*s)
        out_putc(*s++);
    return 0;
}

/* Emit a \nH pitch target for the current contour pitch plus `offset`,
   unless it equals the previous one. */
// @10001680
int __cdecl fe_emit_pitch(int offset)
{
    char buf[16];                  /* (8 in the original) */
    int v = offset + ((g_fe_pitch + 0x80) >> 8);
    if (v == g_fe_last_pitch)
        return 0;
    g_fe_last_pitch = v;
    v += g_fe_attr;
    if (v < 0)
        v = 0;
    sprintf(buf, "\\%dH ", v);
    return out_puts(buf);
}

/* Phoneme characters up to the next \b (sentence start) mark; backslash
   commands are skipped. */
// @100016e0
int __cdecl fe_count_phonemes(const char *s)
{
    const char *end = s + strlen(s);
    int in_cmd = 0, n = 0;
    char c;
    while (end > s) {
        c = *s++;
        if (in_cmd) {
            if (c == '\'' || c == '"' || c == '-' || c == ' ')
                in_cmd = 0;
            if (c == 'b')
                return n;
        } else if (c == '\\')
            in_cmd = 1;
        else if (c < 0 || c > ' ')
            n++;
    }
    return n;
}

/* Copy the next item of the marked-up phonetics to the output and classify
   it: 1 phoneme character, 2 \b (sentence), 3 \t (tone), 4 \d (phrase
   pause), 5 \^, 6 other command (copied through), 7 end, 8 \|.
   *ch receives the character following the item (e.g. the digit of \b1). */
// @10001750
int __cdecl fe_next_item(char **pp, int *ch)
{
    char *p = *pp;
    int kind, c, cmd;

    if (*p == ' ') {
        out_putc(*p);
        while (*p == ' ')
            p++;
    }
    if (!*p) {
        *pp = p;
        return 7;
    }
    if (*p != '\\') {
        out_putc(*p);
        kind = 1;
        goto out;
    }
    cmd = p[1];
    if (cmd == 'b')      { p += 2; kind = 2; goto out; }
    if (cmd == 't')      { p += 2; kind = 3; goto out; }
    if (cmd == 'd')      { p += 2; kind = 4; goto out; }
    if (cmd == '^')      { p += 1; kind = 5; goto out; }
    if (cmd == '|')      { p += 1; kind = 8; goto out; }
    /* any other command is copied through up to its terminator.  (For \P the
       original re-applies the pitch attribute on every character, reading
       two characters ahead each time; the last one wins.) */
    for (;;) {
        c = *p;
        if (cmd == 'P')
            fe_set_pitch_attr(p[2] - '0');
        out_putc(c);
        if (c == '\'' || c == '"' || c == '-' || c == ' ' || c == 0)
            break;
        p++;
    }
    kind = 6;
out:
    *ch = *p;
    if (*p)
        p++;
    *pp = p;
    return kind;
}

/* Added (parameter 22): a sentence pause of `ms`; 0 = none. */
static void sentence_pause(int ms)
{
    char buf[16];
    if (ms <= 0)
        return;
    fe_emit_pitch(0);
    sprintf(buf, "\\D%dM ", ms);
    out_puts(buf);
}

/* Build the final phonetic string.  mode 0: add the sentence pitch contour
   (declining from 70% to 20% of the voice's range per sentence; questions
   end at 90%) and pauses (\d: 250 ms, sentence end: 500 ms).  Other modes
   only drop the markup.  Returns the new buffer, or NULL.

   The original pauses only once, at the end, and only if phonemes follow
   the last sentence mark (\bN): sentences converted together run on, and
   in the older voices, whose rules put the next sentence's mark right after
   a period, a period gets no pause at all.  With the sentence pause set
   (parameter 22, SCB_SENT_PAUSE >= 0) every sentence mark and the end get
   that pause instead, when phonemes came since the last one. */
// @10001090
char *__stdcall fe_intonation(char *phon, WORD mode)
{
    char *p, *end, buf[16];
    HMODULE font;
    HGLOBAL hres;
    DWORD unused[2];
    int ch, words, slope, top, mid, low, fin, pos, stop, span, tone = 0;
    int pause, since = 0;                         /* added: parameter 22 */

    g_out_buf = NULL;
    if (FBV_SETJMP(g_out_jmp))
        return NULL;
    for (p = phon; *p == ' '; p++)
        ;
    end = p + strlen(p);
    if (end == p)
        return NULL;

    if (mode != 0) {                              /* markup removal only */
        while (end > p) {
            fe_next_item(&p, &ch);
            while (*p == ' ')
                p++;
        }
        if (!g_out_buf)
            return NULL;
        for (end = g_out_buf + strlen(g_out_buf); end > g_out_buf && *(BYTE *)end <= ' '; end--)
            *end = 0;
        return g_out_buf;
    }

    pause = SCBF(g_err_scb, int, SCB_SENT_PAUSE);
    font = SCBF(g_err_scb, HMODULE, 0x15c);
    hres = LoadResource(font, FindResourceA(font, MAKEINTRESOURCE(256), "SPEECH_HDR"));
    if (!hres || !LockResource(hres))
        return g_out_buf;
    /* the stress increments are looked up but not used here */
    if (res_load_dword(font, "PrimStressPitchIncr", MAKEINTRESOURCE(10), &unused[0])) {
        unused[0] = 60;
        unused[1] = 30;
    } else
        res_load_dword(font, "SecStressPitchIncr", MAKEINTRESOURCE(10), &unused[1]);

    g_fe_last_pitch = -1;
    g_fe_base = SCBF(g_err_scb, int, 0x3b8);
    fe_set_pitch_attr(SCBF(g_err_scb, int, 0));
    top = fe_pitch_scale(70);
    mid = fe_pitch_scale(30);
    low = fe_pitch_scale(20);
    fin = fe_pitch_scale(90);
    g_fe_pitch = g_fe_base << 8;
    words = fe_count_phonemes(phon);
    slope = (top - low) << 8;
    if (words)
        slope /= words;
    g_fe_pitch = top << 8;
    pos = 0;
    fe_emit_pitch(0);
    stop = -1;

    while (end > p) {
        switch (fe_next_item(&p, &ch)) {
        case 1:                                   /* phoneme: step down the contour */
            since++;
            if (++pos == stop) {                  /* question: start the final rise */
                fe_emit_pitch(0);
                span = words - stop;
                if (span <= 0)
                    span = 1;
                stop = -1;
                slope = (g_fe_pitch - (fin << 8)) / span;
            }
            g_fe_pitch -= slope;
            break;
        case 2:                                   /* \bN: new sentence */
            if (pause >= 0 && since) {
                sentence_pause(pause);
                since = 0;
            }
            fe_emit_pitch(0);
            words = fe_count_phonemes(p);
            if (!words)
                break;
            if (ch == '1') {
                slope = ((top - low) << 8) / words;
                g_fe_pitch = top << 8;
                fe_emit_pitch(0);
            }
            if (ch == '2') {
                slope = ((g_fe_base - low) << 8) / words;
                g_fe_pitch = g_fe_base << 8;
                fe_emit_pitch(0);
            } else if (ch == '3') {
                stop = words * 80 / 100 - 1;
                slope = (top - mid) << 8;
                if (stop != -1)
                    slope /= stop + 1;
                g_fe_pitch = top << 8;
                fe_emit_pitch(0);
            }
            break;
        case 3:                                   /* \tN: tone */
            if (ch == '1')
                fe_emit_pitch(tone = low - g_fe_base);
            if (ch == '2')
                fe_emit_pitch(tone = mid - g_fe_base);
            if (ch == 'e') {
                fe_emit_pitch(tone);
                fe_emit_pitch(0);
            }
            break;
        case 4:                                   /* \d: phrase pause */
            fe_emit_pitch(mid - g_fe_base);
            sprintf(buf, "\\D%dM ", 250);
            out_puts(buf);
            fe_emit_pitch(g_fe_base - mid);
            break;
        case 5:                                   /* \^ */
            out_putc('\\');
            out_putc(ch);
            out_putc(' ');
            break;
        case 8:                                   /* \| */
            out_putc('\\');
            out_putc(ch);
            break;
        }
    }
    if (pause >= 0) {
        if (since)
            sentence_pause(pause);
    } else if (words > 0) {
        fe_emit_pitch(0);
        sprintf(buf, "\\D%dM ", 500);
        out_puts(buf);
    }
    FreeResource(hres);
    g_out_buf[g_out_len] = 0;
    return g_out_buf;
}
