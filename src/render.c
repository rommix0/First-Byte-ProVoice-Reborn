/* PCM rendering: pitch-synchronous waveform concatenation
   (FBVTV32.DLL 0x10003be0-0x10004900, 0x10008870-0x10008910). */
#include <stdlib.h>
#include <string.h>
#include "../include/fbv.h"

#define HDR() SCBF(g_scb, SPEECHHDR *, SCB_HDR)

/* The original copies with `rep movsd; rep movsb` where source and target
   overlap (target = source + n): sequential dword-then-byte copying, which
   repeats a short tail pattern.  memmove would not. */
static void rep_movs(BYTE *dst, const BYTE *src, DWORD n)
{
    DWORD i, w;
    for (i = 0; i < n / 4; i++) {
        memcpy(&w, src + 4 * i, 4);
        memcpy(dst + 4 * i, &w, 4);
    }
    for (i = n & ~3u; i < n; i++)
        dst[i] = src[i];
}

/* Fill caller's buffer with up to `size` bytes of PCM.  Returns the bytes
   produced; fewer than `size` (rest filled with silence) at the end. */
// @10003be0
int __stdcall synth_render(DWORD flags, BYTE *buf, WORD size)
{
    WORD left = size, avail;
    BYTE *out = buf;
    SYNEV *ev;

    if (g_render_done)
        return 0;
    if (g_wave_pos) {                             /* rest of the period cut last time */
        avail = g_wave_len - g_wave_pos;
        if (size < avail) {
            memcpy(buf, g_wave_buf + g_wave_pos, size);
            g_wave_pos += size;
            return size;
        }
        memcpy(buf, g_wave_buf + g_wave_pos, avail);
        g_wave_pos = 0;
        left = size - avail;
        g_reps_left--;
        out = buf + avail;
    }
    for (;;) {
        while (g_reps_left == 0) {
            ev = synth_next_event();
            if (!ev)
                goto finish;
            synth_handle_event(flags, ev);
        }
        if (g_play.rec.len) {
            int off = synth_join_offset();
            wave_get(g_wave_buf, &g_play.rec);
            g_wave_len = (WORD)wave_adjust(g_wave_buf, &g_play, off);
            g_time_actual += g_wave_len - g_play.period;
            if (HDR()->flags & 0x10)
                join_adaptive(g_wave_buf, g_wave_len);
            else
                join_fixed(g_wave_buf, g_wave_len);
        }
        if (g_wave_len > left) {
            memcpy(out, g_wave_buf, left);
            g_out_bytes += left;
            g_wave_pos = left;
            return size;
        }
        memcpy(out, g_wave_buf, g_wave_len);
        g_reps_left--;
        left -= g_wave_len;
        g_out_bytes += g_wave_len;
        out += g_wave_len;
    }
finish:
    memset(out, HDR()->bits == 16 ? 0 : 0x80, left);
    g_render_done = 1;
    synth_handle_event(flags, NULL);
    return size - left;
}

/* Join smoothing, part 1: skipped between repeats of one waveform unless it
   starts a phoneme (0x2000). */
static int join_skip(void)
{
    return g_prev_play.reps > 0 && g_play.reps == g_reps_left && !(g_play.rec.flags & 0x2000);
}

static void join_remember(const BYTE *buf, DWORD n)
{
    g_last_sample = HDR()->bits == 8 ? buf[n - 1] : *(const WORD *)(buf + n - 2);
}

/* Fade the first g_join_len bytes in from the previous period's last sample. */
// @10003e60
void __cdecl join_fixed(BYTE *buf, DWORD n)
{
    int i, frac;
    if (!join_skip()) {
        frac = (int)g_join_step;
        if (HDR()->bits == 8)
            for (i = 0; i < (int)g_join_len; i++) {
                buf[i] = (BYTE)mix_q15(buf[i], (short)g_last_sample, (short)frac);
                frac += g_join_step;
            }
        else
            for (i = 0; i < (int)g_join_len; i += 2) {
                *(short *)(buf + i) = (short)mix_q15(*(short *)(buf + i), (short)g_last_sample, (short)frac);
                frac += g_join_step;
            }
    }
    join_remember(buf, n);
}

/* Fade length proportional to the jump from the previous sample
   (8-bit: |jump| samples up to n/16; 16-bit: |jump|/256 up to n/32). */
