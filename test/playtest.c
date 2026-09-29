/* Playback oracle for the FBVTV32 decompilation.

   Speaks through the engine's own waveOut threads (SpeakPhonetics, Say,
   pause/resume/abort, mouth handshake) with winmm's waveOut* functions
   replaced by a fake device, patched into the engine DLL's import table.
   The fake device "plays" each buffer in a quarter of its real
   duration and timeGetTime runs four times fast to match.  Only
   timing-independent results are printed: the formats, the buffers written
   (count + hash, after volume scaling), the volume calls, word and bookmark
   notifications, the completion message and the final status.

     playtest [--dialogs] ENGINE.DLL > digest.txt */
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <string.h>

typedef void *SCB;
#define DISABLE_ERR_DISPLAY 8
#define SPEED 4

typedef SCB   (WINAPI *OpenSpeech_t)(HWND, WORD, LPSTR);
typedef int   (WINAPI *CloseSpeech_t)(SCB);
typedef LPSTR (WINAPI *TextToPhonetics_t)(SCB, LPSTR, WORD);
typedef int   (WINAPI *FreePhoneticsBuffer_t)(LPSTR);
typedef int   (WINAPI *SetSpeechParameter_t)(SCB, WORD, LONG);
typedef int   (WINAPI *SpeakPhonetics_t)(SCB, LPSTR);
typedef int   (WINAPI *Say_t)(SCB, LPSTR);
typedef int   (WINAPI *Ctl_t)(SCB);

#define API(name, t) static t name;
API(OpenSpeech, OpenSpeech_t) API(CloseSpeech, CloseSpeech_t) API(TextToPhonetics, TextToPhonetics_t)
API(FreePhoneticsBuffer, FreePhoneticsBuffer_t) API(SetSpeechParameter, SetSpeechParameter_t)
API(SpeakPhonetics, SpeakPhonetics_t) API(Say, Say_t) API(PauseSpeech, Ctl_t) API(ResumeSpeech, Ctl_t)
API(AbortPhrase, Ctl_t) API(MouthRedrawComplete, Ctl_t) API(SpeechStatus, Ctl_t) API(ResetSpeech, Ctl_t)
typedef int   (WINAPI *Dlg_t)(SCB, HWND);
typedef int   (WINAPI *GetSpeechParameter_t)(SCB, WORD, LONG *);
API(SpeechParameterDlg, Dlg_t) API(SpeechParameterDlgEx, Dlg_t) API(GetSpeechParameter, GetSpeechParameter_t)

static unsigned long long fnv(const void *p, size_t n, unsigned long long h)
{
    const unsigned char *b = p;
    while (n--) h = (h ^ *b++) * 0x100000001b3ULL;
    return h;
}

static char *W(const char *s)
{
    static char pool[8][4096];
    static int next;
    char *d = pool[next++ & 7];
    lstrcpynA(d, s, sizeof pool[0]);
    return d;
}

/* ---- the fake device ---- */

static struct {
    CRITICAL_SECTION cs;
    HANDLE wake, thread;
    WAVEHDR *q[64];
    int n;                    /* queued buffers */
    int open, paused, hwvol;
    DWORD bps;
    void (CALLBACK *cb)(HWAVEOUT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR);
    DWORD_PTR inst;
    /* results */
    int writes, resets, pauses, restarts, busy_close;
    unsigned long long hash;
    char log[4096];
} dev;

static DWORD (WINAPI *real_timeGetTime)(void);
static DWORD t0;

static void dlog(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    EnterCriticalSection(&dev.cs);
    size_t l = strlen(dev.log);
    if (l < sizeof dev.log - 100) vsnprintf(dev.log + l, sizeof dev.log - l, fmt, ap);
    LeaveCriticalSection(&dev.cs);
    va_end(ap);
}

#define HWO ((HWAVEOUT)(UINT_PTR)0x4242)

