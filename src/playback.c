/* Playback through waveOut (FBVTV32.DLL 0x1000b4e0-0x1000c6d1).

   SpeakPhonetics starts play_thread, which opens the device, starts the
   event pump thread (pump_thread) and keeps four WAVEHDRs filled from
   synth_render.  The pump thread replays the synthesizer's output events
   (g_out_queue: mouth shapes, words, bookmarks, volume, end) against
   timeGetTime, rescheduling itself with one-shot multimedia timers.  Both
   threads take control messages (g_speech_msg, code in wParam):
   0x700 abort, 0x701 pause, 0x702 resume, 0x703 reset, 0x705 mouth redraw
   done, 0x708 close, 0x709 timer tick, 0x64 end of speech. */
#include <stdio.h>
#include "../include/fbv.h"

/* A thread error: stored as the SCB status and, unless the SCB disables
   error display, shown in a message box. */
// @1000b5e0
void __cdecl play_error(BYTE *scb, int code)
{
    const SPEECHHDR *hdr;
    const char *msg;

    SCBF(scb, int, 0x4c) = code;
    if (SCBF(scb, DWORD, SCB_FLAGS) & 8)
        return;
    switch (code) {
    case -130: msg = "Termination of Event Thread is not successful."; break;
    case -129: msg = "timeGetDevCaps fails"; break;
    case -124: msg = "waveOutWrite error."; break;
    case -123: msg = "waveOutOpen error."; break;
    case -122: msg = "waveOut device is busy."; break;
    case -121: msg = "Invalid waveOut Device."; break;
    case -118: msg = "No waveOut devices available."; break;
    case -117:
        hdr = SCBF(scb, SPEECHHDR *, SCB_HDR);
        sprintf(g_assert_buf, "Cannot support %d Hz, %d-bit audio.", (int)hdr->rate, (int)hdr->bits);
        goto show;
    case -101: msg = "Out of memory."; break;
    case 5:    msg = "waveOutwrite error: invalid handle"; break;
    case 8:    msg = "waveOut Volume routine not supported by the device"; break;
    case 33:   msg = "waveOut still playing"; break;
    case 34:   msg = "waveOutwrite error: buffer unprepared"; break;
    default:   msg = "Unexpected error."; break;
    }
    lstrcpyA(g_assert_buf, msg);
show:
    MessageBoxA(GetFocus(), g_assert_buf, "ProVoice for Win32 Speech Threads", 0x1030);
}

/* One-shot timer: forwards the code at *user to the pump thread (0x64 goes
   to the message thread instead). */
// @1000b4e0
void __stdcall timer_proc(UINT id, UINT msg, DWORD_PTR user, DWORD_PTR dw1, DWORD_PTR dw2)
{
    DWORD *p = (DWORD *)user;

    (void)id; (void)msg; (void)dw1; (void)dw2;
    switch (p[0]) {
    case 0x709: case 0x701: case 0x702: case 0x708: case 0x700:
        PostThreadMessageA(g_pump_tid, g_speech_msg, p[0], 0);
        break;
    case 0x64:
        PostThreadMessageA(g_msg_thread_id, g_speech_msg, 0x64, p[3]);
        break;
    }
    g_timer_id = 0;
}

/* Timer resolution: `res` ms clamped to what the system supports. */
// @1000b580
void __cdecl timer_init(UINT res)
{
    TIMECAPS tc;
    UINT r;

    if (timeGetDevCaps(&tc, sizeof tc)) {
        play_error(g_scb, -129);
        return;
    }
    r = tc.wPeriodMin > res ? tc.wPeriodMin : res;
    if (r >= tc.wPeriodMax)
        r = tc.wPeriodMax;
    g_timer_res = r;
    timeBeginPeriod(r);
}

// @1000b7a0
void __cdecl timer_done(void)
{
    timeEndPeriod(g_timer_res);
}

// @1000b7b0
void __cdecl timer_set(UINT ms, DWORD code)
{
    g_timer_code = code;
    g_timer_id = timeSetEvent(ms, g_timer_res, (LPTIMECALLBACK)timer_proc,
                              (DWORD_PTR)&g_timer_code, TIME_ONESHOT);
}

/* Stop the synthesizer, restore the volume, free the buffers and close the
   device (retrying while it still plays). */
