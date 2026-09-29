/* Shared declarations for the decompiled FBVTV32 engine.  The globals are
   declared in globals.h (generated from globals.txt by tools/fbvgen.py) and
   defined in standalone/globals.c and src/data.c. */
#ifndef FBV_H
#define FBV_H

#include <windows.h>
#include <mmsystem.h>

/* ---- data layouts ---- */

/* Speech control block (SCB, the LPSPEECHBLOCK handle).  Its layout is being
   mapped; until it becomes a struct, fields are reached by offset. */
#define SCBF(scb, type, off) (*(type *)((BYTE *)(scb) + (off)))
#define SCB_FLAGS        0x254   /* DWORD; bit 3 = DISABLE_ERR_DISPLAY */
#define SCB_H_REC238     0x238   /* HGLOBAL of a fixed-size record table resource */
#define SCB_H_DELTA      0x23c   /* HGLOBAL of DELTA_TABLE */
#define SCB_H_DEMI       0x240   /* HGLOBAL of DEMI (two P*P u32 tables) */
#define SCB_P_H_INST     0x244   /* HGLOBAL * of INST */
#define SCB_P_H_PCMD     0x24c   /* HGLOBAL * of PCMD */
#define SCB_HDR          0x39c   /* SPEECHHDR * */
/* Not in the original (whose SCB is 0x3bc bytes): */
#define SCB_SENT_PAUSE   0x3bc   /* int: sentence pause in ms, -1 = original (parameter 22) */
#define SCB_SIZE         0x3c0

typedef struct {           /* SPEECH_HDR resource, 32-bit font layout */
    DWORD flags;           /* bit 2 = delta-compressed PCM */
    DWORD nphon;           /* phoneme count P */
    DWORD rate;            /* sample rate */
    DWORD bits;            /* 8 or 16 */
    DWORD f4, f5, f6;
} SPEECHHDR;

typedef struct {           /* one INST record (32-bit font layout) */
    DWORD flags, len, off, len2;
} INSTREC;

typedef struct {           /* FIFO of fixed-size elements, grown 100 at a time */
    WORD  elsize;
    WORD  cap;             /* buffer bytes (16-bit: the queue cannot exceed 64 KB) */
    BYTE *buf;
    BYTE *wr;              /* next write */
    BYTE *rd;              /* next read */
    BYTE *limit;           /* buf + cap - elsize: a push reaching it compacts or grows */
} QUEUE;

typedef struct {           /* pitch-contour segment queued by synth_scan */
    DWORD pitch;           /* start pitch << 6 */
    int   count;           /* INST records the segment spans (counted down) */
    int   slope;           /* per-record pitch change << 6 */
    DWORD unused;          /* never written by the original (stack garbage there) */
} PITCHSEG;

typedef struct {           /* synth_next_event result */
    DWORD   type;          /* 1 INST record, 2 pause, 3 mouth shape, 4 word, 5 bookmark, 6 volume */
    INSTREC rec;           /* 1: the record; 2: {pause ms, speed}; 3: 3 mouth bytes;
                              5: bookmark value; 6: volume */
    int     pitch;         /* type 1: pitch for this record (Hz) */
    int     rate;          /* type 1: speed for this record (50 = normal) */
    int     period;        /* (copied into PLAYREC, then computed there) */
    int     reps;
} SYNEV;

typedef struct {           /* a waveform being rendered (SYNEV minus its type) */
    INSTREC rec;
    int     pitch;
    int     rate;
    int     period;        /* output period in bytes */
    int     reps;          /* times the period is output */
} PLAYREC;

typedef struct {           /* entry of g_out_queue, read back by GetEvents */
    DWORD time;            /* ms from the start of speech */
    DWORD type;            /* 3 mouth, 4 word, 5 bookmark, 6 volume, 8 end */
    DWORD value;
} OUTEV;

typedef struct {           /* rule-interpreter node (12 bytes) */
    BYTE  type;            /* 0x14, 0x15; 0x1b/0x1c own `ptr` */
    BYTE  pad;
    WORD  a, b, c;
    void *ptr;
} TNODE;