// @10003f70
void __cdecl join_adaptive(BYTE *buf, DWORD n)
{
    int d, lim, i, frac;
    if (!join_skip()) {
        if (HDR()->bits == 8) {
            d = abs((int)buf[0] - (short)g_last_sample);
            lim = (int)n >> 4;
            if (d > lim)
                d = lim;
            if (d >= 2) {
                frac = (int)(g_join_step = 0x7fff / d);
                for (i = 0; i < d; i++) {
                    buf[i] = (BYTE)mix_q15(buf[i], (short)g_last_sample, (short)frac);
                    frac += g_join_step;
                }
            }
        } else {
            d = abs(*(short *)buf - (short)g_last_sample) >> 8;
            lim = (int)n >> 5;
            if (d > lim)
                d = lim;
            if (d >= 2) {
                frac = (int)(g_join_step = 0x7fff / d);
                for (i = 0; i < d; i++) {
                    ((short *)buf)[i] = (short)mix_q15(((short *)buf)[i], (short)g_last_sample, (short)frac);
                    frac += g_join_step;
                }
            }
        }
    }
    join_remember(buf, n);
}

/* How much to lengthen (+) or shorten (-) the stored waveform: its target
   period, glided from the previous voiced waveform's period over the repeats. */
// @100040d0
int __cdecl synth_join_offset(void)
{
    int off = g_play.period - (int)g_play.rec.len;
    if ((g_play.rec.flags & 0x80) && (g_prev_play.rec.flags & 0x80)) {
        if (g_reps_left > 1)
            return off + (g_prev_play.period - g_play.period) * (g_reps_left - 1) / g_play.reps;
        if (g_prev_play.reps == 0)
            off += (g_prev_play.period - g_play.period) / 2;
    }
    return off;
}

/* Change a waveform's length by `delta` bytes around its pitch mark:
   shortening cuts before the mark with a crossfade, lengthening pads after
   it (voiced: repeat the last sample; unvoiced: repeat the preceding audio).
   Returns the new length. */
// @10004140
int __cdecl wave_adjust(BYTE *buf, PLAYREC *r, int delta)
{
    int len = (int)r->rec.len, lim, cut, n, s, avail, k;
    BYTE *end, *mark;
    DWORD rest;

    if (delta + len > 0x1000)
        delta = 0x1000 - len;
    lim = len >> 4;
    if (len + delta < lim)
        delta = -lim;
    end = buf + len;
    if (!(HDR()->flags & 8) && len != (int)r->rec.len2)
        mark = end - r->rec.len2;
    else
        mark = end;

    if (HDR()->bits == 8) {
        if (delta < 0) {
            cut = -delta;
            lim = (int)(mark - buf) * 3 / 5;
            if (cut > lim) {
                mark += (-(lim + delta)) >> 1;
                if (mark > end)
                    mark = end;
                lim = (int)(mark - buf) * 4 / 5;
                if (cut > lim)
                    delta = -lim;
            }
            cut = -delta;
            n = (cut >> 2) + 1;
            if ((cut >> 2) + cut + 1 > (int)(mark - buf))
                n = (int)(mark - buf) - cut;
            if (cut == 0)
                goto done;
            xfade8(mark - cut - n, mark - n, n);
            rest = (DWORD)(end - mark);
            if (rest)
                memmove(mark - cut, mark, rest);
        } else if (delta > 0) {
            rest = (DWORD)(end - mark);
            if (rest)
                memmove(mark + delta, mark, rest);
            if (r->rec.flags & 0x80)
                memset(mark, mark[-1], delta);
            else
                rep_movs(mark, mark - delta, delta);
        }
    } else {
        delta &= ~1;
        if (delta < 0) {
            cut = -delta;
            lim = (int)(mark - buf) * 3 / 5;
            if (cut > lim) {
                mark += ((-(lim + delta)) >> 1) & ~1;
                if (mark > end)
                    mark = end;
                lim = (int)(mark - buf) * 4 / 5;
                if (cut > lim)
                    delta = -lim;
            }
            delta &= ~1;
            s = (-delta) >> 1;                        /* samples to cut */
            avail = (int)(mark - buf) / 2;
            n = (s >> 2) + 1;
            if ((s >> 2) + s + 1 > avail)
                n = avail - s;
            if (s == 0)
                goto done;
            xfade16((short *)(mark - 2 * (n + s)), (short *)(mark - 2 * n), n);
            rest = (DWORD)(end - mark);
            if (rest)
                memmove(mark - 2 * s, mark, rest);
        } else if (delta > 0) {
            memmove(mark + delta, mark, (DWORD)(end - mark));
            if (r->rec.flags & 0x80) {
                if ((delta & ~1) > 0)
                    for (k = delta >> 1; k; k--, mark += 2)
                        *(short *)mark = *(short *)(mark - 2);
            } else
                rep_movs(mark, mark - delta, delta);
        }
    }
done:
    return len + delta;
}

/* Linear crossfade of n samples: dst fades out while src fades in. */
// @100043a0
void __cdecl xfade8(BYTE *dst, const BYTE *src, int n)
{
    int step, frac = 0;
    if (!n)
        return;
    step = 0x7fff / n;
    for (; n > 0; n--, dst++, src++, frac += step)
        *dst = (BYTE)mix_q15(*src, *dst, (short)frac);
}

