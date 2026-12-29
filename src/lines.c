#include "lines.h"

#include <windows.h>
#include <string.h>
#include <wchar.h>

static CchLine g_lines[CCH_LINE_RING];
static SRWLOCK g_lines_lock = SRWLOCK_INIT;
static uint32_t g_write_index = 0; /* total stored since reset */
static uint64_t g_next_seq = 1;

#define CCH_PENDING_LINKS 24
#define CCH_PENDING_TTL_MS 15000ULL

/*
 * The game first decodes a line while chat links are still raw [&...] codes,
 * then decodes it again with the codes replaced by their display names.
 * Keep the raw message body from the first pass so the copy payload can keep
 * the clickable code while the on-screen line still uses display text.
 */
typedef struct CchPendingLink {
    wchar_t content[CCH_LINE_MAX];
    uint32_t len;
    uint32_t skel_len;
    uint64_t skel_hash;
    uint64_t tick_ms;
    int valid;
} CchPendingLink;

static CchPendingLink g_pending[CCH_PENDING_LINKS];
static uint32_t g_pending_next = 0;
static CchLine g_pins[CCH_PIN_MAX];
static uint64_t g_pin_stamp[CCH_PIN_MAX];
static uint64_t g_pin_clock = 0;

static uint64_t hash_text(const wchar_t* s)
{
    uint64_t h = 1469598103934665603ULL;
    for (; *s; ++s) {
        h ^= (uint64_t)(unsigned short)*s;
        h *= 1099511628211ULL;
    }
    return h;
}

/*
 * Compare messages across the two decode passes by their non-link text.
 * Timestamps and every [link/code] segment are ignored, so
 * "钢铁平原-魔径异常体[&BOkBAAA=]" and
 * "钢铁平原-魔径异常体[烙印哨站营地传送点]" produce the same skeleton.
 */
static uint64_t skeleton_hash(const wchar_t* s, uint32_t len, uint32_t* out_len)
{
    uint64_t h = 1469598103934665603ULL;
    uint32_t n = 0;
    int in_bracket = 0;
    for (uint32_t i = 0; i < len && s[i] != 0; ++i) {
        wchar_t c = s[i];
        if (!in_bracket && c == L'[') {
            in_bracket = 1;
            continue;
        }
        if (in_bracket) {
            if (c == L']')
                in_bracket = 0;
            continue;
        }
        if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n')
            continue;
        h ^= (uint64_t)(unsigned short)c;
        h *= 1099511628211ULL;
        ++n;
    }
    if (out_len)
        *out_len = n;
    return h;
}

static void cache_pending_locked(const wchar_t* body, uint32_t blen, uint64_t tick_ms)
{
    CchPendingLink* p;
    uint32_t skel_len = 0;
    uint64_t skel;
    if (!body || blen == 0)
        return;
    if (blen >= CCH_LINE_MAX)
        blen = CCH_LINE_MAX - 1;
    skel = skeleton_hash(body, blen, &skel_len);
    p = &g_pending[g_pending_next % CCH_PENDING_LINKS];
    memcpy(p->content, body, ((size_t)blen + 1) * sizeof(wchar_t));
    p->len = blen;
    p->skel_len = skel_len;
    p->skel_hash = skel;
    p->tick_ms = tick_ms;
    p->valid = 1;
    ++g_pending_next;
}

static int lookup_pending_locked(const wchar_t* display_body, uint32_t blen,
                                 uint64_t tick_ms, wchar_t* out, uint32_t out_chars,
                                 uint32_t* out_len)
{
    uint32_t skel_len = 0;
    uint64_t skel = skeleton_hash(display_body, blen, &skel_len);
    uint32_t count = g_pending_next < CCH_PENDING_LINKS ? g_pending_next : CCH_PENDING_LINKS;
    for (uint32_t back = 0; back < count; ++back) {
        const CchPendingLink* p = &g_pending[(g_pending_next - 1 - back) % CCH_PENDING_LINKS];
        if (!p->valid)
            continue;
        if (tick_ms > p->tick_ms && tick_ms - p->tick_ms > CCH_PENDING_TTL_MS)
            continue;
        if (p->skel_hash != skel || p->skel_len != skel_len)
            continue;
        if (p->len >= out_chars)
            continue;
        memcpy(out, p->content, ((size_t)p->len + 1) * sizeof(wchar_t));
        if (out_len)
            *out_len = p->len;
        return 1;
    }
    return 0;
}

