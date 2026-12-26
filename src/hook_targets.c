#define WIN32_LEAN_AND_MEAN
#include "hook_targets.h"

#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <inttypes.h>

#include "detour.h"
#include "lines.h"
#include "stub.h"

#ifndef CCH_DEBUG_LOG_DEFAULT
#define CCH_DEBUG_LOG_DEFAULT 0
#endif

static const uint8_t kCallbackOriginal[5] = {0x48, 0x89, 0x6C, 0x24, 0x10};

static CchDetour g_det_callback;
static volatile LONG g_hooks_installed = 0;
static volatile LONG g_debug_log = CCH_DEBUG_LOG_DEFAULT;
static wchar_t g_log_path[MAX_PATH * 2];
static HANDLE g_log_file = INVALID_HANDLE_VALUE;
static SRWLOCK g_log_lock = SRWLOCK_INIT;
static char g_log_line[24576];
static char g_log_utf8[8192];
static wchar_t g_last_error[256];
static volatile LONG g_dbg_calls = 0;
static volatile LONG g_dbg_len = 0;
static volatile LONG g_dbg_prefix = 0;
static volatile LONG g_dbg_ok = 0;

static void set_last_error_text(const char* text)
{
    if (!text)
        text = "";
    MultiByteToWideChar(CP_UTF8, 0, text, -1, g_last_error,
                        (int)(sizeof(g_last_error) / sizeof(g_last_error[0])));
    g_last_error[(sizeof(g_last_error) / sizeof(g_last_error[0])) - 1] = 0;
}

static uint32_t safe_read_wstr(uint64_t addr, wchar_t* dst, uint32_t max_chars)
{
    uint32_t total = 0;
    if (!dst || max_chars == 0)
        return 0;
    dst[0] = 0;
    if (addr < 0x10000ULL)
        return 0;
    while (total + 1 < max_chars) {
        uintptr_t cur = (uintptr_t)(addr + (uint64_t)total * sizeof(wchar_t));
        size_t page_left = 4096 - (cur & 0xfff);
        uint32_t chunk_chars = (uint32_t)(page_left / sizeof(wchar_t));
        SIZE_T got = 0;
        if (chunk_chars == 0)
            break;
        if (chunk_chars > max_chars - 1 - total)
            chunk_chars = max_chars - 1 - total;
        if (!ReadProcessMemory(GetCurrentProcess(), (const void*)cur, dst + total,
                               (SIZE_T)chunk_chars * sizeof(wchar_t), &got) ||
            got == 0)
            break;
        /* A partial page read is still usable up to the bytes we received. */
        uint32_t got_chars = (uint32_t)(got / sizeof(wchar_t));
        for (uint32_t i = 0; i < got_chars; ++i) {
            if (dst[total + i] == 0)
                return total + i;
        }
        total += got_chars;
        if (got_chars < chunk_chars)
            break;
    }
    dst[total] = 0;
    return total;
}

static void jappend(char* out, size_t cap, size_t* pos, const char* fmt, ...)
{
    va_list ap;
    int n;
    if (*pos >= cap)
        return;
    va_start(ap, fmt);
    n = vsnprintf(out + *pos, cap - *pos, fmt, ap);
    va_end(ap);
    if (n < 0) {
        *pos = cap;
        return;
    }
    if ((size_t)n >= cap - *pos)
        *pos = cap;
    else
        *pos += (size_t)n;
}

static void jappend_wtext(char* out, size_t cap, size_t* pos, const wchar_t* text,
                          uint32_t len)
{
    int n = 0;
    if (text && len) {
        n = WideCharToMultiByte(CP_UTF8, 0, text, (int)len, g_log_utf8,
                                (int)sizeof(g_log_utf8) - 1, NULL, NULL);
        if (n < 0)
            n = 0;
    }
    jappend(out, cap, pos, "%s", "\"");
    for (int i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)g_log_utf8[i];
        if (c == '\"')
            jappend(out, cap, pos, "%s", "\\\"");
        else if (c == '\\')
            jappend(out, cap, pos, "%s", "\\\\");
        else if (c == '\b')
            jappend(out, cap, pos, "%s", "\\b");
        else if (c == '\f')
            jappend(out, cap, pos, "%s", "\\f");
        else if (c == '\n')
            jappend(out, cap, pos, "%s", "\\n");
        else if (c == '\r')
            jappend(out, cap, pos, "%s", "\\r");
        else if (c == '\t')
            jappend(out, cap, pos, "%s", "\\t");
        else if (c < 0x20)
            jappend(out, cap, pos, "\\u%04x", (unsigned)c);
        else
            jappend(out, cap, pos, "%c", (char)c);
    }
    jappend(out, cap, pos, "%s", "\"");
}