// @1000b7e0
void __cdecl wo_close(void)
{
    WAVEHDR **h;
    MMRESULT r;

    if (!g_scb)
        return;
    backend_close(&SCBF(g_scb, int, 0), &SCBF(g_scb, int, 4));
    SCBF(g_scb, int, 0x3b0) = 0;
    if (g_hwo) {
        if (g_wo_caps.dwSupport & WAVECAPS_VOLUME)
            waveOutSetVolume((HWAVEOUT)(UINT_PTR)g_wo_id, g_wo_old_volume);
        for (h = g_wavehdr; h < g_wavehdr + 4; h++) {
            if (!*h)
                continue;
            for (;;) {
                r = waveOutUnprepareHeader(g_hwo, *h, sizeof(WAVEHDR));
                if (r == MMSYSERR_INVALHANDLE)
                    play_error(g_scb, 5);
                if (r != WAVERR_STILLPLAYING)
                    break;
                Sleep(50);
            }
            if ((*h)->lpData)
                mem_free((*h)->lpData);
            mem_free(*h);                         /* (the pointers are left behind) */
        }
    }
    for (;;) {
        r = waveOutClose(g_hwo);
        if (r == MMSYSERR_INVALHANDLE)
            play_error(g_scb, -121);
        if (r != WAVERR_STILLPLAYING)
            break;
        Sleep(50);
    }
}

/* waveOut callback: a finished buffer wakes the play thread to refill it. */
// @1000b8f0
void __stdcall wo_callback(HWAVEOUT hwo, UINT msg, DWORD_PTR inst, DWORD_PTR p1, DWORD_PTR p2)
{
    (void)hwo; (void)inst; (void)p1; (void)p2;
    switch (msg) {
    case WOM_OPEN:
        g_wo_state = 3;
        break;
    case WOM_CLOSE:
        g_wo_state = 2;
        break;
    case WOM_DONE:
        g_wo_state = 0;
        PostThreadMessageA(g_play_tid, g_speech_msg, 0, 0);
        break;
    }
}

/* Wait for the voice's turn (a semaphore named per process), start the
   synthesizer and the event pump thread. */
// @1000b950
int __cdecl pump_start(BYTE *scb, DWORD param)
{
    DWORD *arg;
    unsigned long h;

    g_play_sem = OpenSemaphoreA(SEMAPHORE_ALL_ACCESS, TRUE, g_proc_name);
    if (!g_play_sem)
        g_play_sem = CreateSemaphoreA(NULL, 1, 1, g_proc_name);
    SCBF(scb, int, 0x4c) = 1;
    while (WaitForSingleObject(g_play_sem, INFINITE) == WAIT_TIMEOUT)
        Sleep(50);
    g_scb = scb;
    while (SCBF(scb, int, 0x3b0))
        Sleep(50);
    SCBF(scb, int, 0x3b0) = 1;
    backend_open(SCBF(scb, char *, 0x258), SCBF(scb, int, 0), SCBF(scb, int, 4));
    g_pump_param = param;
    arg = mem_alloc(8);
    arg[0] = (DWORD)&g_pump_param;
    g_pump_started = 0;
    h = FBV_BEGINTHREAD((void (__cdecl *)(void *))pump_thread, 0, arg);
    arg[1] = (DWORD)h;
    if (h == (unsigned long)-1) {
        report_error(scb, -132);
        mem_free(arg);
        return -132;
    }
    SuspendThread((HANDLE)h);
    SetThreadPriority((HANDLE)arg[1], THREAD_PRIORITY_TIME_CRITICAL);
    ResumeThread((HANDLE)arg[1]);
    return 0;
}

// @1000c210
DWORD __cdecl play_time(void)
{
    return timeGetTime();
}

static void set_wo_volume(void)
{
    WORD v = (WORD)(g_volume * 0x1999);
    waveOutSetVolume((HWAVEOUT)(UINT_PTR)g_wo_id, (DWORD)v << 16 | v);
}

/* Deliver the output events that are due; returns the ms until the next
   one (at least 20), for which a timer is set unless the end was posted. */