static int w_is_digit(wchar_t c)
{
    return c >= L'0' && c <= L'9';
}

static int w_starts(const wchar_t* s, uint32_t len, uint32_t at, const wchar_t* lit)
{
    uint32_t n = (uint32_t)wcslen(lit);
    if (at + n > len)
        return 0;
    return wcsncmp(s + at, lit, n) == 0;
}

static int w_starts_ci(const wchar_t* s, uint32_t len, uint32_t at, const wchar_t* lit)
{
    uint32_t n = (uint32_t)wcslen(lit);
    if (at + n > len)
        return 0;
    for (uint32_t i = 0; i < n; ++i) {
        wchar_t a = s[at + i], b = lit[i];
        if (a >= L'A' && a <= L'Z') a += 32;
        if (b >= L'A' && b <= L'Z') b += 32;
        if (a != b)
            return 0;
    }
    return 1;
}

/* Complete chat lines begin with a colored [HH:MM] followed by </c>. */
static int parse_time_prefix(const wchar_t* s, uint32_t len, wchar_t hhmm[6])
{
    uint32_t i, gt, j, h = 0, m = 0;
    int hd = 0;
    if (!s || len < 18)
        return 0;
    if (!(s[0] == L'<' && (s[1] == L'c' || s[1] == L'C') && s[2] == L'='))
        return 0;
    gt = 3;
    while (gt < len && gt < 40 && s[gt] != L'>' && s[gt] != 0)
        ++gt;
    if (gt >= len || s[gt] != L'>')
        return 0;
    i = gt + 1;
    if (i >= len || s[i] != L'[')
        return 0;
    j = i + 1;
    while (j < len && hd < 2 && w_is_digit(s[j])) {
        h = h * 10 + (uint32_t)(s[j] - L'0');
        ++j; ++hd;
    }
    if (hd < 1 || hd > 2 || j + 6 > len || s[j] != L':' ||
        !w_is_digit(s[j + 1]) || !w_is_digit(s[j + 2]) || s[j + 3] != L']')
        return 0;
    m = (uint32_t)(s[j + 1] - L'0') * 10 + (uint32_t)(s[j + 2] - L'0');
    if (!(s[j + 4] == L'<' && s[j + 5] == L'/' &&
          (s[j + 6] == L'c' || s[j + 6] == L'C') && j + 7 < len && s[j + 7] == L'>'))
        return 0;
    hhmm[0] = (wchar_t)(L'0' + h / 10);
    hhmm[1] = (wchar_t)(L'0' + h % 10);
    hhmm[2] = L':';
    hhmm[3] = (wchar_t)(L'0' + m / 10);
    hhmm[4] = (wchar_t)(L'0' + m % 10);
    hhmm[5] = 0;
    return 1;
}

static int emit_wchar(wchar_t* out, uint32_t cap, uint32_t* pos, wchar_t c)
{
    if (*pos + 1 >= cap)
        return 0;
    out[(*pos)++] = c;
    return 1;
}

