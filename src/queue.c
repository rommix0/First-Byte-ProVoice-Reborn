/* FIFO queues of fixed-size records (FBVTV32.DLL 0x10001850-0x10001a1b). */
#include <string.h>
#include "../include/fbv.h"

// @10001850
QUEUE *__stdcall queue_new(WORD elsize)
{
    WORD cap = (WORD)(elsize * 100);
    QUEUE *q = mem_alloc(sizeof *q);
    if (!q)
        return NULL;
    q->buf = mem_alloc(cap);
    if (!q->buf) {
        mem_free(q);
        return NULL;
    }
    q->elsize = elsize;
    q->cap = cap;
    q->rd = q->wr = q->buf;
    q->limit = q->buf - elsize + cap;
    return q;
}

// @100018c0
void __stdcall queue_free(QUEUE *q)
{
    if (!q)
        return;
    if (q->buf)
        mem_free(q->buf);
    mem_free(q);
}

/* Append one element.  When the write position reaches the limit, the
   unread part is moved to the front; if nothing has been read yet the buffer
   grows by 100 elements (failing, -1, past 64 KB). */
// @100018e0
int __stdcall queue_push(QUEUE *q, const void *src)
{
    DWORD n = q->elsize;
    BYTE *buf, *rd, *wr;
    WORD used, newcap;

    memcpy(q->wr, src, n);
    wr = q->wr += n;
    if (q->limit > wr)
        return 0;
    buf = q->buf;
    rd = q->rd;
    if (rd != buf) {
        used = (WORD)(wr - rd);
        memmove(buf, rd, used);
        q->rd = buf;
        q->wr = buf + used;
        return 0;
    }
    newcap = (WORD)(q->elsize * 100 + q->cap);
    if (newcap < q->cap)
        return -1;
    used = (WORD)(wr - buf);
    buf = mem_realloc(buf, newcap);
    if (!buf)
        return -1;
    q->cap = newcap;
    q->buf = buf;
    q->wr = buf + used;
    q->rd = buf;                   /* nothing had been read: rd was the buffer start */
    q->limit = buf - n + newcap;
    return 0;
}

/* The next unread element, or NULL. */
// @100019e0
BYTE *__stdcall queue_peek(QUEUE *q)
{
    return q->wr > q->rd ? q->rd : NULL;
}

/* Consume one element.  Note: returns the read position AFTER advancing
   (callers use queue_peek to see the element), or NULL if empty. */
// @10001a00
BYTE *__stdcall queue_pop(QUEUE *q)
{
    if (q->wr <= q->rd)
        return NULL;
    return q->rd += q->elsize;
}
