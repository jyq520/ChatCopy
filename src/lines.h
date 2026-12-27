#ifndef CCH_LINES_H
#define CCH_LINES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CCH_LINE_MAX 2048
#define CCH_LINE_RING 8192
#define CCH_PIN_MAX 128
#define CCH_META_RECENT 2048
#define CCH_META_MAX (CCH_META_RECENT + CCH_PIN_MAX)

typedef struct CchLine {
    uint64_t seq;
    uint64_t tick_ms;
    uint64_t hash;
    uint64_t obj_ptr;   /* game UI object bound to this chat row (0 if none) */
    uint32_t len;
    uint32_t content_len;
    uint32_t obj_id;    /* game UI object id from the decode context */
    uint32_t obj_reserved;
    wchar_t text[CCH_LINE_MAX]; /* plain display text, tags removed */
    wchar_t content[CCH_LINE_MAX]; /* copy/paste payload: message body only */
} CchLine;

typedef struct CchLineMeta {
    uint64_t seq;
    uint64_t obj_ptr;
    uint32_t obj_id;
    uint32_t reserved;
} CchLineMeta;

void cch_lines_reset(void);

/*
 * Takes one decoded callback string. Returns 1 if it became a new stored line,
 * 0 if it was not a complete chat line, was a partial link-resolution pass, or
 * was a duplicate re-render.
 */
int cch_lines_consider(const wchar_t* markup, uint32_t len, uint64_t tick_ms,
                       uint64_t* out_seq);

/*
 * Extended form used by the callback hook when it can read the game UI object
 * id/pointer from the decode context. With a valid obj_id, duplicate
 * re-decodes of the same UI entry collapse by object id; otherwise by full
 * text hash.
 */
int cch_lines_consider_ex(const wchar_t* markup, uint32_t len, uint64_t tick_ms,
                          uint64_t* out_seq, uint32_t obj_id, uint64_t obj_ptr);

uint32_t cch_lines_count(void);
uint64_t cch_lines_newest_seq(void);
/* Returns 1 when seq is still in the ring and copies the entry. */
int cch_lines_get(uint64_t seq, CchLine* out);
/*
 * Pin a currently visible line so its content and UI binding survive even
 * after the much larger line ring has wrapped during long play sessions.
 */
void cch_lines_pin(uint64_t seq);
/* Copies up to max_entries newest lines, oldest first. Returns count. */
int cch_lines_tail(CchLine* out, int max_entries);
/* Copies lightweight metadata (seq + UI object binding), oldest first. */
uint32_t cch_lines_meta_tail(CchLineMeta* out, uint32_t max_entries);

/* Exposed for tests and reuse: convert game rich-text markup to copyable text. */
uint32_t cch_markup_to_plain(const wchar_t* in, uint32_t in_len,
                             wchar_t* out, uint32_t out_chars);

#ifdef __cplusplus
}
#endif

#endif