uint32_t cch_markup_to_plain(const wchar_t* in, uint32_t in_len,
                             wchar_t* out, uint32_t out_chars)
{
    uint32_t i = 0, pos = 0;
    if (!in || !out || out_chars == 0)
        return 0;
    out[0] = 0;
    if (in_len == 0)
        in_len = (uint32_t)wcslen(in);

    while (i < in_len && in[i] != 0) {
        wchar_t c = in[i];
        if (c == L'<' && i + 1 < in_len) {
            uint32_t j = i + 1;
            while (j < in_len && j - i < 80 && in[j] != 0 && in[j] != L'>')
                ++j;
            if (j < in_len && in[j] == L'>') {
                uint32_t tlen = j - i - 1;
                const wchar_t* tag = in + i + 1;
                /* Line-breaking tags become a newline; all other tags vanish. */
                if ((tlen == 2 && w_starts_ci(tag, tlen, 0, L"br")) ||
                    (tlen == 3 && w_starts_ci(tag, tlen, 0, L"br/"))) {
                    emit_wchar(out, out_chars, &pos, L'\n');
                }
                i = j + 1;
                continue;
            }
        }
        if (c == L'\\' && i + 1 < in_len && in[i + 1] != 0) {
            wchar_t nx = in[i + 1];
            if (nx == L'[' || nx == L']' || nx == L'&' || nx == L'<' ||
                nx == L'>' || nx == L'\\') {
                emit_wchar(out, out_chars, &pos, nx);
                i += 2;
                continue;
            }
        }
        if (c == L'&') {
            if (w_starts(in, in_len, i, L"&amp;")) {
                emit_wchar(out, out_chars, &pos, L'&'); i += 5; continue;
            }
            if (w_starts(in, in_len, i, L"&lt;")) {
                emit_wchar(out, out_chars, &pos, L'<'); i += 4; continue;
            }
            if (w_starts(in, in_len, i, L"&gt;")) {
                emit_wchar(out, out_chars, &pos, L'>'); i += 4; continue;
            }
            if (w_starts(in, in_len, i, L"&quot;")) {
                emit_wchar(out, out_chars, &pos, L'"'); i += 6; continue;
            }
            if (w_starts(in, in_len, i, L"&apos;")) {
                emit_wchar(out, out_chars, &pos, L'\''); i += 6; continue;
            }
            if (w_starts_ci(in, in_len, i, L"&nbsp;")) {
                emit_wchar(out, out_chars, &pos, L' '); i += 6; continue;
            }
            if (w_starts(in, in_len, i, L"&#")) {
                uint32_t j = i + 2;
                int base = 10;
                uint32_t val = 0, digits = 0;
                if (j < in_len && (in[j] == L'x' || in[j] == L'X')) {
                    base = 16;
                    ++j;
                }
                while (j < in_len && digits < 6) {
                    wchar_t d = in[j];
                    int dv = -1;
                    if (d >= L'0' && d <= L'9') dv = d - L'0';
                    else if (base == 16 && d >= L'a' && d <= L'f') dv = d - L'a' + 10;
                    else if (base == 16 && d >= L'A' && d <= L'F') dv = d - L'A' + 10;
                    if (dv < 0 || dv >= base)
                        break;
                    val = val * (uint32_t)base + (uint32_t)dv;
                    ++digits; ++j;
                }
                if (digits > 0 && j < in_len && in[j] == L';' && val > 0 && val <= 0xFFFF) {
                    emit_wchar(out, out_chars, &pos, (wchar_t)val);
                    i = j + 1;
                    continue;
                }
            }
        }
        if (!emit_wchar(out, out_chars, &pos, c))
            break;
        ++i;
    }
    out[pos] = 0;
    /* Trim outer whitespace while keeping interior line breaks. */
    uint32_t begin = 0;
    while (begin < pos && (out[begin] == L' ' || out[begin] == L'\t' ||
                           out[begin] == L'\r' || out[begin] == L'\n'))
        ++begin;
    uint32_t end = pos;
    while (end > begin && (out[end - 1] == L' ' || out[end - 1] == L'\t' ||
                           out[end - 1] == L'\r' || out[end - 1] == L'\n'))
        --end;
    uint32_t final_len = end - begin;
    if (begin > 0)
        memmove(out, out + begin, (size_t)final_len * sizeof(wchar_t));
    out[final_len] = 0;
    return final_len;
}

static uint32_t skip_xml_tag(const wchar_t* s, uint32_t len, uint32_t at)
{
    uint32_t j = at + 1;
    if (at >= len || s[at] != L'<')
        return at;
    while (j < len && j - at < 160 && s[j] != 0 && s[j] != L'>')
        ++j;
    return (j < len && s[j] == L'>') ? j + 1 : at;
}