typedef struct {           /* text inserted at a position (8 bytes) */
    WORD  a;
    WORD  pos;
    char *s;
} INSENT;

#pragma pack(push, 2)
typedef struct {           /* statement-stack entry (14 bytes) */
    WORD  ae70, scope_start, end, stmt, pad;
    DWORD scope_flag;
} STMTREC;
#pragma pack(pop)

typedef struct {           /* one active dictionary (SCB +0x3a4 array, +0x3a8 count);
                              the current one is also mirrored at SCB +0x27c.. */
    BYTE  *entries;        /* 10-byte packed entries {WORD flags; DWORD word; DWORD phon} */
    char  *pool;           /* string pool the offsets point into */
    DWORD  count;
    DWORD  poolsize;
    BYTE  *base;           /* mapped file view (mapped dictionaries) */
    char  *mapname;        /* "FB_" + path, the file mapping's name */
    DWORD  hfile;
    HANDLE hmap;
    DWORD  heap;           /* 1: entries/pool are heap copies (DictNew/Insert/Delete) */
} DICTSLOT;

#pragma pack(push, 1)
typedef struct {           /* DictFind / DictGetEntry result */
    WORD  type;
    char *word;
    char *phon;
} DICTREC;
#pragma pack(pop)

/* SCB fields of the current user dictionary */
#define SCB_D_ENTRIES  0x27c
#define SCB_D_POOL     0x280
#define SCB_D_COUNT    0x284
#define SCB_D_POOLSIZE 0x288
#define SCB_D_BASE     0x28c
#define SCB_D_MAPNAME  0x290
#define SCB_D_HFILE    0x294
#define SCB_D_HMAP     0x298
#define SCB_D_PATH     0x29c   /* char[128] */
#define SCB_D_HEAP     0x3a0
#define SCB_D_SLOTS    0x3a4
#define SCB_D_NSLOTS   0x3a8
#define SCB_D_KERNEL   0x3ac   /* the first slot is the font's kernel dictionary */
#define SCB_D_INAPI    0x3b4   /* inside DictNew/DictAdd/DictSave */
#define SCB_KERNEL_NAME 0x31c  /* char[]: kernel dictionary file name */

/* setjmp/longjmp and threads: the C library's (the original's MSVC
   _setjmp3/longjmp/_beginthread/_endthread, 1000c928..1000ccc0) */
#include <setjmp.h>
typedef jmp_buf FBV_JMPBUF;
#define FBV_SETJMP(jb) setjmp(jb)
#define FBV_LONGJMP(jb, v) longjmp((jb), (v))
#include <process.h>
#define FBV_BEGINTHREAD(fn, stack, arg) _beginthread((fn), (stack), (arg))
#define FBV_ENDTHREAD() _endthread()

/* character classes exactly as the engine tests them (see src/ctype.c) */
extern const WORD crt_ctype_tbl[384];
#define CRT_CTYPE(c, mask) (crt_ctype_tbl[(signed char)(c) + 128] & (mask))
#define CRT_ISDIGIT(c) CRT_CTYPE((c), 4)
#define CRT_ISALPHA(c) CRT_CTYPE((c), 0x103)

#include "globals.h"

/* ---- engine function prototypes (names follow names.txt) ---- */

