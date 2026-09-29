/* Backend (PCM generation) setup and teardown
   (FBVTV32.DLL 0x10003a20-0x10003bdb, 0x10005910). */
#include "../include/fbv.h"

static DWORD q6(int v)
{
    return (DWORD)v << 6;
}

/* Pre-pass over the phonetic string: count the INST records between pitch
   targets and queue one PITCHSEG per target, so pitch can glide linearly
   from one target to the next. */
// @10005a20
void __cdecl synth_scan(char *phon)
{
    const SPEECHHDR *hdr = SCBF(g_scb, SPEECHHDR *, SCB_HDR);
    int pitch = (int)(hdr->rate / hdr->f4);      /* the voice's natural pitch */
    int count = 0, cur = 0, prev, v = 0, next, t;
    int after_pause = 0, pitch_pending = 0, done = 0;
    char *q1, *q2;
    PITCHSEG seg = {0};

    do {
        switch (phon_next_token(&phon, &v)) {
        case TOK_PHONEME:
            prev = cur;
            cur = v;
            if (after_pause) {
                count += inst_list_count(prev, cur, 3);
                after_pause = 0;
                pitch_pending = 0;
            } else {
                if (!pitch_pending)
                    count += inst_list_count(prev, cur, 2);
                pitch_pending = 0;
                count += inst_list_count(prev, cur, 3);
            }
            break;
        case TOK_PITCH:
            if (!pitch_pending) {
                /* the left half of the next phoneme belongs to this segment */
                q1 = q2 = phon;
                do
                    t = phon_next_token(&q1, &pitch_pending);   /* (value discarded) */
                while (t == TOK_ERROR);
                next = t == TOK_DELAY ? 0 : phon_next_phoneme(&q2);
                count += inst_list_count(cur, next, 2);
                seg.count = count;
                seg.pitch = q6(pitch);
                if (count > 0)
                    seg.slope = ((int)q6(v - pitch) + count / 2) / count;
                else
                    seg.slope = (int)q6(v - pitch);
                count = 0;
                queue_push(g_attrib_queue, &seg);
                pitch_pending = 1;
            }
            pitch = v;
            break;
        case TOK_DELAY:
            after_pause = 1;
            prev = cur;
            cur = 0;
            if (!pitch_pending)
                count += inst_list_count(prev, 0, 2);
            break;
        case TOK_END:
            if (count > 0) {
                seg.count = count;
                seg.slope = 0;
                seg.pitch = q6(pitch);
                queue_push(g_attrib_queue, &seg);
            }
            done = 1;
            break;
        }
    } while (!done);
    seg.count = 1000;
    seg.slope = 0;
    seg.pitch = q6(pitch);
    if (queue_push(g_attrib_queue, &seg))
        SCBF(g_scb, int, 0x4c) = -101;
}

/* Reset the synthesizer for a new phonetic string.  pitch and speed are on
   the 0..9 attribute scale (5 = the voice's normal). */
// @10005910
int __cdecl synth_prepare(char *phon, int pitch, int speed)
{
    BYTE *head;
    int i;

    pitch -= 5;
    g_pitch_set = pitch > 0 ? pitch * 20 : pitch * 40;
    g_phonetics = phon;
    g_cur_phon = 0;
    g_synth_done = 0;
    g_synth_state = 5;
    g_pause = -1;
    g_speed_set = speed * 10;
    g_inst_idx = 0xffff;
    phon_build_index((const char *)(SCBF(g_scb, SPEECHHDR *, SCB_HDR) + 1));   /* symbols follow the 7 header dwords */
    g_pitch_base = SCBF(g_scb, int, 0x3b8);
    g_attrib_queue = queue_new(16);
    if (!g_attrib_queue)
        return -101;
    synth_scan(g_phonetics);
    head = queue_peek(g_attrib_queue);
    g_pitch_seg = (PITCHSEG *)head;
    g_accent_pitch = 0;
    g_seg_pitch = (int)(g_pitch_seg->pitch - g_pitch_seg->slope);
    for (i = 0; i < 3; i++) {
        g_c280[4 * i + 0] = 0;
        g_c280[4 * i + 1] = -1;
        g_c280[4 * i + 2] = 0;
        g_c280[4 * i + 3] = 0;
    }
    return 0;
}

/* OpenBackend's core: prepare the synthesizer and the output state. */
// @10003a20
int __stdcall backend_open(char *phon, int pitch, int speed)
{
    const SPEECHHDR *hdr;
    int r = synth_prepare(phon, pitch, speed);
    if (r)
        return r;
    hdr = SCBF(g_scb, SPEECHHDR *, SCB_HDR);
    g_ticks_per_byte = 0x3e8000u / ((hdr->bits >> 3) * hdr->rate);
    g_wave_len = 0;
    g_time_target = 0;
    g_wave_pos = 0;
    g_time_actual = 0;
    g_reps_left = 0;
    g_prev_play.reps = 0;
    g_prev_play.period = 0;
    g_c2c8 = 0;
    g_time_base = 0;
    g_c2c0 = 0;
    if (hdr->bits == 8) {
        if (hdr->rate <= 9000)       { g_join_len = 10; g_join_step = 0xba2; }
        else if (hdr->rate <= 11025) { g_join_len = 15; g_join_step = 0x800; }
        else                         { g_join_len = 31; g_join_step = 0x400; }
        g_last_sample = 0x80;
    } else {
        if (hdr->rate <= 9000)       { g_join_len = 20; g_join_step = 0xba2; }
        else if (hdr->rate <= 11025) { g_join_len = 30; g_join_step = 0x800; }
        else                         { g_join_len = 62; g_join_step = 0x400; }
        g_last_sample = 0;
    }
    g_render_done = 0;
    g_out_bytes = 0;
    g_play.rec.flags = 0;
    g_prev_play.rec.flags = 0;
    g_out_queue = queue_new(12);
    if (!g_out_queue) {
        synth_get_attribs(&pitch, &speed);    /* the original writes into its own argument slots */
        return -101;
    }
    return 0;
}

// @10003bb0
void __stdcall backend_close(int *pitch, int *speed)
{
    synth_get_attribs(pitch, speed);
    if (g_out_queue) {
        queue_free(g_out_queue);
        g_out_queue = NULL;
    }
}