// @1000c220
int __cdecl pump_events(void)
{
    BYTE *scb;
    OUTEV *ev;
    DWORD now, wait, f;

    g_pump_state = 1;
    scb = g_scb;
    if (!scb || !g_out_queue)
        return 25;
    now = play_time() - g_c2c8;
    for (;;) {
        ev = (OUTEV *)queue_peek(g_out_queue);
        if (!ev) {
            wait = 250;
            break;
        }
        if (ev->time > now) {
            wait = ev->time - now;
            break;
        }
        switch (ev->type) {
        case 3:                                   /* mouth shape */
            SCBF(scb, BYTE, 0x268) = ((BYTE *)&ev->value)[0];
            SCBF(scb, BYTE, 0x269) = ((BYTE *)&ev->value)[1];
            SCBF(scb, BYTE, 0x26a) = ((BYTE *)&ev->value)[2];
            f = SCBF(scb, DWORD, 0x26c);
            if (f & 1) {                          /* the last one was drawn */
                f &= ~2u;
                SCBF(scb, DWORD, 0x26c) = f;
                f &= ~1u;
                SCBF(scb, DWORD, 0x26c) = f;
                PostMessageA(SCBF(scb, HWND, 0x20), SCBF(scb, UINT, 0x24), SCBF(scb, WPARAM, 0x28),
                             SCBF(scb, LPARAM, 0x268));
            } else
                SCBF(scb, DWORD, 0x26c) = f | 2;  /* pending */
            break;
        case 4:                                   /* word */
            PostMessageA(SCBF(scb, HWND, 0x2c), SCBF(scb, UINT, 0x30), SCBF(scb, WPARAM, 0x34),
                         SCBF(scb, LPARAM, 0x38));
            break;
        case 5:                                   /* bookmark */
            SCBF(scb, DWORD, 0x48) = ev->value;
            PostMessageA(SCBF(scb, HWND, 0x3c), SCBF(scb, UINT, 0x40), SCBF(scb, WPARAM, 0x44),
                         (LPARAM)ev->value);
            break;
        case 6:                                   /* volume */
            g_volume = (BYTE)ev->value;
            if (g_volume > 9)
                g_volume = 9;
            if (g_wo_caps.dwSupport & WAVECAPS_VOLUME) {
                if (g_volume < 0)
                    waveOutSetVolume((HWAVEOUT)(UINT_PTR)g_wo_id, g_wo_old_volume);
                else
                    set_wo_volume();
            }
            break;
        case 7:
            break;
        case 8:                                   /* end: wait for the renderer */
            if (!g_render_done) {
                g_pump_state = 2;
                ev->time += 25;
                queue_push(g_out_queue, ev);
            } else {
                PostThreadMessageA(g_pump_tid, g_speech_msg, 0x64, 0);
                g_end_posted = 1;
                g_pump_state = 3;
            }
            break;
        }
        queue_pop(g_out_queue);
    }
    if (wait < 20)
        wait = 20;
    if (!g_end_posted)
        timer_set(wait, 0x709);
    return (int)wait;
}

/* Queue one buffer, scaling it by the volume if the device cannot (8-bit
   through a lookup table, 16-bit by shifting down only). */
// @1000c440
int __cdecl wo_write(WAVEHDR *h)
{
    WORD i;

    if (g_volume != 5 && g_volume >= 0 && !(g_wo_caps.dwSupport & WAVECAPS_VOLUME)) {
        if (SCBF(g_scb, SPEECHHDR *, SCB_HDR)->bits == 8) {
            const BYTE *t = g_vol_tables[g_volume];
            BYTE *p = (BYTE *)h->lpData;
            for (i = 0; i < g_wo_buflen; i++, p++)
                *p = t[(signed char)*p];
        } else if (g_volume < 5) {
            short *p = (short *)h->lpData;
            int sh = 5 - g_volume;
            for (i = 0; i < g_wo_buflen; i += 2, p++)
                *p >>= sh;
        }
    }
    if (waveOutWrite(g_hwo, h, sizeof(WAVEHDR)))
        play_error(g_scb, -124);
    return 0;
}

/* The event pump thread. */
// @1000c520
void __cdecl pump_thread(void *argp)
{
    DWORD *arg = argp;
    DWORD tid;
    MSG m;

    g_pump_started = 1;
    g_pump_thread = (HANDLE)arg[1];
    g_pump_arg = arg;
    tid = GetCurrentThreadId();
    g_pump_tid = tid;
    g_c12c = tid;
    g_c14c = tid;
    g_play_completed = 1;
    for (;;) {
        while (!GetMessageA(&m, NULL, 0, 0))
            ;
        if (m.message != g_speech_msg)
            continue;
        switch ((WORD)m.wParam) {
        case 0x64:
            if (g_timer_id)
                timeKillEvent(g_timer_id);
            g_play_completed = 1;
            g_pump_state = 4;
            PostThreadMessageA(g_play_tid, g_speech_msg, 0x64, 0);
            goto out;
        case 0x708:
            g_play_completed = 0;
            goto out;
        case 0x700:
            g_play_completed = 1;
            goto out;
        case 0x702:
        case 0x709:
            if (g_wo_playing)
                pump_events();
            break;
        }
    }
out:
    if (g_timer_id)
        timeKillEvent(g_timer_id);
    timer_done();
    g_pump_running = 0;
    PostThreadMessageA(g_msg_thread_id, g_speech_msg, 0x70c, (LPARAM)arg);
    FBV_ENDTHREAD();
}

