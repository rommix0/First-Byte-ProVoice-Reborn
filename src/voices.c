/* The voices folder: where the engine finds its speech fonts.  It replaces
   the original's registry key
       HKLM\Software\FirstByte\ProVoice\SpeechFonts
           "Path"                    the voice directory
           <FONT>\DefaultDictionary  user dictionary loaded with the font
           <FONT>\Description        name shown in the settings dialog
   with a folder named Voices next to FBVTV32.DLL:
       Voices\<FONT>.DLL   a speech font (any DLL with a SPEECH_HDR resource)
       Voices\<FONT>.INI   optional settings for it:
                               [SpeechFont]
                               DefaultDictionary=FBVN_EN.DIC
                               Description=US English Male #1 11kHz 8-Bit Font
       Voices\*.DIC        dictionaries (kernel and default)
   Without an .INI, the default dictionary is the one the font names itself
   (string 260, if any) and the description is its version information's
   FileDescription, else the font name.

   Fonts are listed in the order the registry enumerated its subkeys (names
   compared upper-cased, byte by byte), so the first font and the "silent
   fallback" (see font_lookup) are the same as before. */
#include <stdlib.h>
#include <string.h>
#include "../include/fbv.h"

#define VOICES_DIR "Voices"
#define INI_SECTION "SpeechFont"
#define MAX_VOICES 256
#define NAME_LEN 64

/* SCB +0x5c holds the directory and +0xdc the font's full path, 128 bytes
   each: longer paths are refused (a short path name is tried first). */
#define SCB_PATH_MAX 0x80

static char names[MAX_VOICES][NAME_LEN];         /* the last scan */

/* <folder of this DLL>\Voices, or 0 if it does not exist or is too long. */
static int voices_path(char *out)
{
    char dll[MAX_PATH + 16], *slash;
    DWORD attr;

    if (!GetModuleFileNameA(g_hinst, dll, MAX_PATH))
        return 0;
    slash = strrchr(dll, '\\');
    if (!slash)
        return 0;
    strcpy(slash + 1, VOICES_DIR);
    attr = GetFileAttributesA(dll);
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY))
        return 0;
    /* room for "\" + an 8.3 font name + ".DLL" in the SCB's path fields */
    if (strlen(dll) + 1 + 12 >= SCB_PATH_MAX) {
        char shrt[MAX_PATH];
        DWORD n = GetShortPathNameA(dll, shrt, sizeof shrt);
        if (!n || n >= sizeof shrt || n + 1 + 12 >= SCB_PATH_MAX)
            return 0;
        strcpy(dll, shrt);
    }
    strcpy(out, dll);
    return 1;
}

static int by_registry_order(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);   /* both upper-cased */
}

/* The fonts in `dir`, upper-cased, in registry order; returns how many. */
static int voices_scan(const char *dir, int max)
{
    char pat[MAX_PATH + 16], path[MAX_PATH + 16];
    WIN32_FIND_DATAA fd;
    HANDLE f;
    HMODULE m;
    int n = 0;
    size_t len;

    strcpy(pat, dir);
    strcat(pat, "\\*.DLL");
    f = FindFirstFileA(pat, &fd);
    if (f == INVALID_HANDLE_VALUE)
        return 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        len = strlen(fd.cFileName);
        if (len <= 4 || len - 4 >= NAME_LEN || strlen(dir) + 1 + len >= SCB_PATH_MAX)
            continue;
        strcpy(path, dir);
        strcat(path, "\\");
        strcat(path, fd.cFileName);
        m = LoadLibraryExA(path, NULL, LOAD_LIBRARY_AS_DATAFILE);
        if (!m)
            continue;
        if (FindResourceA(m, MAKEINTRESOURCE(256), "SPEECH_HDR") && n < max) {
            memcpy(names[n], fd.cFileName, len - 4);
            names[n][len - 4] = 0;
            CharUpperA(names[n]);
            n++;
        }
        FreeLibrary(m);
    } while (FindNextFileA(f, &fd));
    FindClose(f);
    qsort(names, n, sizeof names[0], by_registry_order);
    return n;
}