static void done(WAVEHDR *h)
{
    h->dwFlags = (h->dwFlags & ~WHDR_INQUEUE) | WHDR_DONE;
    dev.cb(HWO, WOM_DONE, dev.inst, (DWORD_PTR)h, 0);
}

static DWORD WINAPI dev_thread(void *p)
{
    (void)p;
    for (;;) {
        WaitForSingleObject(dev.wake, 5);
        EnterCriticalSection(&dev.cs);
        if (!dev.open) { LeaveCriticalSection(&dev.cs); return 0; }
        WAVEHDR *h = !dev.paused && dev.n ? dev.q[0] : NULL;
        LeaveCriticalSection(&dev.cs);
        if (!h) continue;
        Sleep(h->dwBufferLength * 1000 / dev.bps / SPEED);
        EnterCriticalSection(&dev.cs);
        if (dev.n && dev.q[0] == h && !dev.paused) {
            memmove(dev.q, dev.q + 1, --dev.n * sizeof dev.q[0]);
            LeaveCriticalSection(&dev.cs);
            done(h);
        } else
            LeaveCriticalSection(&dev.cs);
    }
}

static UINT WINAPI f_GetNumDevs(void) { return 1; }

static MMRESULT WINAPI f_Open(LPHWAVEOUT ph, UINT id, LPCWAVEFORMATEX wf, DWORD_PTR cb, DWORD_PTR inst, DWORD fl)
{
    dlog("open dev %d fmt %u ch %u rate %lu avg %lu align %u bits %u flags %lx\n", (int)id, wf->wFormatTag,
         wf->nChannels, wf->nSamplesPerSec, wf->nAvgBytesPerSec, wf->nBlockAlign, wf->wBitsPerSample, fl);
    dev.cb = (void *)cb;
    dev.inst = inst;
    dev.bps = wf->nAvgBytesPerSec;
    dev.n = 0;
    dev.paused = 0;
    dev.open = 1;
    *ph = HWO;
    dev.thread = CreateThread(NULL, 0, dev_thread, NULL, 0, NULL);
    dev.cb(HWO, WOM_OPEN, inst, 0, 0);
    return 0;
}

static MMRESULT WINAPI f_Close(HWAVEOUT h)
{
    if (h != HWO || !dev.open) return MMSYSERR_INVALHANDLE;
    EnterCriticalSection(&dev.cs);
    if (dev.n) { dev.busy_close++; LeaveCriticalSection(&dev.cs); return WAVERR_STILLPLAYING; }
    dev.open = 0;
    LeaveCriticalSection(&dev.cs);
    SetEvent(dev.wake);
    WaitForSingleObject(dev.thread, INFINITE);
    CloseHandle(dev.thread);
    dev.cb(HWO, WOM_CLOSE, dev.inst, 0, 0);
    return 0;
}

static MMRESULT WINAPI f_GetID(HWAVEOUT h, LPUINT id) { (void)h; *id = 0; return 0; }

static MMRESULT WINAPI f_GetDevCaps(UINT_PTR id, LPWAVEOUTCAPSA c, UINT n)
{
    (void)id;
    memset(c, 0, n);
    lstrcpyA(c->szPname, "fake");
    c->dwFormats = WAVE_FORMAT_4M16 | WAVE_FORMAT_1M08;
    c->wChannels = 2;
    c->dwSupport = dev.hwvol ? WAVECAPS_VOLUME | WAVECAPS_LRVOLUME : 0;
    return 0;
}

static MMRESULT WINAPI f_Prepare(HWAVEOUT h, LPWAVEHDR w, UINT n) { (void)h; (void)n; w->dwFlags |= WHDR_PREPARED; return 0; }

static MMRESULT WINAPI f_Unprepare(HWAVEOUT h, LPWAVEHDR w, UINT n)
{
    (void)h; (void)n;
    if (w->dwFlags & WHDR_INQUEUE) return WAVERR_STILLPLAYING;
    w->dwFlags &= ~WHDR_PREPARED;
    return 0;
}