/* Fill (up to) one buffer and queue it; returns 0 at the end of speech. */
static int fill(WAVEHDR *h)
{
    if (!synth_render(SCBF(g_scb, DWORD, SCB_FLAGS), (BYTE *)h->lpData, g_wo_buflen))
        return 0;
    wo_write(h);
    return 1;
}

static void play_exit(BYTE *scb, DWORD *arg)
{
    g_speaking--;
    PostMessageA(SCBF(scb, HWND, 0x10), SCBF(scb, UINT, 0x14), SCBF(scb, WPARAM, 0x18), (LPARAM)scb);
    PostThreadMessageA(g_msg_thread_id, g_speech_msg, 0x70c, (LPARAM)arg);
    FBV_ENDTHREAD();
}

/* The playback thread (arg: {scb, own thread handle}, from play_start). */
// @1000ba80
void __cdecl play_thread(void *argp)
{
    DWORD *arg = argp;
    BYTE *scb = (BYTE *)arg[0];
    const SPEECHHDR *hdr;
    DWORD paused_at = 0, tid;
    WAVEFORMATEX wf;
    HWAVEOUT hwo;
    MMRESULT r;
    WAVEHDR *h;
    MSG m;
    int i, n;

    if (!waveOutGetNumDevs()) {
        play_error(scb, -118);
        play_exit(scb, arg);
    }
    hdr = SCBF(scb, SPEECHHDR *, SCB_HDR);
    wf.wFormatTag = 1;                            /* (cbSize is left unset) */
    wf.nChannels = 1;
    wf.nSamplesPerSec = hdr->rate;
    if (hdr->bits == 16) {
        wf.nAvgBytesPerSec = hdr->rate * 2;
        wf.nBlockAlign = 2;
    } else {
        wf.nAvgBytesPerSec = hdr->rate;
        wf.nBlockAlign = 1;
    }
    wf.wBitsPerSample = (WORD)hdr->bits;
    r = waveOutOpen(&hwo, SCBF(scb, UINT, 0xc), &wf, (DWORD_PTR)wo_callback, 0,
                    CALLBACK_FUNCTION);
    if (r) {
        play_error(scb, r == MMSYSERR_ALLOCATED ? -122 : r == MMSYSERR_BADDEVICEID ? -121
                      : r == MMSYSERR_NOMEM ? -101 : r == WAVERR_BADFORMAT ? -117 : -123);
        play_exit(scb, arg);
    }
    if (pump_start(scb, arg[1])) {
        waveOutClose(g_hwo);                      /* (the previous handle, not hwo) */
        ReleaseSemaphore(g_play_sem, 1, NULL);
        CloseHandle(g_play_sem);
        play_exit(scb, arg);
    }
    g_scb = scb;
    g_hwo = hwo;
    g_wo_playing = 1;
    g_render_eof = 0;
    g_play_arg = arg;
    g_wo_state = 4;
    g_end_posted = 0;
    timer_init(10);
    tid = GetCurrentThreadId();
    g_play_tid = tid;
    g_play_thread_id = tid;
    g_c144 = 0;
    g_c148 = tid;
    g_c128 = tid;
    g_wavehdr[0] = NULL;
    g_play_sem2 = g_play_sem;
    g_pump_running = 1;
    g_wavehdr[1] = g_wavehdr[2] = g_wavehdr[3] = NULL;
    waveOutGetID(g_hwo, &g_wo_id);
    waveOutGetDevCapsA(g_wo_id, &g_wo_caps, sizeof g_wo_caps);
    hdr = SCBF(g_scb, SPEECHHDR *, SCB_HDR);
    g_wo_buflen = (WORD)((hdr->bits >> 2) * (hdr->rate >> 2));   /* 1/16 s */
    if (g_wo_buflen < 0x2000)
        g_wo_buflen = 0x2000;
    for (i = 0; i < 4; i++) {
        h = g_wavehdr[i] = mem_alloc(sizeof(WAVEHDR));
        h->lpData = mem_alloc(g_wo_buflen);
        h->dwBufferLength = g_wo_buflen;
        h->dwFlags = 0;
        h->dwLoops = 0;
        waveOutPrepareHeader(g_hwo, h, sizeof(WAVEHDR));
    }
    g_volume = SCBF(scb, int, 8);
    if (g_volume > 9)
        g_volume = 9;
    if (g_wo_caps.dwSupport & WAVECAPS_VOLUME) {
        waveOutGetVolume((HWAVEOUT)(UINT_PTR)g_wo_id, &g_wo_old_volume);
        if (g_volume >= 0)
            set_wo_volume();
    }

    /* prime the four buffers while paused */
    n = 0;
    g_wo_next = 0;
    waveOutPause(g_hwo);
    while (n < 4 && synth_render(SCBF(scb, DWORD, SCB_FLAGS), (BYTE *)g_wavehdr[n]->lpData, g_wo_buflen))
        wo_write(g_wavehdr[n++]);
    g_wo_primed = n;
    g_wo_next = n >= 4 ? 0 : n;
    waveOutRestart(g_hwo);
    g_c2c8 = play_time();
    SCBF(g_scb, int, 0x268) = 0;
    SCBF(g_scb, DWORD, 0x26c) |= 1;
    SCBF(g_scb, DWORD, 0x26c) &= ~2u;
    SCBF(g_scb, int, 0x4c) = 2;
    g_pump_state = 0;
    while (!g_pump_started)
        Sleep(50);
    pump_events();

    for (;;) {
        if (!g_render_eof && !g_wo_state) {
            g_wo_state = 4;
            if (fill(g_wavehdr[g_wo_next])) {
                if (++g_wo_next >= 4)
                    g_wo_next = 0;
            } else
                g_render_eof = 1;
        }
        if (!GetMessageA(&m, NULL, 0, 0) || m.message != g_speech_msg)
            continue;
        switch ((WORD)m.wParam) {
        case 0x701:                               /* pause */
            r = waveOutPause(g_hwo);
            g_wo_playing = 0;
            paused_at = play_time();
            timer_set(1, 0x701);
            if (r == MMSYSERR_HANDLEBUSY)
                play_error(scb, -122);
            continue;
        case 0x703:                               /* reset: resumes if paused */
            if (!paused_at) {
                waveOutReset(g_hwo);
                g_wo_playing = 0;
                timer_set(1, 0x700);
                goto finish;
            }
            /* fall through */
        case 0x702:                               /* resume */
            waveOutRestart(g_hwo);
            g_wo_playing = 1;
            g_c2c8 += play_time() - paused_at;
            paused_at = 0;
            timer_set(1, 0x702);
            continue;
        case 0x700:                               /* abort */
        case 0x708:                               /* close */
            waveOutReset(g_hwo);
            g_wo_playing = 0;
            timer_set(1, (WORD)m.wParam);
            goto finish;
        case 0x705:                               /* mouth redraw complete */
            if (SCBF(scb, DWORD, 0x26c) & 2) {
                SCBF(scb, DWORD, 0x26c) &= ~1u;
                SCBF(scb, DWORD, 0x26c) &= ~2u;
                PostMessageA(SCBF(scb, HWND, 0x20), SCBF(scb, UINT, 0x24), SCBF(scb, WPARAM, 0x28),
                             SCBF(scb, LPARAM, 0x268));
            } else
                SCBF(scb, DWORD, 0x26c) |= 1;
            continue;
        case 0x64:                                /* end of speech */
            goto finish;
        }
    }
finish:
    wo_close();
    while (g_pump_running)
        Sleep(50);
    ReleaseSemaphore(g_play_sem2, 1, NULL);
    CloseHandle(g_play_sem2);
    g_speaking--;
    if (g_play_completed) {
        if (SCBF(scb, int, 0x4c) == 2)
            SCBF(scb, int, 0x4c) = 0;
        PostMessageA(SCBF(scb, HWND, 0x10), SCBF(scb, UINT, 0x14), SCBF(scb, WPARAM, 0x18), (LPARAM)scb);
    }
    PostThreadMessageA(g_msg_thread_id, g_speech_msg, 0x70c, (LPARAM)arg);
    FBV_ENDTHREAD();
}
