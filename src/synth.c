/* Synthesis sequencing: the event stream GetPCMdata renders
   (FBVTV32.DLL 0x10005210-0x100053bb, 0x100057c0). */
#include <stddef.h>
#include <string.h>
#include "../include/fbv.h"

/* Next synthesis event: an INST record to play (type 1), an attribute change
   (type 2) or a mouth shape (type 3).  NULL when the phonetic string is done.
   States: 1 mouth shape, 2 left demi-diphone, 3 right demi-diphone,
   4 attribute event, 5 (default) fetch the next phoneme. */
// @10005210
SYNEV *__cdecl synth_next_event(void)
{
    DWORD idx = g_inst_idx;
    int state, r;

    if (idx != 0xffff && ++idx != 0xffff)
        goto record;                              /* continue the current INST list */
    state = g_synth_state;
    for (;;) {
        g_synth_state = state;
        g_inst_idx = idx;
        switch (state) {
        case 1:                                   /* mouth shape of the current phoneme */
            font_copy_rec238(&g_event.rec, 3, g_cur_phon);
            g_event.type = 3;
            g_synth_state = g_pause >= 0 ? 4 : 3;
            return &g_event;
        case 2:
            g_inst_idx = idx;
            if (g_pause == -2) {
                g_pause = -1;
                state = 3;
                break;
            }
            state = 1;
            idx = demi_left(g_prev_phon, g_cur_phon);
            break;
        case 3:
            state = 5;
            idx = demi_right(g_prev_phon, g_cur_phon);
            break;
        case 4:                                   /* pending attribute change */
            g_event.rec.flags = (DWORD)g_pause;
            g_event.rec.len = (DWORD)g_speed_set;
            g_event.type = 2;
            g_pause = -2;
            g_synth_state = 5;
            return &g_event;
        default:
            if (g_synth_done)
                return NULL;
            r = synth_next_phoneme();
            state = g_synth_state;
            idx = g_inst_idx;
            if (r) {
                g_event.type = r;
                return &g_event;
            }
            break;
        }
        g_synth_state = state;
        if (idx != 0xffff)
            break;
    }
record:
    g_inst_idx = idx;
    g_event.type = 1;
    font_copy_inst(&g_event.rec, sizeof g_event.rec, idx);
    if (g_event.rec.flags & 0x100)
        g_inst_idx = 0xffff;                      /* last record of the list */
    synth_apply_pitch(&g_event.rec);
    return &g_event;
}

/* Consume the next token of the phonetic string.  Returns 0, or an event
   type for g_event (4 word boundary, 5 bookmark, 6 volume). */
// @100053d0
int __cdecl synth_next_phoneme(void)
{
    int v = 0;
    switch (phon_next_token(&g_phonetics, &v)) {
    case TOK_PHONEME:
        g_synth_state = 2;
        g_prev_phon = g_cur_phon;
        g_cur_phon = v;
        return 0;
    case TOK_VOLUME:
        g_event.rec.flags = v;
        return 6;
    case TOK_SPEED:
        g_speed_set = v * 10;
        return 0;
    case TOK_PITCHSET:
        v -= 5;
        g_pitch_set = v > 0 ? v * 20 : v * 40;
        return 0;
    case TOK_DELAY:
        g_synth_state = 2;
        g_prev_phon = g_cur_phon;
        g_cur_phon = 0;
        g_pause = v;
        return 0;
    case TOK_BRACKET_R:
    case TOK_BRACKET_L:
        synth_accent(0, v);
        return 0;
    case TOK_SLASH:     synth_accent(g_sec_pitch, 0); return 0;
    case TOK_BACKSLASH: synth_accent(-g_sec_pitch, 0); return 0;
    case TOK_PRIMARY:   synth_accent(g_prim_pitch, g_prim_speed); return 0;
    case TOK_SECONDARY: synth_accent(g_sec_pitch, g_sec_speed); return 0;
    case TOK_DESTRESS:  synth_accent(g_de_pitch, g_de_speed); return 0;
    case TOK_BAR:
        g_event.rec.flags = v;
        return 5;
    case TOK_WORD:
        return 4;
    case TOK_END:
        g_synth_done = 1;
        g_synth_state = 2;
        g_prev_phon = g_cur_phon;
        g_cur_phon = 0;
        return 0;
    }
    return 0;                                     /* TOK_PITCH is handled by the contour */
}