/*
 * Extract only the message body from a fully decoded rich-text line, matching
 * the old ChatCopy click behavior (timestamp/channel/guild/sender not copied).
 * If no sender wrapper is recognized, the remaining line (after timestamp and
 * channel/guild tags) is the payload.
 */
static uint32_t extract_message_body(const wchar_t* s, uint32_t len,
                                     wchar_t* out, uint32_t out_chars)
{
    uint32_t i = 0;

    if (!s || !out || out_chars == 0 || len == 0)
        return 0;
    out[0] = 0;

    /* <c=#808080>[HH:MM]</c> */
    if (len > 0 && s[0] == L'<')
        i = skip_xml_tag(s, len, i);
    if (i < len && s[i] == L'[') {
        uint32_t j = i + 1;
        while (j < len && s[j] != 0 && s[j] != L']' && j - i < 16)
            ++j;
        if (j < len && s[j] == L']') {
            i = j + 1;
            if (i < len && s[i] == L'<')
                i = skip_xml_tag(s, len, i);
        }
    }
    while (i < len && (s[i] == L' ' || s[i] == L'\t'))
        ++i;

    /* Skip up to two colored bracket tags: channel and guild/group tag. */
    for (int pass = 0; pass < 2; ++pass) {
        uint32_t after;
        const wchar_t* close;
        uint32_t close_at, body_len;
        if (i + 1 >= len || s[i] != L'<' || (s[i + 1] != L'c' && s[i + 1] != L'C'))
            break;
        after = skip_xml_tag(s, len, i);
        close = wcsstr(s + after, L"</c>");
        if (!close)
            break;
        close_at = (uint32_t)(close - s);
        body_len = close_at - after;
        if (body_len >= 2 && s[after] == L'[' && s[close_at - 1] == L']') {
            i = close_at + 4;
            while (i < len && (s[i] == L' ' || s[i] == L'\t'))
                ++i;
            continue;
        }
        break;
    }

    /* Sender wrappers: <a ...>name</a><quote...>：body, or <c>name</c><quote...>：body */
    {
        uint32_t p = i;
        int sender = 0;
        if (p + 1 < len && s[p] == L'<' && (s[p + 1] == L'a' || s[p + 1] == L'c')) {
            int is_a = s[p + 1] == L'a';
            uint32_t q = skip_xml_tag(s, len, p);
            const wchar_t* close = wcsstr(s + q, is_a ? L"</a>" : L"</c>");
            if (close) {
                uint32_t r = (uint32_t)(close - s) + 4;
                for (;;) {
                    if (r < len && (s[r] == L' ' || s[r] == L'\t')) {
                        ++r;
                        continue;
                    }
                    if (r < len && s[r] == L'<') {
                        uint32_t nr = skip_xml_tag(s, len, r);
                        if (nr == r)
                            break;
                        r = nr;
                        continue;
                    }
                    break;
                }
                if (r < len && (s[r] == L'\uff1a' || s[r] == L':')) {
                    p = r + 1;
                    sender = 1;
                }
            }
        }
        /* Intermediate decode pass: <quote>[&SENDER_CODE=]：body */
        if (!sender && p + 1 < len && s[p] == L'<' &&
            w_starts_ci(s, len, p, L"<quote")) {
            uint32_t q = skip_xml_tag(s, len, p);
            if (q + 1 < len && s[q] == L'[' && s[q + 1] == L'&') {
                uint32_t r = q + 2;
                while (r < len && s[r] != 0 && s[r] != L']' && r - q < 256)
                    ++r;
                if (r < len && s[r] == L']') {
                    ++r;
                    while (r < len && (s[r] == L' ' || s[r] == L'\t'))
                        ++r;
                    if (r < len && (s[r] == L'\uff1a' || s[r] == L':')) {
                        p = r + 1;
                        sender = 1;
                    }
                }
            }
        }
        if (!sender)
            p = i;
        while (p < len && (s[p] == L' ' || s[p] == L'\t' ||
                           s[p] == L'\uff1a' || s[p] == L':'))
            ++p;
        return cch_markup_to_plain(s + p, len - p, out, out_chars);
    }
}