static MMRESULT WINAPI f_Write(HWAVEOUT h, LPWAVEHDR w, UINT n)
{
    (void)n;
    if (h != HWO) return MMSYSERR_INVALHANDLE;
    if (!(w->dwFlags & WHDR_PREPARED)) return WAVERR_UNPREPARED;
    EnterCriticalSection(&dev.cs);
    dev.writes++;
    dev.hash = fnv(&w->dwBufferLength, 4, fnv(w->lpData, w->dwBufferLength, dev.hash));
    w->dwFlags = (w->dwFlags & ~WHDR_DONE) | WHDR_INQUEUE;
    dev.q[dev.n++] = w;
    LeaveCriticalSection(&dev.cs);
    SetEvent(dev.wake);
    return 0;
}

static MMRESULT WINAPI f_Pause(HWAVEOUT h) { (void)h; dev.paused = 1; dev.pauses++; return 0; }
static MMRESULT WINAPI f_Restart(HWAVEOUT h) { (void)h; dev.paused = 0; dev.restarts++; SetEvent(dev.wake); return 0; }

static MMRESULT WINAPI f_Reset(HWAVEOUT h)
{
    (void)h;
    WAVEHDR *q[64];
    EnterCriticalSection(&dev.cs);
    int n = dev.n;
    memcpy(q, dev.q, sizeof q);
    dev.n = 0;
    dev.resets++;
    LeaveCriticalSection(&dev.cs);
    for (int i = 0; i < n; i++) done(q[i]);
    return 0;
}

static MMRESULT WINAPI f_GetVolume(HWAVEOUT h, LPDWORD v) { (void)h; *v = 0x87654321; dlog("getvolume\n"); return 0; }
static MMRESULT WINAPI f_SetVolume(HWAVEOUT h, DWORD v) { (void)h; dlog("setvolume %08lx\n", v); return 0; }
static DWORD WINAPI f_timeGetTime(void) { return t0 + (real_timeGetTime() - t0) * SPEED; }

/* point every import of `real` in module m at `fake` */
static int patch_iat(HMODULE m, void *real, void *fake)
{
    BYTE *b = (BYTE *)m;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(b + ((IMAGE_DOS_HEADER *)b)->e_lfanew);
    IMAGE_DATA_DIRECTORY *d = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    int n = 0;
    if (!d->VirtualAddress) return 0;
    for (IMAGE_IMPORT_DESCRIPTOR *im = (void *)(b + d->VirtualAddress); im->Name; im++)
        for (void **t = (void **)(b + im->FirstThunk); *t; t++)
            if (*t == real) {
                DWORD old;
                VirtualProtect(t, sizeof *t, PAGE_READWRITE, &old);
                *t = fake;
                VirtualProtect(t, sizeof *t, old, &old);
                n++;
            }
    return n;
}

static void fake_winmm(HMODULE engine)
{
    static const struct { const char *name; void *fake; } f[] = {
        {"waveOutGetNumDevs", f_GetNumDevs}, {"waveOutOpen", f_Open}, {"waveOutClose", f_Close},
        {"waveOutGetID", f_GetID}, {"waveOutGetDevCapsA", f_GetDevCaps},
        {"waveOutPrepareHeader", f_Prepare}, {"waveOutUnprepareHeader", f_Unprepare},
        {"waveOutWrite", f_Write}, {"waveOutPause", f_Pause}, {"waveOutRestart", f_Restart},
        {"waveOutReset", f_Reset}, {"waveOutGetVolume", f_GetVolume}, {"waveOutSetVolume", f_SetVolume},
        {"timeGetTime", f_timeGetTime},
    };
    HMODULE mm = LoadLibraryA("winmm.dll");
    real_timeGetTime = (void *)GetProcAddress(mm, "timeGetTime");
    t0 = real_timeGetTime();
    for (unsigned i = 0; i < sizeof f / sizeof f[0]; i++) {
        void *real = (void *)GetProcAddress(mm, f[i].name);
        int n = patch_iat(engine, real, f[i].fake);
        if (!n) fprintf(stderr, "note: %s not imported\n", f[i].name);
    }
}

