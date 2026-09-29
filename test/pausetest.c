/* Sentence pauses (parameter 22, an addition to the original engine).

     pausetest ENGINE.DLL

   Off (-1, the default) the phonetics are the original's; on, every sentence
   ends with one \D<ms>M pause, also between sentences converted together and
   after a period in the older voices, whose rules put the next sentence's
   marker right after it.  Prints each failure; exit code 1 if any. */
#include <windows.h>
#include <stdio.h>
#include <string.h>

typedef void *SCB;
typedef SCB   (WINAPI *OpenSpeech_t)(HWND, WORD, LPSTR);
typedef void  (WINAPI *CloseSpeech_t)(SCB);
typedef LPSTR (WINAPI *TextToPhonetics_t)(SCB, LPSTR, WORD);
typedef int   (WINAPI *FreePhoneticsBuffer_t)(LPSTR);
typedef int   (WINAPI *SetSpeechParameter_t)(SCB, WORD, LONG);
typedef int   (WINAPI *GetSpeechParameter_t)(SCB, WORD, LONG *);

static OpenSpeech_t OpenSpeech;
static CloseSpeech_t CloseSpeech;
static TextToPhonetics_t TextToPhonetics;
static FreePhoneticsBuffer_t FreePhoneticsBuffer;
static SetSpeechParameter_t SetSpeechParameter;
static GetSpeechParameter_t GetSpeechParameter;
static int failures;

static void check(int ok, const char *what, const char *detail)
{
    printf("%s  %s%s%s\n", ok ? "ok  " : "FAIL", what, detail ? ": " : "", detail ? detail : "");
    if (!ok) failures++;
}

static int count(const char *s, const char *sub)
{
    int n = 0;
    for (const char *p = s; (p = strstr(p, sub)); p += strlen(sub)) n++;
    return n;
}

/* phonetics of `text` with parameter 22 set to `pause` (not set if -2) */
static char *phon(const char *voice, const char *text, LONG pause)
{
    static char out[4096];
    char v[64], t[512];
    lstrcpynA(v, voice, sizeof v);
    lstrcpynA(t, text, sizeof t);
    SCB scb = OpenSpeech(NULL, 8, v);
    if (pause != -2) SetSpeechParameter(scb, 22, pause);
    char *p = TextToPhonetics(scb, t, 0);
    lstrcpynA(out, p ? p : "(null)", sizeof out);
    if (p) FreePhoneticsBuffer(p);
    CloseSpeech(scb);
    return out;
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: pausetest ENGINE.DLL\n"); return 2; }
    HMODULE dll = LoadLibraryA(argv[1]);
    if (!dll) { fprintf(stderr, "cannot load %s\n", argv[1]); return 2; }
    OpenSpeech = (OpenSpeech_t)GetProcAddress(dll, "OpenSpeech");
    CloseSpeech = (CloseSpeech_t)GetProcAddress(dll, "CloseSpeech");
    TextToPhonetics = (TextToPhonetics_t)GetProcAddress(dll, "TextToPhonetics");
    FreePhoneticsBuffer = (FreePhoneticsBuffer_t)GetProcAddress(dll, "FreePhoneticsBuffer");
    SetSpeechParameter = (SetSpeechParameter_t)GetProcAddress(dll, "SetSpeechParameter");
    GetSpeechParameter = (GetSpeechParameter_t)GetProcAddress(dll, "GetSpeechParameter");

    /* the parameter itself */
    char v[] = "ESNB1K8";
    SCB scb = OpenSpeech(NULL, 8, v);
    LONG val = 0;
    check(GetSpeechParameter(scb, 22, &val) == 0 && val == -1, "parameter 22 defaults to -1", NULL);
    check(SetSpeechParameter(scb, 22, 750) == 0 && GetSpeechParameter(scb, 22, &val) == 0 && val == 750,
          "parameter 22 set to 750", NULL);
    check(SetSpeechParameter(scb, 22, -5) == -2, "parameter 22 rejects -5", NULL);
    check(SetSpeechParameter(scb, 22, 10001) == -2, "parameter 22 rejects 10001", NULL);
    CloseSpeech(scb);

    const char *two = "The cat sat. The dog ran.";
    char off[4096];
    /* off: exactly the original's phonetics */
    strcpy(off, phon("ESNB1K8", two, -2));
    check(!strcmp(off, phon("ESNB1K8", two, -1)), "-1 gives the default phonetics", NULL);
    check(count(off, "\\D500M") == 1, "default: one pause, at the end (original)", off);

    /* on: a pause after each sentence, also inside one string */
    char *p = phon("ESNB1K8", two, 500);
    check(count(p, "\\D500M") == 2, "ESNB1K8, two sentences: two pauses", p);
    p = phon("ESNB1K8", two, 750);
    check(count(p, "\\D750M") == 2 && !strstr(p, "\\D500M"), "ESNB1K8: length follows the parameter", p);
    p = phon("ESNB1K8", "The cat sat.", 500);
    check(count(p, "\\D500M") == 1, "ESNB1K8, one sentence: one pause", p);
    p = phon("ESNB1K8", "Hello, world.", 500);
    check(count(p, "\\D250M") == 1 && count(p, "\\D500M") == 1, "ESNB1K8: comma pause unchanged", p);
    p = phon("ESNB1K8", two, 0);
    check(!strstr(p, "\\D500M") && !strstr(p, "\\D0M"), "0 turns sentence pauses off", p);

    /* the older voices: a period ends with the next sentence's marker */
    p = phon("XEN11K8", "The cat sat.", -2);
    check(!strstr(p, "\\D500M"), "XEN11K8, period, default: no pause (original)", p);
    p = phon("XEN11K8", "The cat sat.", 500);
    check(count(p, "\\D500M") == 1, "XEN11K8, period: one pause", p);
    p = phon("XEN11K8", "The dog ran!", 500);
    check(count(p, "\\D500M") == 1, "XEN11K8, exclamation: one pause", p);
    p = phon("XEN11K8", two, 500);
    check(count(p, "\\D500M") == 2, "XEN11K8, two sentences: two pauses", p);

    printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
