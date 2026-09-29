/* Phonetic-string tokenizer and phoneme tables
   (FBVTV32.DLL 0x100051c0, 0x10005750, 0x100058d0, 0x10005c60-0x1000615f). */
#include "../include/fbv.h"

/* Walk one demi-diphone's INST list (side 2 = left table, else right) until
   the record flagged 0x100 (last); add each record's length to
   g_sample_total.  Returns the record count, 0 for "play nothing" (0xffff). */
// @10005750
int __cdecl inst_list_count(DWORD prev, DWORD cur, int side)
{
    INSTREC rec;
    DWORD idx = side == 2 ? demi_left(prev, cur) : demi_right(prev, cur);
    int n = 0;
    if (idx == 0xffff)
        return 0;
    do {
        font_copy_inst(&rec, sizeof rec, idx++);
        n++;
        g_sample_total += rec.len;
    } while (!(rec.flags & 0x100));
    return n;
}

/* Relative pitch (a bare \n command, clamped to -100..200; 50 = neutral)
   -> absolute pitch around the voice's base. */
// @100051c0
int __cdecl pitch_scale(int v)
{
    if (v > 200)
        v = 200;
    else if (v < -100)
        v = -100;
    return (v - 50) * g_pitch_base * 70 / 15000 + g_pitch_base;
}

/* Parse an optionally signed decimal number at *pp; on success store it,
   advance past it and return 1. */
// @100060c0
int __cdecl phon_parse_int(char **pp, int *out)
{
    char *s = *pp;
    if (!CRT_ISDIGIT(*s) && *s != '+' && *s != '-')
        return 0;
    *out = str_atoi(s);
    if (*s == '+' || *s == '-')
        s++;
    while (CRT_ISDIGIT(*s))
        s++;
    *pp = s;
    return 1;
}

/* \[n / \]n argument: nM means n+200, a bare n means -200-n. */
static int bracket_arg(char **p, int *value, int dflt)
{
    if (!phon_parse_int(p, value))
        *value = dflt;
    else if (**p == 'M') {
        *value += 200;
        (*p)++;
    } else
        *value = -200 - *value;
    return 0;
}

/* Next token of a ProVoice phonetic string.  Returns a TOK_* code, stores
   its argument in *value and advances *pp (except at the end: TOK_END,
   nothing written). */
// @10005d10
int __cdecl phon_next_token(char **pp, int *value)
{
    char *p = *pp;
    int v = 0, tok;

    if (!p || !*p)
        return TOK_END;
    if (*p != '\\') {
        v = g_phon_index[(BYTE)*p++];
        tok = v == 0xff ? TOK_ERROR : TOK_PHONEME;
        goto done;
    }
    p++;
    if (*p == SCBF(g_scb, int, 0x58)) {      /* the SCB's bookmark character */
        p++;
        tok = TOK_BAR;
        phon_parse_int(&p, &v);
        goto done;
    }
    switch (*p++) {
    case '"':  tok = TOK_SECONDARY; goto done;
    case '\'': tok = TOK_PRIMARY; goto done;
    case '-':
        if (CRT_ISDIGIT(*p))
            break;                               /* a negative number */
        tok = TOK_DESTRESS;
        goto done;
    case '/':  tok = TOK_SLASH; goto done;
    case 'D':
        if (!phon_parse_int(&p, &v)) {
            tok = TOK_ERROR;
            goto done;
        }
        tok = TOK_DELAY;
        if (*p == 'M')
            p++;                                 /* milliseconds */
        else
            v *= 250;                            /* quarter seconds */
        goto done;
    case 'P':  tok = phon_parse_int(&p, &v) ? TOK_PITCHSET : TOK_ERROR; goto done;
    case 'S':  tok = phon_parse_int(&p, &v) ? TOK_SPEED : TOK_ERROR; goto done;
    case 'V':  tok = phon_parse_int(&p, &v) ? TOK_VOLUME : TOK_ERROR; goto done;
    case '[':  tok = TOK_BRACKET_L; bracket_arg(&p, &v, -g_sec_speed); goto done;
    case '\\': tok = TOK_BACKSLASH; goto done;
    case ']':  tok = TOK_BRACKET_R; bracket_arg(&p, &v, g_sec_speed); goto done;
    case '^':  tok = TOK_WORD; goto done;
    case '|':  tok = TOK_BAR; goto done;
    }
    /* \n = pitch relative to the voice, \nH = absolute pitch in Hz (max 511) */
    p--;
    if (!phon_parse_int(&p, &v)) {
        tok = TOK_ERROR;
        p++;
        goto done;
    }
    tok = TOK_PITCH;
    if (*p == 'H') {
        p++;
        if (v >= 0x1ff)
            v = 0x1ff;
    } else
        v = pitch_scale(v);
done:
    *pp = p;
    *value = v;
    return tok;
}

/* Index of the next phoneme at *pp, skipping commands; 0 at a pause or at
   the end of the string. */
// @100058d0
int __cdecl phon_next_phoneme(char **pp)
{
    int v = 0, tok;
    for (;;) {
        tok = phon_next_token(pp, &v);
        if (tok == TOK_PHONEME)
            return v;
        if (tok == TOK_END || tok == TOK_DELAY)
            return 0;
    }
}

/* Current pitch and speed settings on the 0..9 scale; drops g_attrib_queue. */
// @10005c60
void __cdecl synth_get_attribs(int *pitch, int *speed)
{
    *pitch = g_pitch_set / (g_pitch_set > 0 ? 20 : 40) + 5;
    *speed = g_speed_set / 10;
    if (g_attrib_queue) {
        queue_free(g_attrib_queue);
        g_attrib_queue = NULL;
    }
}

/* Build the symbol -> phoneme lookup from SPEECH_HDR's symbol list: one
   phoneme per line, every character of a line maps to that phoneme. */
// @10005cc0
void __cdecl phon_build_index(const char *symbols)
{
    int i = 0;
    memset(g_phon_index, 0xff, 256);
    for (; *symbols; symbols++) {
        if (*symbols == '\n') {
            i++;
            continue;
        }
        g_phon_index[(BYTE)*symbols] = (BYTE)i;
        g_phon_char[i] = *symbols;
    }
}