/* Stress accent on the current phoneme: pitch rises by `pitch` over the
   right half of the current demi-diphone pair and falls back over the left
   half of the next; `speed` changes the duration of that stretch (beyond
   +-200 it is an absolute duration: -200-n = n% of the length, 200+n = n ms).
   Written into accent slots 1 and 2 of g_c280. */
// @100055d0
void __cdecl synth_accent(int pitch, int speed)
{
    const SPEECHHDR *hdr;
    char *p = g_phonetics;
    int cur = g_cur_phon, n1, n2, right, left, t;

    n1 = phon_next_phoneme(&p);
    n2 = phon_next_phoneme(&p);
    if (g_c280[1] == -1) {                        /* slot 0 idle: hold over this left half */
        g_c280[2] = 0;
        g_c280[0] = 0;
        g_c280[1] = inst_list_count(cur, n1, 2);
    }
    g_sample_total = 0;
    right = inst_list_count(cur, n1, 3);
    left = inst_list_count(n1, n2, 2);
    hdr = SCBF(g_scb, SPEECHHDR *, SCB_HDR);
    g_sample_total = (int)g_sample_total >> (hdr->bits >> 4);   /* bytes -> samples */
    if (speed < -200 || speed > 200) {
        if (speed < -200)
            t = (-200 - speed) * (int)g_sample_total / 100;
        else
            t = (int)(hdr->rate * (DWORD)(speed - 200) / 1000);
        speed = g_sample_total ? 0xb2 - ((int)((DWORD)t << 7)) / (int)g_sample_total : g_speed_set;
        speed -= g_speed_set;
    }
    g_c280[7] += speed;                           /* slot 1 */
    g_c280[4] = 0;
    g_c280[8] += (int)((DWORD)(pitch_scale(pitch + 50) - g_pitch_base) << 6);   /* slot 2 */
    g_c280[5] = right;
    if (right > 0)
        g_c280[6] = g_c280[8] / right;
    g_c280[11] += speed;
    g_c280[9] = left;
    if (left > 0)
        g_c280[10] = -(g_c280[8] / left);
}

/* Pitch and rate for one outgoing INST record: the bracket-accent slots
   (g_c280, three {pitch, count, slope, rate} entries) plus the pitch contour
   queued by synth_scan. */
// @100057c0
void __cdecl synth_apply_pitch(INSTREC *rec)
{
    SYNEV *ev = (SYNEV *)((BYTE *)rec - offsetof(SYNEV, rec));

    if (g_c280[1] == 0) {
        for (;;) {                                /* drop exhausted accent slots */
            memmove(&g_c280[0], &g_c280[4], 0x20);
            g_c280[9] = -1;
            g_c280[11] = 0;
            g_c280[8] = 0;
            if (g_c280[1] > 0) {
                g_accent_pitch = g_c280[0] - g_c280[2];
                break;
            }
            if (g_c280[1] < 0)
                break;
        }
    }
    if (g_c280[1] > 0) {
        g_accent_pitch += g_c280[2];
        g_c280[1]--;
    }
    ev->rate = g_c280[3] + g_speed_set;
    ev->pitch = pitch_scale(50);
    if (!g_pitch_seg)
        return;
    while (g_pitch_seg->count == 0) {             /* next contour segment */
        g_pitch_seg = (PITCHSEG *)queue_pop(g_attrib_queue);
        if (!g_pitch_seg)
            return;
        g_seg_pitch = (int)(g_pitch_seg->pitch - g_pitch_seg->slope);
    }
    if (g_pitch_seg->count > 0) {
        g_seg_pitch += g_pitch_seg->slope;
        g_pitch_seg->count--;
    }
    ev->pitch += (g_seg_pitch + g_accent_pitch) / 64 - g_pitch_base;
}
