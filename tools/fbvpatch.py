"""Fix the admin-rights bug in FBVTV32.DLL (ProVoice 2.12 for Windows NT).

The engine opens HKLM\\Software\\FirstByte\\ProVoice\\SpeechFonts (and its
per-font subkeys) with KEY_ALL_ACCESS.  HKLM is writable only by
administrators, so for any other user RegOpenKeyExA fails, no font is found
and OpenSpeech reports E_SPEECH_FONT_NOT_LOADED (-112).

The engine never writes to the registry: its only ADVAPI32 imports are
RegOpenKeyExA, RegQueryValueExA, RegQueryInfoKeyA, RegEnumKeyA and
RegCloseKey.  So every open can ask for KEY_READ instead.  Each of the eight
RegOpenKeyExA calls passes the mask as an immediate push:

    68 3F 00 0F 00    push KEY_ALL_ACCESS (0xF003F)
 -> 68 19 00 02 00    push KEY_READ       (0x20019)

Same length, nothing else moves.  The PE checksum field is 0 in the original
and stays 0 (the loader does not check it for DLLs).

Usage:
  python fbvpatch.py ORIGINAL_FBVTV32.DLL PATCHED.DLL
"""
import sys

PUSH_ALL_ACCESS = bytes.fromhex('683f000f00')
PUSH_READ = bytes.fromhex('6819000200')
CALL_REGOPENKEYEXA = bytes.fromhex('ff15b0e20110')   # call [__imp_RegOpenKeyExA]
SITES = 8


def patch(d):
    calls, pushes = d.count(CALL_REGOPENKEYEXA), d.count(PUSH_ALL_ACCESS)
    if d.count(PUSH_READ) == SITES and pushes == 0:
        raise ValueError('already patched')
    if calls != SITES or pushes != SITES:
        raise ValueError(f'unexpected build: {calls} RegOpenKeyExA calls, {pushes} KEY_ALL_ACCESS pushes '
                         f'(expected {SITES} of each)')
    # every push must belong to a RegOpenKeyExA call within the next few instructions
    pos = [i for i in range(len(d)) if d.startswith(PUSH_ALL_ACCESS, i)]
    for i in pos:
        if d.find(CALL_REGOPENKEYEXA, i, i + 32) < 0:
            raise ValueError(f'push at file offset {i:#x} is not followed by RegOpenKeyExA')
    return d.replace(PUSH_ALL_ACCESS, PUSH_READ), pos


def main():
    src, dst = sys.argv[1:3]
    new, pos = patch(open(src, 'rb').read())
    open(dst, 'wb').write(new)
    print(f'{src} -> {dst}: KEY_ALL_ACCESS -> KEY_READ at file offsets '
          + ', '.join(f'{p:#x}' for p in pos))


if __name__ == '__main__':
    main()