static void log_line(const CchLine* ln)
{
    SYSTEMTIME st;
    size_t pos = 0;

    if (!g_debug_log || !ln)
        return;
    AcquireSRWLockExclusive(&g_log_lock);
    if (g_log_file == INVALID_HANDLE_VALUE) {
        ReleaseSRWLockExclusive(&g_log_lock);
        return;
    }
    GetLocalTime(&st);
    jappend(g_log_line, sizeof(g_log_line), &pos,
            "{\"kind\":\"line\",\"seq\":%" PRIu64 ",\"tick_ms\":%" PRIu64 ","
            "\"wall\":\"%04u-%02u-%02uT%02u:%02u:%02u.%03u\",\"len\":%u,\"text\":",
            ln->seq, ln->tick_ms, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
            st.wSecond, st.wMilliseconds, ln->len);
    jappend_wtext(g_log_line, sizeof(g_log_line), &pos, ln->text, ln->len);
    jappend(g_log_line, sizeof(g_log_line), &pos, "%s", "}\n");
    if (pos > 0 && pos < sizeof(g_log_line)) {
        DWORD written = 0;
        WriteFile(g_log_file, g_log_line, (DWORD)pos, &written, NULL);
    }
    ReleaseSRWLockExclusive(&g_log_lock);
}

static void log_callstack(uint64_t seq, uint64_t context, const uint64_t* stack_args)
{
    size_t pos = 0;
    const uint64_t* orig_rsp;
    uint32_t ctx_id = 0;
    uint64_t ctx_arg = 0;
    unsigned char ctx_bytes[0x40];
    int have_ctx = 0;
    uint64_t obj = 0;
    unsigned char obj_bytes[0x48];
    int have_obj = 0;
    if (!g_debug_log || !stack_args)
        return;
    if (context >= 0x10000ULL) {
        SIZE_T got = 0;
        if (ReadProcessMemory(GetCurrentProcess(), (const void*)context, ctx_bytes,
                              sizeof(ctx_bytes), &got) && got == sizeof(ctx_bytes)) {
            ctx_id = *(const uint32_t*)(ctx_bytes + 0x30);
            ctx_arg = *(const uint64_t*)(ctx_bytes + 0x38);
            have_ctx = 1;
        }
    }
    if (have_ctx) {
        HMODULE main_mod = GetModuleHandleW(L"Gw2-64.exe");
        if (main_mod) {
            uint8_t* base = (uint8_t*)main_mod;
            uint64_t reg_ptr = 0;
            uint32_t reg_count = 0;
            SIZE_T got = 0;
            if (ReadProcessMemory(GetCurrentProcess(), base + 0x2bc6ec8, &reg_ptr, 8, &got) &&
                got == 8 && reg_ptr &&
                ReadProcessMemory(GetCurrentProcess(), base + 0x2bc6ed4, &reg_count, 4, &got) &&
                got == 4 && ctx_id < reg_count) {
                if (ReadProcessMemory(GetCurrentProcess(), (const void*)(uintptr_t)(reg_ptr + (uint64_t)ctx_id * 8),
                                      &obj, 8, &got) && got == 8 && obj) {
                    if (ReadProcessMemory(GetCurrentProcess(), (const void*)(uintptr_t)obj, obj_bytes,
                                          sizeof(obj_bytes), &got) && got == sizeof(obj_bytes))
                        have_obj = 1;
                }
            }
        }
    }
    orig_rsp = stack_args - 5;
    AcquireSRWLockExclusive(&g_log_lock);
    if (g_log_file == INVALID_HANDLE_VALUE) {
        ReleaseSRWLockExclusive(&g_log_lock);
        return;
    }
    jappend(g_log_line, sizeof(g_log_line), &pos,
            "{\"kind\":\"callstack\",\"seq\":%" PRIu64 ",\"ctx\":\"0x%" PRIx64
            "\",\"ctx_id\":%u,\"ctx_arg\":\"0x%" PRIx64 "\",\"words\":[",
            seq, context, ctx_id, ctx_arg);
    for (int i = 0; i < 20; ++i)
        jappend(g_log_line, sizeof(g_log_line), &pos, "%s\"0x%" PRIx64 "\"",
                i ? "," : "", orig_rsp[i]);
    jappend(g_log_line, sizeof(g_log_line), &pos, "],\"ctxhex\":\"");
    if (have_ctx) {
        for (int i = 0; i < (int)sizeof(ctx_bytes); ++i)
            jappend(g_log_line, sizeof(g_log_line), &pos, "%02x", (unsigned)ctx_bytes[i]);
    }
    jappend(g_log_line, sizeof(g_log_line), &pos, "\",\"obj\":\"0x%" PRIx64 "\",\"objhex\":\"", obj);
    if (have_obj) {
        for (int i = 0; i < (int)sizeof(obj_bytes); ++i)
            jappend(g_log_line, sizeof(g_log_line), &pos, "%02x", (unsigned)obj_bytes[i]);
    }
    jappend(g_log_line, sizeof(g_log_line), &pos, "%s", "\"}\n");
    if (pos > 0 && pos < sizeof(g_log_line)) {
        DWORD written = 0;
        WriteFile(g_log_file, g_log_line, (DWORD)pos, &written, NULL);
    }
    ReleaseSRWLockExclusive(&g_log_lock);
}