static int ring_get_locked(uint64_t seq, CchLine* out)
{
    uint32_t count;
    uint64_t oldest, newest;
    if (!out || seq == 0)
        return 0;
    count = g_write_index < CCH_LINE_RING ? g_write_index : CCH_LINE_RING;
    if (count == 0)
        return 0;
    newest = g_next_seq - 1;
    oldest = newest - count + 1;
    if (seq < oldest || seq > newest)
        return 0;
    *out = g_lines[(g_write_index - count + (uint32_t)(seq - oldest)) % CCH_LINE_RING];
    return 1;
}

void cch_lines_reset(void)
{
    AcquireSRWLockExclusive(&g_lines_lock);
    g_write_index = 0;
    g_next_seq = 1;
    memset(g_pending, 0, sizeof(g_pending));
    g_pending_next = 0;
    memset(g_pins, 0, sizeof(g_pins));
    memset(g_pin_stamp, 0, sizeof(g_pin_stamp));
    g_pin_clock = 0;
    ReleaseSRWLockExclusive(&g_lines_lock);
}

int cch_lines_consider_ex(const wchar_t* markup, uint32_t len, uint64_t tick_ms,
                          uint64_t* out_seq, uint32_t obj_id, uint64_t obj_ptr)
{
    wchar_t hhmm[6];
    wchar_t plain[CCH_LINE_MAX];
    wchar_t body[CCH_LINE_MAX];
    uint32_t plen;
    uint32_t blen;
    uint32_t count;
    uint64_t seq;
    uint64_t h;
    int is_intermediate;
    int has_raw_link;

    if (!markup || len == 0)
        return 0;
    if (!parse_time_prefix(markup, len, hhmm))
        return 0;
    /*
     * Intermediate pass: player/NPC names (and message chat links) are still
     * raw [&...] codes. Keep its message body as the preferred copy payload
     * for the final display pass that follows.
     */
    /*
     * Raw [&...] chat links only exist in an intermediate decode pass. The
     * final pass renders them as item/skill/waypoint names. Caching every raw
     * pass keeps those entries out of the line ring (which would otherwise
     * churn twice as fast) and provides the raw code for copy/paste.
     */
    has_raw_link = wcsstr(markup, L"[&") != NULL;
    /* A raw sender link (<quote>[&sender=]) is only the intermediate pass.
       Other raw [&...] occurrences can also appear in a final visible line
       (for example an unresolved/truncated link), so cache them but still
       store that line instead of dropping it. */
    is_intermediate = wcsstr(markup, L"<quote>[&") != NULL;
    if (has_raw_link) {
        wchar_t raw_body[CCH_LINE_MAX];
        uint32_t raw_len = extract_message_body(markup, len, raw_body, CCH_LINE_MAX);
        if (raw_len > 0) {
            AcquireSRWLockExclusive(&g_lines_lock);
            cache_pending_locked(raw_body, raw_len, tick_ms);
            ReleaseSRWLockExclusive(&g_lines_lock);
        }
    }
    if (is_intermediate)
        return 0;
    plen = cch_markup_to_plain(markup, len, plain, CCH_LINE_MAX);
    if (plen < 7)
        return 0;
    blen = extract_message_body(markup, len, body, CCH_LINE_MAX);
    if (blen == 0) {
        memcpy(body, plain, ((size_t)plen + 1) * sizeof(wchar_t));
        blen = plen;
    }
    if (out_seq)
        *out_seq = 0;
    h = hash_text(plain);

    AcquireSRWLockExclusive(&g_lines_lock);
    count = g_write_index < CCH_LINE_RING ? g_write_index : CCH_LINE_RING;
    /*
     * Keep only one copy of a line. The game re-decodes the same visible
     * backlog for different tabs / redraws, often seconds apart; a short time
     * window misses those duplicates. Duplicate copies within the 512-line
     * window always carry the same text, so collapsing them is safe for copy.
     */
    for (uint32_t back = 0; back < count; ++back) {
        const CchLine* e = &g_lines[(g_write_index - 1 - back) % CCH_LINE_RING];
        if (obj_ptr != 0 && e->obj_ptr == obj_ptr && e->obj_id == obj_id) {
            /* Same game UI entry re-decoded (tab switch / redraw). */
            ReleaseSRWLockExclusive(&g_lines_lock);
            return 0;
        }
        if (obj_ptr != 0)
            continue;
        if (e->hash == h && e->len == plen &&
            memcmp(e->text, plain, (size_t)plen * sizeof(wchar_t)) == 0) {
            ReleaseSRWLockExclusive(&g_lines_lock);
            return 0;
        }
    }
    /*
     * Prefer the message body captured from the intermediate pass (raw chat
     * codes). If no matching intermediate is currently cached, re-use the
     * already stored content for an identical final display line.
     */
    {
        wchar_t raw_body[CCH_LINE_MAX];
        uint32_t raw_len = 0;
        if (lookup_pending_locked(body, blen, tick_ms, raw_body, CCH_LINE_MAX, &raw_len)) {
            memcpy(body, raw_body, ((size_t)raw_len + 1) * sizeof(wchar_t));
            blen = raw_len;
        } else {
            for (uint32_t back = 0; back < count; ++back) {
                const CchLine* e = &g_lines[(g_write_index - 1 - back) % CCH_LINE_RING];
                if (e->hash == h && e->len == plen &&
                    memcmp(e->text, plain, (size_t)plen * sizeof(wchar_t)) == 0) {
                    memcpy(body, e->content, ((size_t)e->content_len + 1) * sizeof(wchar_t));
                    blen = e->content_len;
                    break;
                }
            }
        }
    }
    seq = g_next_seq++;
    CchLine* slot = &g_lines[g_write_index % CCH_LINE_RING];
    slot->seq = seq;
    slot->tick_ms = tick_ms;
    slot->hash = h;
    slot->obj_ptr = obj_ptr;
    slot->len = plen;
    slot->content_len = blen;
    slot->obj_id = obj_id;
    slot->obj_reserved = 0;
    memcpy(slot->text, plain, ((size_t)plen + 1) * sizeof(wchar_t));
    memcpy(slot->content, body, ((size_t)blen + 1) * sizeof(wchar_t));
    ++g_write_index;
    if (out_seq)
        *out_seq = seq;
    ReleaseSRWLockExclusive(&g_lines_lock);
    return 1;
}