/* ---- notifications ---- */

enum { M_DONE = WM_APP + 1, M_MOUTH, M_WORD, M_MARK };
static HWND win;

static void set_notify(SCB scb)
{
    static const LONG p[][2] = {
        {5, M_DONE}, {6, 101}, {9, M_MOUTH}, {10, 102}, {12, M_WORD}, {13, 103}, {14, 0x1234},
        {16, M_MARK}, {17, 104},
    };
    /* windows: 4 completion, 8 mouth, 11 word, 15 bookmark */
    SetSpeechParameter(scb, 4, (LONG)win);
    SetSpeechParameter(scb, 8, (LONG)win);
    SetSpeechParameter(scb, 11, (LONG)win);
    SetSpeechParameter(scb, 15, (LONG)win);
    for (unsigned i = 0; i < sizeof p / sizeof p[0]; i++) SetSpeechParameter(scb, (WORD)p[i][0], p[i][1]);
}

typedef struct {
    int done, words, marks, mouths;
    char marklist[256];
    WPARAM done_wp;
    LPARAM done_lp;
} RESULT;

/* pump our window's messages until the completion message (or timeout);
   `act(n)` is called with the number of words seen so far */
static void wait_done(SCB scb, RESULT *r, int timeout_ms, void (*act)(SCB, RESULT *))
{
    DWORD end = GetTickCount() + timeout_ms;
    MSG m;
    while (!r->done && GetTickCount() < end) {
        MsgWaitForMultipleObjects(0, NULL, FALSE, 20, QS_ALLINPUT);
        while (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) {
            switch (m.message) {
            case M_DONE:  r->done++; r->done_wp = m.wParam; r->done_lp = m.lParam; break;
            case M_MOUTH: r->mouths++; MouthRedrawComplete(scb); break;
            case M_WORD:  r->words++; if (m.wParam != 103 || m.lParam != 0x1234) r->words += 1000; break;
            case M_MARK: {
                size_t l = strlen(r->marklist);
                if (m.wParam != 104) r->marks += 1000;
                if (l < 200) sprintf(r->marklist + l, " %ld", (long)m.lParam);
                r->marks++;
                break;
            }
            default: DispatchMessageA(&m);
            }
            if (act) act(scb, r);
        }
    }
}

static void reset_dev(int hwvol)
{
    EnterCriticalSection(&dev.cs);
    dev.hwvol = hwvol;
    dev.writes = dev.resets = dev.pauses = dev.restarts = dev.busy_close = 0;
    dev.hash = 0xcbf29ce484222325ULL;
    dev.log[0] = 0;
    LeaveCriticalSection(&dev.cs);
}

static void report(const char *tag, SCB scb, RESULT *r, int full)
{
    Sleep(100);   /* let the threads finish */
    printf("%s:\n%s", tag, dev.log);
    if (full)
        printf("  writes %d hash %016llx pauses %d restarts %d resets %d\n", dev.writes, dev.hash,
               dev.pauses, dev.restarts, dev.resets);
    else
        printf("  wrote %s, reset %s\n", dev.writes ? "yes" : "no", dev.resets ? "yes" : "no");
    if (full)
        printf("  words %d marks %d [%s ] mouth %s\n", r->words, r->marks, r->marklist,
               r->mouths > 1 ? "many" : r->mouths ? "one" : "no");
    else   /* after an abort, how many more arrive depends on timing */
        printf("  words>=2 %s mouth %s\n", r->words >= 2 ? "yes" : "no", r->mouths ? "yes" : "no");
    printf("  done %d wp %u lp %s status %d\n", r->done, (unsigned)r->done_wp,
           r->done_lp == (LPARAM)scb ? "scb" : "?", SpeechStatus(scb));
}