static void log_note(const char* kind, const char* message)
{
    SYSTEMTIME st;
    char line[1024];
    int n;
    if (!g_debug_log)
        return;
    AcquireSRWLockExclusive(&g_log_lock);
    if (g_log_file == INVALID_HANDLE_VALUE) {
        ReleaseSRWLockExclusive(&g_log_lock);
        return;
    }
    GetLocalTime(&st);
    n = snprintf(line, sizeof(line),
                 "{\"kind\":\"%s\",\"wall\":\"%04u-%02u-%02uT%02u:%02u:%02u.%03u\","
                 "\"message\":\"%s\"}\n", kind, st.wYear, st.wMonth, st.wDay,
                 st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, message ? message : "");
    if (n > 0)
        WriteFile(g_log_file, line, (DWORD)n, NULL, NULL);
    ReleaseSRWLockExclusive(&g_log_lock);
}

static void log_reject(const wchar_t* text, uint32_t len)
{
    size_t pos = 0;
    if (!g_debug_log)
        return;
    AcquireSRWLockExclusive(&g_log_lock);
    if (g_log_file == INVALID_HANDLE_VALUE) {
        ReleaseSRWLockExclusive(&g_log_lock);
        return;
    }
    jappend(g_log_line, sizeof(g_log_line), &pos, "{\"kind\":\"reject\",\"len\":%u,\"text\":", len);
    jappend_wtext(g_log_line, sizeof(g_log_line), &pos, text, len);
    jappend(g_log_line, sizeof(g_log_line), &pos, "%s", "}\n");
    if (pos > 0 && pos < sizeof(g_log_line)) {
        DWORD written = 0;
        WriteFile(g_log_file, g_log_line, (DWORD)pos, &written, NULL);
    }
    ReleaseSRWLockExclusive(&g_log_lock);
}

static int build_default_log_path(wchar_t* out, size_t out_chars)
{
    wchar_t module_path[MAX_PATH];
    DWORD n;
    HMODULE self = NULL;

    if (!out || out_chars < 16)
        return 0;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)(uintptr_t)&cch_hooks_install, &self))
        return 0;
    n = GetModuleFileNameW(self, module_path, (DWORD)(sizeof(module_path) / sizeof(module_path[0])));
    if (n == 0 || n >= sizeof(module_path) / sizeof(module_path[0]))
        return 0;
    for (DWORD i = n; i > 0; --i) {
        if (module_path[i - 1] == L'\\' || module_path[i - 1] == L'/') {
            module_path[i] = 0;
            break;
        }
    }
    if (wcslen(module_path) + wcslen(L"capture.jsonl") + 1 > out_chars)
        return 0;
    wcscpy(out, module_path);
    wcscat(out, L"capture.jsonl");
    return 1;
}