int cch_lines_consider(const wchar_t* markup, uint32_t len, uint64_t tick_ms,
                       uint64_t* out_seq)
{
    return cch_lines_consider_ex(markup, len, tick_ms, out_seq, 0xFFFFFFFFu, 0);
}

uint32_t cch_lines_meta_tail(CchLineMeta* out, uint32_t max_entries)
{
    uint32_t count, n = 0, ring_cap;
    uint32_t oldest_idx;
    if (!out || max_entries == 0)
        return 0;
    AcquireSRWLockShared(&g_lines_lock);
    count = g_write_index < CCH_LINE_RING ? g_write_index : CCH_LINE_RING;
    /* Reserve room for pinned visible rows in the caller's output buffer. */
    ring_cap = max_entries > CCH_PIN_MAX ? max_entries - CCH_PIN_MAX : max_entries;
    if (count > ring_cap)
        n = ring_cap;
    else
        n = count;
    oldest_idx = g_write_index - n;
    for (uint32_t i = 0; i < n; ++i) {
        const CchLine* e = &g_lines[(oldest_idx + i) % CCH_LINE_RING];
        out[i].seq = e->seq;
        out[i].obj_ptr = e->obj_ptr;
        out[i].obj_id = e->obj_id;
        out[i].reserved = 0;
    }
    /*
     * Merge pinned visible lines that have already fallen out of the ring.
     * Keep the result ordered by seq (oldest first) so the overlay's
     * newest-first scan still prefers fresh bindings for the same row.
     */
    for (uint32_t p = 0; p < CCH_PIN_MAX; ++p) {
        uint64_t pseq = g_pins[p].seq;
        uint32_t lo = 0, hi = n, pos;
        CchLineMeta* m;
        if (pseq == 0)
            continue;
        while (lo < hi) {
            uint32_t mid = lo + (hi - lo) / 2;
            if (out[mid].seq < pseq) lo = mid + 1;
            else hi = mid;
        }
        pos = lo;
        if (pos < n && out[pos].seq == pseq)
            continue;
        if (n >= max_entries)
            continue;
        if (n > pos)
            memmove(&out[pos + 1], &out[pos], (size_t)(n - pos) * sizeof(*out));
        m = &out[pos];
        m->seq = pseq;
        m->obj_ptr = g_pins[p].obj_ptr;
        m->obj_id = g_pins[p].obj_id;
        m->reserved = 0;
        ++n;
    }
    ReleaseSRWLockShared(&g_lines_lock);
    return n;
}