// @100043f0
void __cdecl xfade16(short *dst, const short *src, int n)
{
    int step, frac = 0;
    if (!n)
        return;
    step = 0x7fff / n;
    for (; n > 0; n--, dst++, src++, frac += step)
        *dst = (short)mix_q15(*src, *dst, (short)frac);
}

static DWORD event_time(void)
{
    return (g_time_base + g_out_bytes) * g_ticks_per_byte >> 12;   /* ms */
}

/* Act on one synthesis event: load the next waveform, start a pause, or
   queue a sync event (mouth / word / bookmark, if enabled in `flags`, and
   volume) for GetEvents.  ev == NULL marks the end of speech. */
// @10004440
void __cdecl synth_handle_event(DWORD flags, SYNEV *ev)
{
    OUTEV o = {0};
    int err = 0;

    if (!ev) {
        if (g_c2c0)
            synth_debug_hook(g_c2c8);
        o.type = 8;
        o.time = event_time() + 100;
        if (queue_push(g_out_queue, &o))
            SCBF(g_scb, int, 0x4c) = -101;
        return;
    }
    switch (ev->type) {
    case 1:                                       /* waveform */
        memcpy(&g_prev_play, &g_play, sizeof g_play);
        memcpy(&g_play, &ev->rec, sizeof g_play);
        synth_timing(&g_play);
        g_reps_left = g_play.reps;
        break;
    case 2:                                       /* pause: silent 128-sample blocks */
        memcpy(&g_prev_play, &g_play, sizeof g_play);
        g_wave_len = 0x80;
        g_reps_left = (int)HDR()->rate * (int)ev->rec.flags / 128000;
        g_wave_pos = 0;
        g_play.rec.flags = 0;
        g_play.rec.len = 0;
        if (HDR()->bits == 16) {
            memset(g_wave_buf, 0, 0x100);
            g_wave_len = 0x100;
            g_last_sample = 0;
        } else {
            memset(g_wave_buf, 0x80, 0x80);
            g_last_sample = 0x80;
        }
        break;
    case 3:                                       /* mouth shape (+ phoneme symbol) */
        if (g_c2c0)
            synth_debug_hook(g_c2c8);
        if (flags & 1) {
            o.time = event_time();
            o.type = 3;
            memcpy(&o.value, &ev->rec, 3);
            ((BYTE *)&o.value)[3] = (BYTE)g_phon_char[g_cur_phon];
            err = queue_push(g_out_queue, &o);
        }
        break;
    case 4:                                       /* word boundary */
        if (g_c2c0)
            synth_debug_hook(g_c2c8);
        if (flags & 2) {
            o.type = 4;
            o.time = event_time();                /* (the original leaves value unset) */
            err = queue_push(g_out_queue, &o);
        }
        break;
    case 5:                                       /* bookmark */
        if (g_c2c0)
            synth_debug_hook(g_c2c8);
        if (flags & 4) {
            o.time = event_time();
            o.type = 5;
            o.value = ev->rec.flags;
            err = queue_push(g_out_queue, &o);
        }
        break;
    case 6:                                       /* volume */
        if (g_c2c0)
            synth_debug_hook(g_c2c8);
        o.time = event_time();
        o.type = 6;
        o.value = (BYTE)ev->rec.flags;            /* (the original sets the low byte only) */
        err = queue_push(g_out_queue, &o);
        break;
    }
    if (err)
        SCBF(g_scb, int, 0x4c) = -101;
}

/* Output period and repeat count for a waveform: voiced ones repeat at the
   pitch period, and repeats are added or dropped so the produced duration
   tracks the requested one within half a period. */
// @10004760
void __cdecl synth_timing(PLAYREC *r)
{
    DWORD f = HDR()->flags;
    int base = (int)((f & 8) ? r->rec.len2 : r->rec.len);
    int reps = 1, period, dur, hi, lo;

    if (f & 0x10) {
        period = period_bytes(r->rec.len, base, r->pitch);
        if (!(r->rec.flags & 0x80))
            period = (int)r->rec.len;
        dur = scale_by_rate(base, r->rate);
    } else {
        period = period_bytes(base, base, r->pitch);
        if (!(r->rec.flags & 0x80) && period > (int)r->rec.len)
            period = (int)r->rec.len;
        dur = scale_by_rate((int)r->rec.len, r->rate);
    }
    g_time_target += dur;
    hi = g_time_target + (period >> 1);
    lo = g_time_target - (period >> 1);
    g_time_actual += period;
    if (!(r->rec.flags & 0x2100)) {
        if (g_time_actual < lo) {
            do {
                reps++;
                g_time_actual += period;
            } while (g_time_actual < lo);
        } else if (g_time_actual > hi) {
            while (reps) {
                reps--;
                g_time_actual -= period;
                if (g_time_actual <= hi)
                    break;
            }
        }
    }
    if (g_time_actual > 20000) {
        g_time_actual -= 10000;
        g_time_target -= 10000;
    }
    r->period = period;
    r->reps = reps;
}