static void speak(const char *font, const char *text, int volume, int hwvol)
{
    char tag[128];
    sprintf(tag, "speak %s vol %d hw %d", font, volume, hwvol);
    SCB scb = OpenSpeech(NULL, DISABLE_ERR_DISPLAY | 7, W(font));
    if (!scb) { printf("%s: open failed\n", tag); return; }
    set_notify(scb);
    SetSpeechParameter(scb, 1, volume);
    reset_dev(hwvol);
    LPSTR phon = text[0] == '=' ? W(text + 1) : TextToPhonetics(scb, W(text), 0);
    RESULT r = {0};
    int rc = SpeakPhonetics(scb, phon);
    wait_done(scb, &r, 60000, NULL);
    printf("  rc %d\n", rc);
    report(tag, scb, &r, 1);
    if (text[0] != '=') FreePhoneticsBuffer(phon);
    CloseSpeech(scb);
}

static void pause_act(SCB scb, RESULT *r)
{
    static int state;
    if (r->words == 0) state = 0;
    if (r->words >= 1 && state == 0) {
        state = 1;
        printf("  pause %d\n", PauseSpeech(scb));
        Sleep(400);
        printf("  paused dev %d\n", dev.paused);
        printf("  resume %d\n", ResumeSpeech(scb));
    }
}

static void abort_act(SCB scb, RESULT *r)
{
    static int state;
    if (r->words == 0) state = 0;
    if (r->words >= 2 && state == 0) {
        state = 1;
        printf("  abort %d\n", AbortPhrase(scb));
    }
}

static void control(const char *font, const char *text, const char *what)
{
    char tag[128];
    sprintf(tag, "%s %s", what, font);
    SCB scb = OpenSpeech(NULL, DISABLE_ERR_DISPLAY | 7, W(font));
    if (!scb) { printf("%s: open failed\n", tag); return; }
    set_notify(scb);
    reset_dev(0);
    printf("%s (idle): pause %d resume %d\n", tag, PauseSpeech(scb), ResumeSpeech(scb));
    LPSTR phon = TextToPhonetics(scb, W(text), 0);
    RESULT r = {0};
    printf("  rc %d\n", SpeakPhonetics(scb, phon));
    int ab = !strcmp(what, "abort");
    wait_done(scb, &r, 60000, ab ? abort_act : pause_act);
    report(tag, scb, &r, !ab);
    FreePhoneticsBuffer(phon);
    CloseSpeech(scb);
}

static void say(const char *font, const char *text)
{
    SCB scb = OpenSpeech(NULL, DISABLE_ERR_DISPLAY | 7, W(font));
    if (!scb) { printf("say %s: open failed\n", font); return; }
    set_notify(scb);
    reset_dev(0);
    RESULT r = {0};
    int rc = Say(scb, W(text));
    printf("say %s rc %d\n", font, rc);
    wait_done(scb, &r, 2000, NULL);   /* Say consumed the completions */
    report("say", scb, &r, 1);
    CloseSpeech(scb);
}

/* ---- the settings dialogs, driven from a thread timer inside their modal loop ---- */

static const char *dlg_script;   /* one letter per step */

static BOOL CALLBACK find_dlg(HWND h, LPARAM lp)
{
    char cls[32];
    GetClassNameA(h, cls, sizeof cls);
    if (!strcmp(cls, "#32770")) { *(HWND *)lp = h; return FALSE; }
    return TRUE;
}

