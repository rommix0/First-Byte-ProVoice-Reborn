/* Speech parameters (FBVTV32.DLL 0x10008410-0x10008810, 0x10008b40-0x10008e26).
   Parameter ids here run 1..21 (the PrimoVOX header's enum starts at 0):
   1 volume (SCB +8), 2 pitch (+0), 3 speed (+4), 4..18 the notification
   windows/messages (+0x10..+0x48), 19 font version (read-only),
   20 base pitch (+0x3b8), 21 wave device (+0xc).  22, the sentence pause,
   is an addition (not in the original). */
#include "../include/fbv.h"

static DWORD natural_pitch(BYTE *scb)
{
    const SPEECHHDR *hdr = SCBF(scb, SPEECHHDR *, SCB_HDR);
    return hdr->rate / hdr->f4;
}

// @10008410
int __stdcall SetSpeechParameter(BYTE *scb, WORD id, LONG v)
{
    switch (id) {
    case 1:
        if (v == -1) {
            SCBF(scb, LONG, 8) = -1;
            return 0;
        }
        if (v < 0 || v > 9)
            return -2;
        SCBF(scb, LONG, 8) = v;
        return 0;
    case 2:
    case 3:
        if (v < -5 || v > 15)
            return -2;
        SCBF(scb, LONG, id == 2 ? 0 : 4) = v;
        return 0;
    case 19:
        return -3;                                /* read-only */
    case 20:
        if ((LONG)(natural_pitch(scb) * 3) < v || v < 0)
            return -2;
        SCBF(scb, LONG, 0x3b8) = v;
        return 0;
    case 21:
        SCBF(scb, LONG, 0xc) = v;
        return 0;
    case 22:                                      /* added: see src/intonation.c */
        if (v < -1 || v > 10000)
            return -2;
        SCBF(scb, LONG, SCB_SENT_PAUSE) = v;
        return 0;
    default:
        if (id >= 4 && id <= 18) {
            SCBF(scb, LONG, 0x10 + 4 * (id - 4)) = v;
            return 0;
        }
        return -1;
    }
}

// @10008660
int __stdcall GetSpeechParameter(BYTE *scb, WORD id, LONG *v)
{
    switch (id) {
    case 1:  *v = SCBF(scb, LONG, 8); return 0;
    case 2:  *v = SCBF(scb, LONG, 0); return 0;
    case 3:  *v = SCBF(scb, LONG, 4); return 0;
    case 19: *v = (LONG)((DWORD)(WORD)SCBF(scb, int, 0x54) << 16 | (WORD)SCBF(scb, int, 0x50)); return 0;
    case 20: *v = SCBF(scb, LONG, 0x3b8); return 0;
    case 21: *v = SCBF(scb, LONG, 0xc); return 0;
    case 22: *v = SCBF(scb, LONG, SCB_SENT_PAUSE); return 0;
    default:
        if (id >= 4 && id <= 18) {
            *v = SCBF(scb, LONG, 0x10 + 4 * (id - 4));
            return 0;
        }
        *v = 0;
        return -1;
    }
}

/* Raw value -> 0..9 attribute.  type 2: pitch in Hz (20..192) around the
   voice's natural pitch; otherwise speed (0..288).  Returns 1, or 0 if out
   of range (the result is then untouched). */
// @10008b40
int __cdecl ConvertSpeechParam(BYTE *scb, WORD v, WORD type, WORD *out)
{
    int base, step, t, q;

    if (type == 2) {
        if (v < 0x14 || v > 0xc0)
            return 0;
        base = (int)natural_pitch(scb);
        if (base >= (int)v) {
            step = base / 6;
            if ((DWORD)v <= (DWORD)step) {
                *out = 0;
                return 1;
            }
            t = step * 5 - base + v;
            q = t / step;
            if (t % step)
                q++;
            *out = (WORD)q;
            return 1;
        }
        step = (0xc0 - base) / 5;
        t = step * 6 - base + v;
        *out = (WORD)(t / step);
        if (*out >= 9)
            *out = 9;
        return 1;
    }
    if (v > 0x120)
        return 0;
    if (v <= 0xb4) {
        if (v <= 0x1e) {
            *out = 0;
            return 1;
        }
        t = v - 0x1e;
        q = t / 30;
        if (t % 30)
            q++;
        *out = (WORD)q;
        return 1;
    }
    *out = (WORD)((v - 0x12) / 27);
    if (*out >= 9)
        *out = 9;
    return 1;
}

/* 0..9 attribute -> raw value.  type 1 volume, 2 pitch, 3 speed. */
// @10008ce0
int __cdecl ConvertToAttrib(BYTE *scb, WORD v, WORD type, WORD *out)
{
    WORD base;
    int nat;

    if (type == 2) {
        nat = (int)natural_pitch(scb);
        base = (WORD)nat;
        if (v <= 5)
            *out = (WORD)((WORD)(v - 5) * (WORD)(nat / 6) + base);
        else if (v <= 9)
            *out = (WORD)((WORD)(v - 5) * (WORD)((0xc0 - nat) / 5) + base);
        return 1;
    }
    if (type == 3) {
        if (v <= 5)
            *out = (WORD)((v + 1) * 30);
        else if (v <= 9)
            *out = (WORD)(v * 27 + 45);
        return 1;
    }
    if (type == 1) {
        if (v == 0)
            *out = 0;
        else if (v == 9)
            *out = 0xffff;
        else if (v <= 5)
            *out = (WORD)(v * 0x1555 + 0x1556);
        else if (v <= 9)
            *out = (WORD)((v << 13) - 0x2001);
        return 1;
    }
    return type;                                  /* (eax still held the type) */
}