QUEUE *__stdcall queue_new(WORD elsize);
void  __stdcall queue_free(QUEUE *q);
int   __stdcall queue_push(QUEUE *q, const void *src);
BYTE *__stdcall queue_peek(QUEUE *q);
BYTE *__stdcall queue_pop(QUEUE *q);
void  __cdecl   report_error(BYTE *scb, int code);
void *__stdcall mem_alloc(DWORD size);
void *__stdcall mem_alloc_shared(DWORD size);
int   __stdcall mem_free(void *p);
void *__stdcall mem_realloc(void *p, DWORD size);
int   __stdcall str_atoi(const char *s);
int   __stdcall assert_fail(const char *expr, int line, const char *file);
int   __stdcall res_load_dword(HMODULE mod, LPCSTR name, LPCSTR type, DWORD *out);
int   __stdcall mix_q15(short a, short b, short frac);
void  __cdecl   wave_decode16(short *dst, const INSTREC *rec);
void  __cdecl   wave_decode8(BYTE *dst, const INSTREC *rec);
void  __cdecl   font_copy_rec238(void *dst, DWORD size, DWORD index);
void  __cdecl   font_copy_inst(void *dst, DWORD size, DWORD index);
void  __cdecl   wave_get(void *dst, const INSTREC *rec);
DWORD __cdecl   demi_left(DWORD prev, DWORD cur);
DWORD __cdecl   demi_right(DWORD prev, DWORD cur);

