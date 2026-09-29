"""Build provoice_test_install.reg: the shipped 64-bit .reg with Path pointed at
test32\\Voice32, plus SpeechFonts keys for the converted test fonts.  (The
PrimoVOX/fbvox20 mirror moved to the separate PrimoVOX project.)"""
import os

here = os.path.dirname(os.path.abspath(__file__))
src = open(os.path.join(here, '..', 'Monologue 32-bit', 'speech_fonts_install_64bit.reg'),
           encoding='utf-16').read().replace('\r\n', '\n')   # text mode already gives \n
voice32 = os.path.join(here, 'Voice32').replace('\\', '\\\\')
old = r'"Path"="C:\\MonoNT\\Voice32"'
assert old in src
src = src.replace(old, f'"Path"="{voice32}"')

tests = [('EAX_1K8', '11kHz-8Bit B', 'EAW_1K8', 'FBV_EN.DIC'), ('BBX_1K8', '11kHz-8Bit B', 'BBW_1K8', 'FBVN_BR.DIC'),
         ('ESXB1K8', '11kHz-8Bit B', 'ESWB1K8', 'FBVW_EN.DIC'), ('ESXA2K6', '22kHz-16Bit B', 'ESWA2K6', 'FBVW_EN.DIC'),
         ('ESXA1K8', '11kHz-8Bit B', 'ESWA1K8', 'FBVW_EN.DIC'),
         ('BBX_2K6D', '22kHz-16Bit B Compressed', 'BBW_2K6D', 'FBVN_BR.DIC'),
         ('EFX22K16', '22kHz-16Bit Compressed', 'efd22k16', 'FBV_EN.DIC'),
         ('ENX22K16', '22kHz-16Bit Compressed', 'end22k16', 'FBV_EN.DIC'),
         ('GEX22K16', '22kHz-16Bit Compressed', 'ged22k16', 'FBVN_GE.DIC', 'German'),
         ('XEN11K8', '11kHz-8Bit', 'EN11K8', 'FBV_EN.DIC'),
         ('XEM11K8', '11kHz-8Bit', 'EM11K8', 'FBV_EN.DIC'),
         ('XEF11K8', '11kHz-8Bit', 'EF11K8', 'FBV_EN.DIC'),
         ('XFR11K8', '11kHz-8Bit', 'fr11k8', 'FBVN_FR.DIC', 'French'),
         ('XGE11K8', '11kHz-8Bit', 'ge11k8', 'FBVN_GE.DIC', 'German'),
         ('XEN22K16', '22kHz-16Bit', 'en22k16', 'FBV_EN.DIC'),
         ('XSG_2K6', '22kHz-16Bit', 'sg_2k6', 'FBVN_SP.DIC', 'Spanish'),
         ('SBAITSO', '8kHz-8Bit', 'SBTALKER.EXE (Dr. Sbaitso)'),
         ('ST22MALE', '8kHz-8Bit', 'V2DAC.EXE (SmoothTalker 2.2 male)'),
         ('ST22FEM', '8kHz-8Bit', 'V2FDAC.EXE (SmoothTalker 2.2 female)'),
         # appended last so the GUIDs above (numbered by position) stay put
         ('EAX_2K6', '22kHz-16Bit B', 'EAW_2K6', 'FBV_EN.DIC'),
         ('ECX_1K8', '11kHz-8Bit B', 'ECW_1K8', 'FBV_EN.DIC'),
         ('ECX_2K6', '22kHz-16Bit B', 'ECW_2K6', 'FBV_EN.DIC'),
         ('SGX_1K8', '11kHz-8Bit B', 'SG_1K8', 'FBVN_SP.DIC', 'Spanish')]
# voices whose own description (VERSIONNUMBER) says female
FEMALE = {'XEF11K8', 'ECX_1K8', 'ECX_2K6', 'ST22FEM'}
key = r'HKEY_LOCAL_MACHINE\SOFTWARE\Wow6432Node\FirstByte\ProVoice\SpeechFonts'
for n, (name, mode, orig, *rest) in enumerate(tests):
    rest = list(rest)
    # default dictionary: the one the 16-bit font named (converted by
    # tools/dicconv.py; FBVW_BR/FBV_SP/fbv_fr are identical to the shipped
    # FBVN_BR/FBVN_SP/FBVN_FR), else FBVN_EN
    dic, lang = (rest + ['United States, English'])[:2] if rest else ('FBVN_EN.DIC', 'United States, English')
    src += (f'\n[{key}\\{name}]\n"DefaultDictionary"="{dic}"\n'
            f'"GUID"="{{31A5F0{n:02X}-421E-11cf-8BBD-08000986E587}}"\n'
            f'"ModeInfo"="{lang}, {mode}, {"Female" if name in FEMALE else "Male"}, Adult"\n'
            f'"Description"="Converted from 16-bit {orig}"\n')

open(os.path.join(here, 'provoice_test_install.reg'), 'w', encoding='utf-16', newline='\r\n').write(src)