static void dlg_state(HWND d, const char *tag)
{
    char text[256] = "";
    int n = (int)SendDlgItemMessageA(d, 0x3ec, CB_GETCOUNT, 0, 0);
    int sel = (int)SendDlgItemMessageA(d, 0x3ec, CB_GETCURSEL, 0, 0);
    if (sel >= 0) SendDlgItemMessageA(d, 0x3ec, CB_GETLBTEXT, sel, (LPARAM)text);
    int lo, hi;
    GetScrollRange(GetDlgItem(d, 0x3e9), SB_CTL, &lo, &hi);
    printf("  %s: fonts %d sel %d '%s' pitch %d speed %d volume %d [%d..%d] enabled %d default %u\n", tag, n, sel,
           text, GetScrollPos(GetDlgItem(d, 0x3eb), SB_CTL), GetScrollPos(GetDlgItem(d, 0x3ea), SB_CTL),
           GetScrollPos(GetDlgItem(d, 0x3e9), SB_CTL), lo, hi, IsWindowEnabled(GetDlgItem(d, 0x3e9)),
           IsDlgButtonChecked(d, 0x3e8));
}

static void scroll(HWND d, int id, int code, int pos)
{
    SendMessageA(d, WM_HSCROLL, MAKEWPARAM(code, pos), (LPARAM)GetDlgItem(d, id));
}

static void CALLBACK dlg_timer(HWND h, UINT m, UINT_PTR id, DWORD t)
{
    (void)h; (void)m; (void)t;
    HWND d = NULL;
    EnumThreadWindows(GetCurrentThreadId(), find_dlg, (LPARAM)&d);
    if (!d) return;
    KillTimer(NULL, id);
    dlg_state(d, "init");
    for (const char *p = dlg_script; *p; p++) {
        switch (*p) {
        case 'a': scroll(d, 0x3eb, SB_LINERIGHT, 0); break;
        case 'b': scroll(d, 0x3ea, SB_PAGELEFT, 0); break;
        case 'c': scroll(d, 0x3eb, SB_LEFT, 0); break;
        case 'd': scroll(d, 0x3ea, SB_THUMBTRACK, 4); break;
        case 'e': scroll(d, 0x3e9, SB_RIGHT, 0); break;
        case 'f': scroll(d, 0x3e9, SB_LINERIGHT, 0); break;
        case 'g': scroll(d, 0x3eb, SB_PAGERIGHT, 0); break;
        case 'h': scroll(d, 0x3ea, SB_LINELEFT, 0); break;
        case 'i': scroll(d, 0x3ea, SB_ENDSCROLL, 0); break;
        case 'x': SendMessageA(d, WM_COMMAND, 0x3e8, 0); break;
        case '3': case '7': case '0':
            SendDlgItemMessageA(d, 0x3ec, CB_SETCURSEL, *p - '0', 0); break;
        case 'O': PostMessageA(d, WM_COMMAND, IDOK, 0); break;
        case 'C': PostMessageA(d, WM_COMMAND, IDCANCEL, 0); break;
        case 'U': SendMessageA(d, WM_COMMAND, 0x4d2, 0); break;   /* some other control */
        }
        char tag[4] = {*p, 0};
        if (*p != 'O' && *p != 'C') dlg_state(d, tag);
    }
}

static void dialog(int ex, const char *font, LONG pitch, LONG speed, LONG vol, const char *script)
{
    SCB scb = OpenSpeech(NULL, DISABLE_ERR_DISPLAY, W(font));
    if (!scb) { printf("dialog %s: open failed\n", font); return; }
    SetSpeechParameter(scb, 2, pitch);
    SetSpeechParameter(scb, 3, speed);
    SetSpeechParameter(scb, 1, vol);
    printf("dialog%s %s %ld %ld %ld script %s\n", ex ? "Ex" : "", font, pitch, speed, vol, script);
    dlg_script = script;
    SetTimer(NULL, 0, 30, dlg_timer);
    HWND parent = CreateWindowA("playtest", "parent", WS_OVERLAPPED, 0, 0, 400, 300, NULL, NULL,
                                GetModuleHandleA(NULL), NULL);
    int r = (ex ? SpeechParameterDlgEx : SpeechParameterDlg)(scb, parent);
    LONG p = 0, s = 0, v = 0;
    GetSpeechParameter(scb, 2, &p);
    GetSpeechParameter(scb, 3, &s);
    GetSpeechParameter(scb, 1, &v);
    printf("  -> %d pitch %ld speed %ld volume %ld status %d font %s\n", r, p, s, v, SpeechStatus(scb),
           strrchr((char *)scb + 0xdc, '\\') ? strrchr((char *)scb + 0xdc, '\\') + 1 : (char *)scb + 0xdc);
    DestroyWindow(parent);
    CloseSpeech(scb);
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcA(h, m, w, l); }