/* A font's .INI value, or "" (returns its length). */
static DWORD voice_ini(const char *dir, const char *font, const char *key, char *out, DWORD size)
{
    char ini[MAX_PATH + 80];
    strcpy(ini, dir);
    strcat(ini, "\\");
    strcat(ini, font);
    strcat(ini, ".INI");
    return GetPrivateProfileStringA(INI_SECTION, key, "", out, size, ini);
}

static HMODULE voice_open_data(const char *dir, const char *font)
{
    char path[MAX_PATH + 80];
    strcpy(path, dir);
    strcat(path, "\\");
    strcat(path, font);
    strcat(path, ".DLL");
    return LoadLibraryExA(path, NULL, LOAD_LIBRARY_AS_DATAFILE);
}

/* The voice directory (replaces the registry's "Path"). */
// @10001b50
int __cdecl voice_dir(char *out, DWORD unused)
{
    (void)unused;
    return voices_path(out);
}

/* `font`'s default dictionary file name (replaces "DefaultDictionary");
   0 if it has none. */
// @10001bf0
int __cdecl voice_default_dict(char *out, DWORD size, const char *font)
{
    char dir[MAX_PATH];
    HMODULE m;
    int n;

    if (!voices_path(dir))
        return 0;
    if (voice_ini(dir, font, "DefaultDictionary", out, size))
        return 1;
    m = voice_open_data(dir, font);             /* the font's own choice */
    if (!m)
        return 0;
    n = LoadStringA(m, 260, out, (int)size);
    FreeLibrary(m);
    return n > 0;
}

/* Find the font named `font` (case-insensitive; `font` is upper-cased in
   place).  NULL: the first font.  On a miss `out` is left holding the LAST
   font's name, which OpenSpeech then loads: the original's "silent
   fallback", kept. */
// @10001d50
int __cdecl font_lookup(char *font, char *out, DWORD outlen)
{
    char dir[MAX_PATH];
    int n, i;

    if (!voices_path(dir))
        return 0;
    n = voices_scan(dir, MAX_VOICES);
    if (!n)
        return 0;
    if (!font) {
        lstrcpynA(out, names[0], (int)outlen);
        return 1;
    }
    CharUpperA(font);
    for (i = 0; i < n; i++) {
        lstrcpynA(out, names[i], (int)outlen);
        if (strcmp(font, out) == 0)
            return 1;
    }
    return 0;
}

/* For the settings dialog: the number of fonts, and font i's name and
   description (0 if there is no such font). */
int voice_count(void)
{
    char dir[MAX_PATH];
    return voices_path(dir) ? voices_scan(dir, MAX_VOICES) : -1;
}

int voice_get(int i, char *name, DWORD namelen, char *desc, DWORD desclen)
{
    char dir[MAX_PATH];
    HMODULE m;
    int n;

    if (!voices_path(dir) || i < 0 || i >= (n = voices_scan(dir, MAX_VOICES)))
        return 0;
    lstrcpynA(name, names[i], (int)namelen);
    if (!desc)
        return 1;
    if (voice_ini(dir, names[i], "Description", desc, desclen))
        return 1;
    desc[0] = 0;
    m = voice_open_data(dir, names[i]);
    if (m) {                                      /* version info FileDescription */
        HRSRC r = FindResourceA(m, MAKEINTRESOURCE(1), RT_VERSION);
        HGLOBAL g = r ? LoadResource(m, r) : NULL;
        const BYTE *v = g ? LockResource(g) : NULL;
        if (v) {
            DWORD size = SizeofResource(m, r), k;
            static const WCHAR key[] = L"FileDescription";
            for (k = 0; k + sizeof key < size; k += 2)
                if (!memcmp(v + k, key, sizeof key)) {
                    const WCHAR *s = (const WCHAR *)(v + ((k + sizeof key + 3) & ~3u));
                    WideCharToMultiByte(CP_ACP, 0, s, -1, desc, (int)desclen, NULL, NULL);
                    break;
                }
        }
        FreeLibrary(m);
    }
    if (!desc[0])
        lstrcpynA(desc, names[i], (int)desclen);
    return 1;
}