static int open_log_file(char* err, size_t errlen)
{
    wchar_t path[MAX_PATH * 2];

    if (!g_debug_log)
        return 1;
    AcquireSRWLockExclusive(&g_log_lock);
    if (g_log_path[0])
        wcscpy(path, g_log_path);
    else if (!build_default_log_path(path, sizeof(path) / sizeof(path[0]))) {
        ReleaseSRWLockExclusive(&g_log_lock);
        snprintf(err, errlen, "cannot build default log path");
        return 0;
    }
    g_log_file = CreateFileW(path, FILE_APPEND_DATA,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                             OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (g_log_file == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        ReleaseSRWLockExclusive(&g_log_lock);
        snprintf(err, errlen, "cannot open capture log (error %lu)", e);
        return 0;
    }
    ReleaseSRWLockExclusive(&g_log_lock);
    return 1;
}

static void close_log_file(void)
{
    HANDLE h;
    AcquireSRWLockExclusive(&g_log_lock);
    h = g_log_file;
    g_log_file = INVALID_HANDLE_VALUE;
    ReleaseSRWLockExclusive(&g_log_lock);
    if (h != INVALID_HANDLE_VALUE)
        CloseHandle(h);
}

static int read_context_binding(uint64_t context, uint32_t* out_id, uint64_t* out_obj)
{
    uint32_t id = 0;
    uint64_t obj = 0;
    SIZE_T got = 0;
    HMODULE main_mod;
    uint8_t* base;
    uint64_t reg_ptr = 0;
    uint32_t reg_count = 0;
    if (context < 0x10000ULL || !out_id || !out_obj)
        return 0;
    if (!ReadProcessMemory(GetCurrentProcess(), (const void*)(uintptr_t)(context + 0x30),
                           &id, 4, &got) || got != 4)
        return 0;
    main_mod = GetModuleHandleW(L"Gw2-64.exe");
    if (!main_mod)
        return 0;
    base = (uint8_t*)main_mod;
    if (!ReadProcessMemory(GetCurrentProcess(), base + 0x2bc6ec8, &reg_ptr, 8, &got) ||
        got != 8 || !reg_ptr)
        return 0;
    if (!ReadProcessMemory(GetCurrentProcess(), base + 0x2bc6ed4, &reg_count, 4, &got) ||
        got != 4 || id >= reg_count)
        return 0;
    if (!ReadProcessMemory(GetCurrentProcess(),
                           (const void*)(uintptr_t)(reg_ptr + (uint64_t)id * 8),
                           &obj, 8, &got) || got != 8 || !obj)
        return 0;
    *out_id = id;
    *out_obj = obj;
    return 1;
}

__attribute__((noinline))
void cch_on_decoded_text(uint64_t context, uint64_t text_ptr, uint64_t a3,
                         uint64_t a4, const uint64_t* stack_args)
{
    wchar_t markup[CCH_LINE_MAX];
    uint32_t len;
    uint64_t seq = 0;
    uint32_t obj_id = 0xFFFFFFFFu;
    uint64_t obj_ptr = 0;
    (void)context;
    (void)a3;
    (void)a4;
    (void)stack_args;

    if (g_debug_log)
        InterlockedIncrement(&g_dbg_calls);
    if (!g_hooks_installed || text_ptr < 0x10000ULL)
        return;
    len = safe_read_wstr(text_ptr, markup, CCH_LINE_MAX - 1);
    if (len < 18)
        return;
    if (g_debug_log)
        InterlockedIncrement(&g_dbg_len);
    /* Cheap prefilter before taking the line-store lock. */
    if (!(markup[0] == L'<' && (markup[1] == L'c' || markup[1] == L'C') &&
          markup[2] == L'='))
        return;
    if (g_debug_log)
        InterlockedIncrement(&g_dbg_prefix);
    if (!read_context_binding(context, &obj_id, &obj_ptr)) {
        obj_id = 0xFFFFFFFFu;
        obj_ptr = 0;
    }
    if (!cch_lines_consider_ex(markup, len, GetTickCount64(), &seq, obj_id, obj_ptr)) {
        log_reject(markup, len);
        return;
    }
    if (g_debug_log)
        InterlockedIncrement(&g_dbg_ok);
    if (g_debug_log) {
        log_callstack(seq, context, stack_args);
        CchLine* ln = (CchLine*)malloc(sizeof(CchLine));
        if (ln) {
            if (cch_lines_get(seq, ln))
                log_line(ln);
            free(ln);
        }
    }
}

int cch_hooks_install(char* err, size_t errlen)
{
    HMODULE main_mod;
    uint8_t* site;
    uint8_t* resume;
    uint8_t* stub;
    size_t stub_len;
    char stage_err[256];

    if (err && errlen)
        err[0] = 0;
    stage_err[0] = 0;
    if (g_hooks_installed)
        return 1;
    cch_lines_reset();

    main_mod = GetModuleHandleW(L"Gw2-64.exe");
    if (!main_mod) {
        snprintf(stage_err, sizeof(stage_err), "Gw2-64.exe is not the main module");
        goto fail;
    }
    if (!open_log_file(stage_err, sizeof(stage_err)))
        goto fail;

    site = (uint8_t*)main_mod + CCH_RVA_CALLBACK_PATCH;
    resume = (uint8_t*)main_mod + CCH_RVA_CALLBACK_RESUME;
    stub = (uint8_t*)cch_alloc_exec_near(site, 0x1000);
    if (!stub) {
        snprintf(stage_err, sizeof(stage_err),
                 "cannot allocate near trampoline for decoded-text callback");
        goto fail;
    }
    stub_len = cch_build_stub(stub, 0x1000, CCH_STUB_APPEND,
                              (void*)&cch_on_decoded_text, kCallbackOriginal, resume);
    if (!stub_len) {
        snprintf(stage_err, sizeof(stage_err), "cannot build decoded-text callback stub");
        goto fail;
    }
    FlushInstructionCache(GetCurrentProcess(), stub, stub_len);

    g_hooks_installed = 1;
    if (!cch_patch5(&g_det_callback, "decoded-text callback+5", site, kCallbackOriginal,
                    stub, stage_err, sizeof(stage_err))) {
        g_hooks_installed = 0;
        goto fail;
    }
    log_note("session", "decoded-text callback hook installed");
    return 1;

fail:
    if (err && errlen)
        snprintf(err, errlen, "%s", stage_err[0] ? stage_err : "unknown error");
    set_last_error_text(stage_err[0] ? stage_err : "unknown error");
    if (stage_err[0])
        log_note("session-error", stage_err);
    g_hooks_installed = 0;
    if (g_det_callback.installed) {
        char e2[128];
        cch_unpatch5(&g_det_callback, g_det_callback.stub, e2, sizeof(e2));
    }
    close_log_file();
    return 0;
}

int cch_hooks_uninstall(char* err, size_t errlen)
{
    char e1[160] = "";
    int ok = 1;

    if (err && errlen)
        err[0] = 0;
    if (!g_hooks_installed && !g_det_callback.installed)
        return 1;

    g_hooks_installed = 0;
    if (g_det_callback.installed) {
        if (!cch_unpatch5(&g_det_callback, g_det_callback.stub, e1, sizeof(e1))) {
            ok = 0;
            if (err && errlen)
                snprintf(err, errlen, "%s", e1);
            set_last_error_text(e1);
        }
    }
    if (!ok)
        return 0;
    log_note("session", "decoded-text callback hook removed");
    close_log_file();
    return 1;
}

int cch_hooks_installed(void)
{
    return g_hooks_installed ? 1 : 0;
}

void cch_hooks_set_log_path(const wchar_t* path)
{
    AcquireSRWLockExclusive(&g_log_lock);
    if (!path || !path[0]) {
        g_log_path[0] = 0;
    } else {
        wcsncpy(g_log_path, path, (sizeof(g_log_path) / sizeof(g_log_path[0])) - 1);
        g_log_path[(sizeof(g_log_path) / sizeof(g_log_path[0])) - 1] = 0;
    }
    ReleaseSRWLockExclusive(&g_log_lock);
}

void cch_hooks_set_debug_log(int on)
{
    g_debug_log = on ? 1 : 0;
}

const wchar_t* cch_hooks_last_error(void)
{
    return g_last_error;
}

long cch_hooks_debug_count(int slot)
{
    switch (slot) {
    case 0: return g_dbg_calls;
    case 1: return g_dbg_len;
    case 2: return g_dbg_prefix;
    case 3: return g_dbg_ok;
    default: return -1;
    }
}