#define GETP(name, t) name = (t)GetProcAddress(dll, #name); \
    if (!name) { fprintf(stderr, "missing " #name "\n"); return 2; }

int main(int argc, char **argv)
{
    int dialogs_only = 0, a = 1;
    for (; a < argc && argv[a][0] == '-'; a++)
        if (!strcmp(argv[a], "--dialogs")) dialogs_only = 1;
    if (a >= argc) { fprintf(stderr, "usage: playtest [--dialogs] ENGINE.DLL\n"); return 2; }
    setvbuf(stdout, NULL, _IONBF, 0);
    InitializeCriticalSection(&dev.cs);
    dev.wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    HMODULE dll = LoadLibraryA(argv[a]);
    if (!dll) { fprintf(stderr, "LoadLibrary %s failed %lu\n", argv[a], GetLastError()); return 2; }
    fake_winmm(dll);
    GETP(OpenSpeech, OpenSpeech_t) GETP(CloseSpeech, CloseSpeech_t) GETP(TextToPhonetics, TextToPhonetics_t)
    GETP(FreePhoneticsBuffer, FreePhoneticsBuffer_t) GETP(SetSpeechParameter, SetSpeechParameter_t)
    GETP(SpeakPhonetics, SpeakPhonetics_t) GETP(Say, Say_t) GETP(PauseSpeech, Ctl_t)
    GETP(ResumeSpeech, Ctl_t) GETP(AbortPhrase, Ctl_t) GETP(MouthRedrawComplete, Ctl_t)
    GETP(SpeechStatus, Ctl_t) GETP(ResetSpeech, Ctl_t)
    GETP(SpeechParameterDlg, Dlg_t) GETP(SpeechParameterDlgEx, Dlg_t)
    GETP(GetSpeechParameter, GetSpeechParameter_t)

    WNDCLASSA wc = {0};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "playtest";
    RegisterClassA(&wc);
    win = CreateWindowA("playtest", "", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);

    if (!dialogs_only) {
    const char *hello = "Hello, this is a test. | The quick brown fox | jumps over the lazy dog.";
    speak("ESNB1K8", hello, 5, 1);
    speak("ESNB1K8", hello, 3, 0);
    speak("ESNB1K8", hello, 7, 0);
    speak("ESNB2K6D", hello, 2, 0);
    speak("ESNB2K6D", hello, 9, 1);
    speak("SBAITSO", "=h\\-El\\'o \\| w\\'Rld \\D200M \\^ \\| \\V4 b\\'ay \\|", 5, 0);
    speak("SBAITSO", "=h\\-El\\'o \\V2 w\\'Rld \\D200M \\V8 b\\'ay \\V12 b\\'ay", 5, 1);
    control("ESNB1K8", "One two three four five six seven eight nine ten.", "pause");
    control("ESNB1K8", "One two three four five six seven eight nine ten eleven twelve.", "abort");
    say("XEN11K8", "First sentence here. And a second one! A third?");
    }
    dialog(0, "ESNB1K8", 3, 7, -1, "abcdxefgUhi7O");
    dialog(0, "ESNB1K8", 1, 1, 4, "xxgC");
    dialog(0, "ESNB1K8", 5, 5, 6, "b3O");
    dialog(1, "XEN11K8", 2, 8, -1, "abcdxefgUhiO");
    dialog(1, "XEN11K8", 0, 9, 9, "xhC");
    return 0;
}
