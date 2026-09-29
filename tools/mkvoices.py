"""Build a Voices folder for the registry-free FBVTV32.DLL.

The recompiled engine finds its speech fonts in a folder named Voices next
to FBVTV32.DLL (see src/voices.c) instead of the registry.  This
copies (or hard-links) a voice directory's fonts (the *.DLL files that have
a SPEECH_HDR resource) and dictionaries
(*.DIC) into such a folder and writes each font's settings, taken from the
.reg files that used to register it, into a sidecar <FONT>.INI:

    [SpeechFont]
    DefaultDictionary=FBVN_EN.DIC
    Description=US English Male #1 11kHz 8-Bit Font
    ModeInfo=United States, English, 11kHz-8Bit B, Male, Adult
    GUID={31A579F2-421E-11cf-8BBD-08000986E587}

(ModeInfo and GUID are not used by the engine; they are kept for SAPI
wrappers.)  Fonts without registry settings get no .INI: the engine then
uses the font's own dictionary name and description.

Usage:
  python mkvoices.py SOURCE_VOICE_DIR DEST_VOICES_DIR [--reg FILE.reg ...] [--link]
"""
import argparse
import os
import re
import shutil
import sys

KEYS = ('DefaultDictionary', 'Description', 'ModeInfo', 'GUID')


def is_font(path):
    """A speech font is a DLL with a SPEECH_HDR resource (256), the same test
    the engine's voices_scan makes; anything else (e.g. the engine) is skipped."""
    import ctypes
    k32 = ctypes.WinDLL('kernel32', use_last_error=True)
    k32.LoadLibraryExW.restype = ctypes.c_void_p
    k32.FindResourceW.argtypes = (ctypes.c_void_p, ctypes.c_void_p, ctypes.c_wchar_p)
    k32.FindResourceW.restype = ctypes.c_void_p
    k32.FreeLibrary.argtypes = (ctypes.c_void_p,)
    h = k32.LoadLibraryExW(os.path.abspath(path), None, 2)   # LOAD_LIBRARY_AS_DATAFILE
    if not h:
        return False
    try:
        return bool(k32.FindResourceW(h, ctypes.c_void_p(256), 'SPEECH_HDR'))
    finally:
        k32.FreeLibrary(h)


def read_reg(path):
    raw = open(path, 'rb').read()
    text = raw.decode('utf-16') if raw[:2] in (b'\xff\xfe', b'\xfe\xff') else raw.decode('cp1252')
    fonts, cur = {}, None
    for line in text.splitlines():
        line = line.strip()
        m = re.match(r'\[(.*)\]$', line)
        if m:
            k = m.group(1)
            m2 = re.search(r'\\FirstByte\\ProVoice\\SpeechFonts\\([^\\]+)$', k, re.I)
            cur = fonts.setdefault(m2.group(1).upper(), {}) if m2 else None
            continue
        m = re.match(r'"([^"]+)"="((?:[^"\\]|\\.)*)"$', line)
        if cur is not None and m and m.group(1) in KEYS:
            cur[m.group(1)] = re.sub(r'\\(.)', r'\1', m.group(2))
    return fonts


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('src')
    ap.add_argument('dest')
    ap.add_argument('--reg', action='append', default=[])
    ap.add_argument('--link', action='store_true', help='hard-link instead of copying')
    a = ap.parse_args()
    settings = {}
    for r in a.reg:
        for font, vals in read_reg(r).items():
            settings.setdefault(font, {}).update(vals)
    os.makedirs(a.dest, exist_ok=True)
    fonts = dicts = inis = 0
    for f in sorted(os.listdir(a.src)):
        base, ext = os.path.splitext(f)
        if ext.upper() not in ('.DLL', '.DIC'):
            continue
        src, dst = os.path.join(a.src, f), os.path.join(a.dest, f)
        if ext.upper() == '.DLL' and not is_font(src):
            continue
        if os.path.exists(dst):
            os.remove(dst)
        if a.link:
            os.link(src, dst)
        else:
            shutil.copy2(src, dst)
        if ext.upper() == '.DIC':
            dicts += 1
            continue
        fonts += 1
        vals = settings.get(base.upper())
        ini = os.path.join(a.dest, base + '.INI')
        if vals:
            with open(ini, 'w', encoding='cp1252', newline='\r\n') as out:
                out.write('[SpeechFont]\n')
                for k in KEYS:
                    if k in vals:
                        out.write(f'{k}={vals[k]}\n')
            inis += 1
        elif os.path.exists(ini):
            os.remove(ini)
    missing = sorted(set(settings) - {os.path.splitext(f)[0].upper() for f in os.listdir(a.dest)})
    print(f'{a.dest}: {fonts} fonts ({inis} with settings), {dicts} dictionaries')
    if missing:
        print('registered but not in the voice directory:', ' '.join(missing), file=sys.stderr)


if __name__ == '__main__':
    main()
