/* The speech settings dialogs (FBVTV32.DLL 0x10002870-0x100032d3,
   0x10003300-0x100036ef).  Dialog 0x65 (SpeechParameterDlg) has scrollbars
   for pitch (0x3eb), speed (0x3ea) and volume (0x3e9), a "default volume"
   check box (0x3e8) and a combo box of the installed fonts by their
   description (0x3ec, from the voices folder: src/voices.c); dialog 0x67
   (SpeechParameterDlgEx) lacks the font list and applies its values through
   SetSpeechParameter. */
#include <string.h>
#include "../include/fbv.h"

/* Centre `dlg` over its parent's client area, `dy` pixels lower. */
// @10002870
void __cdecl dlg_center(HWND dlg, int dy)
{
    RECT rw, rc;
    POINT pt;
    HWND parent;
    int w, h;

    GetWindowRect(dlg, &rw);
    parent = GetParent(dlg);
    GetClientRect(parent, &rc);
    w = rw.right - rw.left;
    h = rw.bottom - rw.top;
    pt.x = (rc.right - rc.left) / 2;
    pt.y = (rc.bottom - rc.top) / 2;
    ClientToScreen(parent, &pt);
    pt.x -= w / 2;
    pt.y -= h / 2;
    if (dy)
        pt.y += dy;
    MoveWindow(dlg, pt.x, pt.y, w, h, FALSE);
}

static void set_range(HWND dlg, int id, int lo, int hi)
{
    SetScrollRange(GetDlgItem(dlg, id), SB_CTL, lo, hi, TRUE);
}

static void set_pos(HWND dlg, int id, int pos)
{
    SetScrollPos(GetDlgItem(dlg, id), SB_CTL, pos, TRUE);
}

/* WM_INITDIALOG: the scrollbars from the SCB's pitch, speed and volume. */
static void init_scrollbars(HWND dlg)
{
    BYTE *scb;

    dlg_center(dlg, 20);
    scb = g_dlg_scb;
    g_dlg_pitch = SCBF(scb, int, 0);
    g_dlg_speed = SCBF(scb, int, 4);
    g_dlg_volume = SCBF(scb, int, 8);
    set_range(dlg, 0x3eb, 0, 9);
    set_range(dlg, 0x3ea, 0, 9);
    set_pos(dlg, 0x3eb, g_dlg_pitch);
    set_pos(dlg, 0x3ea, g_dlg_speed);
    if (g_dlg_volume == -1) {
        g_dlg_default_vol = 1;
        EnableWindow(GetDlgItem(dlg, 0x3e9), FALSE);
    } else {
        g_dlg_default_vol = 0;
        set_range(dlg, 0x3e9, 0, 9);
        set_pos(dlg, 0x3e9, g_dlg_volume);
        EnableWindow(GetDlgItem(dlg, 0x3e9), TRUE);
    }
    CheckDlgButton(dlg, 0x3e8, g_dlg_default_vol);
}

/* The "default volume" check box. */
static void toggle_default_vol(HWND dlg)
{
    if (!g_dlg_default_vol) {
        g_dlg_default_vol = 1;
        EnableWindow(GetDlgItem(dlg, 0x3e9), FALSE);
        set_range(dlg, 0x3e9, -1, -1);
        set_pos(dlg, 0x3e9, -1);
        g_dlg_volume = -1;
    } else {
        g_dlg_default_vol = 0;
        EnableWindow(GetDlgItem(dlg, 0x3e9), TRUE);
        g_dlg_volume = 5;
        set_range(dlg, 0x3e9, 0, 9);
        set_pos(dlg, 0x3e9, g_dlg_volume);
    }
}

/* WM_HSCROLL: move the scrollbar, then read all three back.  (Home and End
   are swapped: SB_LEFT goes to 9, SB_RIGHT to 0.) */
static void hscroll(HWND dlg, WPARAM wp, HWND bar)
{
    switch (LOWORD(wp)) {
    case SB_LINELEFT:      SetScrollPos(bar, SB_CTL, GetScrollPos(bar, SB_CTL) - 1, TRUE); break;
    case SB_LINERIGHT:     SetScrollPos(bar, SB_CTL, GetScrollPos(bar, SB_CTL) + 1, TRUE); break;
    case SB_PAGELEFT:      SetScrollPos(bar, SB_CTL, GetScrollPos(bar, SB_CTL) - 2, TRUE); break;
    case SB_PAGERIGHT:     SetScrollPos(bar, SB_CTL, GetScrollPos(bar, SB_CTL) + 2, TRUE); break;
    case SB_THUMBPOSITION:
    case SB_THUMBTRACK:    SetScrollPos(bar, SB_CTL, HIWORD(wp), TRUE); break;
    case SB_LEFT:          SetScrollPos(bar, SB_CTL, 9, TRUE); break;
    case SB_RIGHT:         SetScrollPos(bar, SB_CTL, 0, TRUE); break;
    }
    g_dlg_pitch = GetScrollPos(GetDlgItem(dlg, 0x3eb), SB_CTL);
    g_dlg_speed = GetScrollPos(GetDlgItem(dlg, 0x3ea), SB_CTL);
    if (!g_dlg_default_vol)
        g_dlg_volume = GetScrollPos(GetDlgItem(dlg, 0x3e9), SB_CTL);
    else
        g_dlg_volume = -1;
}