uint32_t cch_lines_count(void)
{
    uint32_t n;
    AcquireSRWLockShared(&g_lines_lock);
    n = g_write_index < CCH_LINE_RING ? g_write_index : CCH_LINE_RING;
    ReleaseSRWLockShared(&g_lines_lock);
    return n;
}

uint64_t cch_lines_newest_seq(void)
{
    uint64_t s;
    AcquireSRWLockShared(&g_lines_lock);
    s = g_write_index ? g_next_seq - 1 : 0;
    ReleaseSRWLockShared(&g_lines_lock);
    return s;
}

void cch_lines_pin(uint64_t seq)
{
    int empty_slot = -1;
    uint32_t victim = 0;
    uint64_t victim_stamp = ~0ULL;
    CchLine tmp;
    if (seq == 0)
        return;
    AcquireSRWLockExclusive(&g_lines_lock);
    for (int i = 0; i < CCH_PIN_MAX; ++i) {
        if (g_pins[i].seq == seq) {
            g_pin_stamp[i] = ++g_pin_clock;
            ReleaseSRWLockExclusive(&g_lines_lock);
            return;
        }
        if (g_pins[i].seq == 0 && empty_slot < 0)
            empty_slot = i;
        if (g_pin_stamp[i] < victim_stamp) {
            victim_stamp = g_pin_stamp[i];
            victim = (uint32_t)i;
        }
    }
    if (!ring_get_locked(seq, &tmp)) {
        ReleaseSRWLockExclusive(&g_lines_lock);
        return;
    }
    if (empty_slot >= 0)
        victim = (uint32_t)empty_slot;
    g_pins[victim] = tmp;
    g_pin_stamp[victim] = ++g_pin_clock;
    ReleaseSRWLockExclusive(&g_lines_lock);
}

int cch_lines_get(uint64_t seq, CchLine* out)
{
    if (!out || seq == 0)
        return 0;
    AcquireSRWLockShared(&g_lines_lock);
    for (int i = 0; i < CCH_PIN_MAX; ++i) {
        if (g_pins[i].seq == seq) {
            *out = g_pins[i];
            ReleaseSRWLockShared(&g_lines_lock);
            return 1;
        }
    }
    if (!ring_get_locked(seq, out)) {
        ReleaseSRWLockShared(&g_lines_lock);
        return 0;
    }
    ReleaseSRWLockShared(&g_lines_lock);
    return 1;
}

int cch_lines_tail(CchLine* out, int max_entries)
{
    uint32_t count, take;
    uint32_t start;
    if (!out || max_entries <= 0)
        return 0;
    AcquireSRWLockShared(&g_lines_lock);
    count = g_write_index < CCH_LINE_RING ? g_write_index : CCH_LINE_RING;
    take = count < (uint32_t)max_entries ? count : (uint32_t)max_entries;
    start = g_write_index - take;
    for (uint32_t i = 0; i < take; ++i)
        out[i] = g_lines[(start + i) % CCH_LINE_RING];
    ReleaseSRWLockShared(&g_lines_lock);
    return (int)take;
}