/* Duration scaled by speed: rate 50 = unchanged, each step 1/128. */
// @10004860
int __cdecl scale_by_rate(int x, int rate)
{
    if (rate > 50)
        return x - ((rate - 50) * x >> 7);
    return x + ((50 - rate) * x >> 7);
}

/* Pitch period in bytes for a pitch in Hz (max 0x1000). */
// @10004890
int __cdecl period_bytes(DWORD unused1, DWORD unused2, int pitch)
{
    const SPEECHHDR *hdr = HDR();
    int r;
    (void)unused1;
    (void)unused2;
    if (pitch <= 0)
        return 0x1000;
    r = (int)((hdr->rate / (DWORD)pitch) << (hdr->bits >> 4));
    return r >= 0x1000 ? 0x1000 : r;
}

/* Empty in the release build (a debugging hook). */
// @10004900
void __cdecl synth_debug_hook(DWORD v)
{
    (void)v;
}

/* Output position: mode 0 bytes, mode 1 ms; other modes return the mode. */
// @100048d0
DWORD __cdecl synth_position(int mode)
{
    if (mode == 0)
        return g_out_bytes;
    if (mode == 1)
        return (g_out_bytes + g_time_base) * g_ticks_per_byte >> 12;
    return (DWORD)mode;
}

/* Hand the queued sync events to the caller as 12-byte records
   {position, message, value}: 101 mouth shape (3 shape bytes + phoneme
   symbol), 102 word, 103 bookmark, each only if enabled in the SCB flags.
   position is the event time in ms when `ms` is set, else in bytes.  All
   queued events are drained.  Returns 0 if `buf` filled up first. */
// @10008920
int __cdecl GetEvents(BYTE *scb, BYTE *buf, DWORD size, int *count, int ms)
{
    DWORD used = 0, bytes, rec[3];
    int n = 0, ok = 1;
    OUTEV *e;

    (void)scb;                                    /* the flags come from g_err_scb */
    memset(buf, 0, size);
    synth_position(0);
    if (!g_out_queue)
        return 1;
    for (; (e = (OUTEV *)queue_peek(g_out_queue)); queue_pop(g_out_queue)) {
        bytes = ((e->time << 12) + (g_ticks_per_byte >> 1)) / g_ticks_per_byte;
        if (used >= size) {
            ok = 0;
            break;
        }
        if (e->type != 3 && e->type != 4 && e->type != 5)
            continue;
        rec[0] = rec[1] = rec[2] = 0;
        rec[0] = ms ? e->time : bytes;
        switch (e->type) {
        case 3:
            if (SCBF(g_err_scb, DWORD, SCB_FLAGS) & 1) {
                rec[1] = 101;
                rec[2] = e->value;
            }
            break;
        case 4:
            if (SCBF(g_err_scb, DWORD, SCB_FLAGS) & 2)
                rec[1] = 102;
            break;
        case 5:
            if (SCBF(g_err_scb, DWORD, SCB_FLAGS) & 4) {
                rec[1] = 103;
                rec[2] = e->value;
            }
            break;
        }
        if (rec[1]) {
            memcpy(buf, rec, 12);
            buf += 12;
            used += 12;
            n++;
        }
    }
    *count = n;
    return ok;
}

// @10008870
LONG __cdecl OpenBackend(BYTE *scb, char *phon)
{
    LONG r;
    if (SCBF(scb, int, 0x3b0))
        return -133;                              /* backend already open */
    if (!SCBF(scb, int, 0x15c))
        return -110;
    SCBF(scb, char *, 0x258) = phon;
    g_scb = scb;
    r = backend_open(SCBF(scb, char *, 0x258), SCBF(scb, int, 0), SCBF(scb, int, 4));
    if (r == 0)
        SCBF(scb, int, 0x3b0) = 1;
    return r;
}

// @100088d0
int __cdecl CloseBackend(BYTE *scb)
{
    g_scb = scb;
    SCBF(scb, int, 0x3b0) = 0;
    backend_close(&SCBF(scb, int, 0), &SCBF(scb, int, 4));
    return 0;
}

// @100088f0
LONG __cdecl GetPCMdata(BYTE *scb, BYTE *buf, LONG size)
{
    g_scb = scb;
    return synth_render(SCBF(scb, DWORD, SCB_FLAGS), buf, (WORD)size);
}