static void dlg_error(int code)
{
    if (!(SCBF(g_dlg_scb, DWORD, SCB_FLAGS) & 8))
        report_error(g_dlg_scb, code);
}

// @10002920
INT_PTR __stdcall dlg_params_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    char desc[512], name[MAX_PATH];
    BYTE *scb;
    int n, i, r;

    switch (msg) {
    case WM_INITDIALOG:
        init_scrollbars(dlg);
        n = voice_count();
        if (n < 0) {                              /* no voices folder */
            dlg_error(-125);
            EndDialog(dlg, 0);
            return TRUE;
        }
        for (i = 0; i < n; i++)
            if (voice_get(i, name, sizeof name, desc, sizeof desc))
                SendDlgItemMessageA(dlg, 0x3ec, CB_ADDSTRING, 0, (LPARAM)desc);
        /* the font chosen last time (by position, as the original) */
        if (voice_get((int)g_dlg_font, name, sizeof name, desc, sizeof desc))
            SendDlgItemMessageA(dlg, 0x3ec, CB_SELECTSTRING, (WPARAM)-1, (LPARAM)desc);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDOK:
            scb = g_dlg_scb;
            SCBF(scb, int, 0) = g_dlg_pitch;
            SCBF(scb, int, 4) = g_dlg_speed;
            SCBF(scb, int, 8) = g_dlg_volume;
            g_dlg_font = (WORD)SendDlgItemMessageA(dlg, 0x3ec, CB_GETCURSEL, 0, 0);
            if (voice_count() < 0) {
                dlg_error(-125);
                return FALSE;
            }
            if (!voice_get((int)g_dlg_font, name, sizeof name, desc, sizeof desc)) {
                dlg_error(-127);
                return FALSE;
            }
            SendDlgItemMessageA(dlg, 0x3ec, CB_SELECTSTRING, (WPARAM)-1, (LPARAM)desc);
            r = ChangeSpeech(g_dlg_scb, (WORD)SCBF(g_dlg_scb, DWORD, SCB_FLAGS), name);
            if (r == -116)
                dlg_error(-116);
            else if (r != 0 && r > -200)
                MessageBoxA(dlg, "The selected Speech Font is not installed!", "Speech Font Error",
                            MB_ICONEXCLAMATION);
            else if (r == -200)
                MessageBoxA(dlg, "Unable to load the User Dictionary!", "Speech Font Warning",
                            MB_ICONEXCLAMATION);
            EndDialog(dlg, 1);
            return TRUE;
        case IDCANCEL:
            EndDialog(dlg, 2);
            return TRUE;
        case 0x3e8:
            toggle_default_vol(dlg);
            return TRUE;
        }
        return TRUE;

    case WM_HSCROLL:
        hscroll(dlg, wp, (HWND)lp);
        return TRUE;
    }
    return FALSE;
}

// @10003300
INT_PTR __stdcall dlg_params_ex_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    BYTE *scb;

    switch (msg) {
    case WM_INITDIALOG:
        init_scrollbars(dlg);
        return TRUE;

    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDOK:
            scb = g_dlg_scb;
            SCBF(scb, int, 0) = g_dlg_pitch;
            SCBF(scb, int, 4) = g_dlg_speed;
            SCBF(scb, int, 8) = g_dlg_volume;
            SetSpeechParameter(g_dlg_scb, 2, g_dlg_pitch);
            SetSpeechParameter(g_dlg_scb, 3, g_dlg_speed);
            SetSpeechParameter(g_dlg_scb, 1, g_dlg_volume);
            EndDialog(dlg, 1);
            return TRUE;
        case IDCANCEL:
            EndDialog(dlg, 2);
            return TRUE;
        case 0x3e8:
            toggle_default_vol(dlg);
            return TRUE;
        }
        return TRUE;

    case WM_HSCROLL:
        hscroll(dlg, wp, (HWND)lp);
        return TRUE;
    }
    return FALSE;
}