/* phonetic-string tokens (phon_next_token) */
enum {
    TOK_PHONEME = 0,  TOK_VOLUME = 3, TOK_SPEED = 4, TOK_PITCH = 5, TOK_PITCHSET = 6,
    TOK_DELAY = 7,    TOK_BRACKET_R = 8, TOK_BRACKET_L = 9, TOK_SLASH = 10, TOK_BACKSLASH = 11,
    TOK_PRIMARY = 12, TOK_SECONDARY = 13, TOK_DESTRESS = 14, TOK_BAR = 15, TOK_WORD = 16,
    TOK_END = 17,     TOK_ERROR = 19
};
int   __cdecl   inst_list_count(DWORD prev, DWORD cur, int side);
int   __cdecl   pitch_scale(int v);
int   __cdecl   phon_parse_int(char **pp, int *out);
int   __cdecl   phon_next_token(char **pp, int *value);
int   __cdecl   phon_next_phoneme(char **pp);
void  __cdecl   phon_build_index(const char *symbols);
void  __cdecl   synth_get_attribs(int *pitch, int *speed);
int   __stdcall backend_open(char *phon, int pitch, int speed);
void  __stdcall backend_close(int *pitch, int *speed);
int   __cdecl   synth_prepare(char *phon, int pitch, int speed);
void  __cdecl   synth_scan(char *phon);
SYNEV *__cdecl  synth_next_event(void);
void  __cdecl   synth_apply_pitch(INSTREC *rec);
int   __cdecl   synth_next_phoneme(void);
void  __cdecl   synth_accent(int pitch, int speed);
int   __stdcall synth_render(DWORD flags, BYTE *buf, WORD size);
void  __cdecl   join_fixed(BYTE *buf, DWORD n);
void  __cdecl   join_adaptive(BYTE *buf, DWORD n);
int   __cdecl   synth_join_offset(void);
int   __cdecl   wave_adjust(BYTE *buf, PLAYREC *r, int delta);
void  __cdecl   xfade8(BYTE *dst, const BYTE *src, int n);
void  __cdecl   xfade16(short *dst, const short *src, int n);
void  __cdecl   synth_handle_event(DWORD flags, SYNEV *ev);
void  __cdecl   synth_timing(PLAYREC *r);
int   __cdecl   scale_by_rate(int x, int rate);
int   __cdecl   period_bytes(DWORD unused1, DWORD unused2, int pitch);
void  __cdecl   synth_debug_hook(DWORD v);
LONG  __cdecl   OpenBackend(BYTE *scb, char *phon);
int   __cdecl   CloseBackend(BYTE *scb);
LONG  __cdecl   GetPCMdata(BYTE *scb, BYTE *buf, LONG size);
DWORD __cdecl   synth_position(int mode);
int   __cdecl   fe_pitch_scale(int v);
void  __cdecl   fe_set_pitch_attr(int attr);
int   __cdecl   out_putc(int c);
int   __cdecl   out_puts(const char *s);
int   __cdecl   fe_emit_pitch(int offset);
int   __cdecl   fe_count_phonemes(const char *s);
int   __cdecl   fe_next_item(char **pp, int *ch);
char *__stdcall fe_intonation(char *phon, WORD mode);
void  __stdcall nodes_init(DWORD arg);
void  __cdecl   nodes_clear(void);
void  __cdecl   nodes_free(void);
void  __stdcall node_add14(WORD a, WORD b, WORD c);
void  __stdcall node_add15(WORD a, WORD b, WORD c, void *ptr);
void  __stdcall node_find14(WORD key, WORD *b, WORD *c);
void  __stdcall node_find15(WORD key, WORD *b, WORD *c);
void  __stdcall node_find15_ptr(WORD key, void **ptr);
void  __cdecl   ins_init(void);
char *__stdcall ins_apply(const char *text);
int   __cdecl   ins_cmp(const INSENT *a, const INSENT *b);
void  __cdecl   tb_append(const char *s);
void  __cdecl   tb_putc(int c);
void  __stdcall ins_add(WORD a, WORD pos, const char *s, WORD len);
void  __cdecl   hpsort_ptrs(void **arr, WORD n, int (__cdecl *cmp)(const void *, const void *));
void  __stdcall work_init(WORD len);
void  __cdecl   work_free(void);
void  __cdecl   view_unlock(void);
void  __cdecl   view_lock_orig(void);
void  __cdecl   view_work(void);
void  __cdecl   view_orig(void);
void  __stdcall work_delete(WORD unused, WORD start, WORD n);
int   __stdcall view_has_deleted(WORD start, WORD n);
int   __stdcall dict_bsearch(const char *key, int mode, int keylen, BYTE *entries, int n, char *pool);
int   __cdecl   rule_match_list(WORD tbl, void **out);
int   __cdecl   rule_match_group(WORD tbl, void **out);
int   __cdecl   rep_lazy(BYTE *pat, WORD cont, WORD min, WORD max);
int   __cdecl   rep_greedy(BYTE *pat, WORD cont, WORD min, WORD max);
int   __cdecl   rule_exec(BYTE **pp);
int   __stdcall rules_begin(char *text, BYTE *rules);
int   __stdcall rules_end(char **out);
void  __cdecl   stmt_push(WORD ae70, WORD scope_start, WORD end, WORD stmt, DWORD scope_flag);
int   __cdecl   stmt_pop(void);
int   __cdecl   rule_emit(BYTE *p);
int   __stdcall rule_pass(char *text, BYTE *rules, char **out);
WORD  __cdecl   text_classify(const char *s, WORD mask);
char *__stdcall TextToPhonetics(BYTE *scb, char *text, WORD mode);
void  __cdecl   dict_unmap(BYTE *scb);
int   __cdecl   dict_is_kernel(BYTE *scb, const char *path);
int   __cdecl   dict_check_format(BYTE *scb, const char *path);
int   __cdecl   dict_map(BYTE *scb, const char *path, DWORD *size);
void  __cdecl   dict_close_current(void);
int   __stdcall dict_open_current(const char *path);
int   __stdcall dict_push(const char *path, int create);
BYTE *__stdcall dict_find_user(const char *word, int len);
int   __stdcall DictNew(BYTE *scb, char *path);
DICTREC *__stdcall DictFind(BYTE *scb, char *word);
int   __stdcall DictActivate(BYTE *scb, BOOL on);
int   __stdcall DictDelete(BYTE *scb, char *word);
DICTREC *__stdcall DictGetEntry(BYTE *scb, WORD n);
DWORD __stdcall DictNumEntries(BYTE *scb);
int   __stdcall DictInsert(BYTE *scb, char *word, char *phon, DWORD type);
int   __stdcall DictSave(BYTE *scb, char *path);
int   __stdcall DictAdd(BYTE *scb, char *path);
int   __cdecl   voice_dir(char *out, DWORD unused);
int   __cdecl   voice_default_dict(char *out, DWORD size, const char *font);
int   __cdecl   voice_count(void);
int   __cdecl   voice_get(int i, char *name, DWORD namelen, char *desc, DWORD desclen);
int   __cdecl   font_lookup(char *font, char *out, DWORD outlen);
void  __cdecl   msg_thread_start(void);
void  __cdecl   msg_thread_kill(HANDLE h, DWORD unused);
BOOL  __stdcall DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved);
int   __cdecl   font_load(BYTE *scb, char *name);
int   __cdecl   load_inst(BYTE *scb);
int   __cdecl   load_pcmd(BYTE *scb);
void  __cdecl   font_unload(BYTE *scb);
void  __cdecl   free_inst(BYTE *scb);
void  __cdecl   free_pcmd(BYTE *scb);
void  __cdecl   msg_thread_proc(void);
BYTE *__stdcall OpenSpeech(HWND hwnd, WORD mode, char *font);
void  __stdcall CloseSpeech(BYTE *scb);
int   __stdcall ChangeSpeech(BYTE *scb, WORD mode, char *font);
WORD  __cdecl   SpeechVersion(void);
int   __stdcall AbortPhrase(BYTE *scb);
int   __stdcall PauseSpeech(BYTE *scb);
int   __stdcall ResumeSpeech(BYTE *scb);
int   __stdcall ResetSpeech(BYTE *scb);
int   __stdcall MouthRedrawComplete(BYTE *scb);
DWORD __stdcall GetMarkerType(BYTE *scb);
int   __stdcall SetMarkerType(BYTE *scb, char c);
int   __stdcall FreePhoneticsBuffer(char *p);
int   __stdcall SpeechStatus(BYTE *scb);
BOOL  __cdecl   ProVoicePresent(void);
int   __stdcall SpeechParameterDlg(BYTE *scb, HWND parent);
int   __stdcall SpeechParameterDlgEx(BYTE *scb, HWND parent);
int   __cdecl   GetFontWaveFormat(BYTE *scb, WAVEFORMATEX *wf);
int   __stdcall SetSpeechParameter(BYTE *scb, WORD id, LONG v);
int   __stdcall GetSpeechParameter(BYTE *scb, WORD id, LONG *v);
int   __cdecl   ConvertSpeechParam(BYTE *scb, WORD v, WORD type, WORD *out);
int   __cdecl   ConvertToAttrib(BYTE *scb, WORD v, WORD type, WORD *out);
char *__stdcall NextSentence(BYTE *scb, char *text);
int   __cdecl   say_text(BYTE *scb, char *text);
int   __cdecl   play_start(BYTE *scb);
int   __cdecl   wav_write(BYTE *scb, char *phon, char *file);
int   __stdcall Say(BYTE *scb, char *text);
int   __stdcall SpeakPhonetics(BYTE *scb, char *phon);
int   __stdcall WritePhonetics(BYTE *scb, char *phon, char *file);
void  __cdecl   play_thread(void *arg);
void  __cdecl   play_error(BYTE *scb, int code);
void  __stdcall timer_proc(UINT id, UINT msg, DWORD_PTR user, DWORD_PTR dw1, DWORD_PTR dw2);
void  __cdecl   timer_init(UINT res);
void  __cdecl   timer_done(void);
void  __cdecl   timer_set(UINT ms, DWORD code);
void  __cdecl   wo_close(void);
void  __stdcall wo_callback(HWAVEOUT hwo, UINT msg, DWORD_PTR inst, DWORD_PTR p1, DWORD_PTR p2);
int   __cdecl   pump_start(BYTE *scb, DWORD param);
DWORD __cdecl   play_time(void);
int   __cdecl   pump_events(void);
int   __cdecl   wo_write(WAVEHDR *h);
void  __cdecl   pump_thread(void *arg);
void  __cdecl   dlg_center(HWND dlg, int dy);
INT_PTR __stdcall dlg_params_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp);
INT_PTR __stdcall dlg_params_ex_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp);
int   __cdecl   GetEvents(BYTE *scb, BYTE *buf, DWORD size, int *count, int ms);

#endif
