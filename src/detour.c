#define WIN32_LEAN_AND_MEAN
#include "detour.h"

#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

typedef struct CchMemAddressRequirements {
    void* lowest;
    void* highest;
    size_t alignment;
} CchMemAddressRequirements;

typedef struct CchMemExtendedParameter {
    uint64_t type_word;
    uint64_t value;
} CchMemExtendedParameter;

typedef void* (WINAPI* CchVirtualAlloc2Fn)(HANDLE, void*, size_t, DWORD, DWORD,
                                            CchMemExtendedParameter*, ULONG);

static int fits_rel32(const void* from_site, const void* dest)
{
    int64_t delta = (int64_t)(uintptr_t)dest - ((int64_t)(uintptr_t)from_site + 5);
    return delta >= INT32_MIN && delta <= INT32_MAX;
}

void* cch_alloc_exec_near(void* near_site, size_t size)
{
    uintptr_t site = (uintptr_t)near_site;
    uintptr_t low, high, base;
    void* r;
    CchVirtualAlloc2Fn va2;

    if (size == 0)
        size = 0x1000;
    size = (size + 0xfff) & ~(size_t)0xfff;

    low = (site > 0x70000000ULL) ? site - 0x70000000ULL : 0x10000ULL;
    high = (site <= 0x00007FFFFFFEFFFFULL - 0x70000000ULL) ? site + 0x70000000ULL
                                                            : 0x00007FFFFFFEFFFFULL;
    low = (low + 0xffffULL) & ~0xffffULL;
    high &= ~0xffffULL;

    va2 = (CchVirtualAlloc2Fn)(uintptr_t)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "VirtualAlloc2");
    if (!va2)
        va2 = (CchVirtualAlloc2Fn)(uintptr_t)GetProcAddress(GetModuleHandleW(L"kernelbase.dll"), "VirtualAlloc2");
    if (va2) {
        CchMemAddressRequirements req;
        CchMemExtendedParameter param;
        req.lowest = (void*)low;
        req.highest = (void*)high;
        req.alignment = 0;
        param.type_word = 1; /* MemAddressRequirements */
        param.value = (uint64_t)(uintptr_t)&req;
        r = va2(GetCurrentProcess(), NULL, size, MEM_RESERVE | MEM_COMMIT,
                PAGE_EXECUTE_READWRITE, &param, 1);
        if (r) {
            if (fits_rel32(near_site, r))
                return r;
            VirtualFree(r, 0, MEM_RELEASE);
        }
    }

    base = site & ~(uintptr_t)0xffff;
    for (uint64_t step = 1; step < 0x7000ULL; ++step) {
        uintptr_t up = base + (uintptr_t)(step << 16);
        uintptr_t down = base - (uintptr_t)(step << 16);
        if (up >= low && up < high) {
            r = VirtualAlloc((void*)up, size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (r) {
                if (fits_rel32(near_site, r))
                    return r;
                VirtualFree(r, 0, MEM_RELEASE);
            }
        }
        if (down >= low && down + size < high) {
            r = VirtualAlloc((void*)down, size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (r) {
                if (fits_rel32(near_site, r))
                    return r;
                VirtualFree(r, 0, MEM_RELEASE);
            }
        }
    }
    return NULL;
}

void cch_free_exec(void* ptr)
{
    if (ptr)
        VirtualFree(ptr, 0, MEM_RELEASE);
}

static int collect_other_threads(DWORD pid, HANDLE** out, size_t* out_count, char* err, size_t errlen)
{
    HANDLE snap;
    THREADENTRY32 te;
    HANDLE* list = NULL;
    size_t count = 0, cap = 0;
    DWORD me = GetCurrentThreadId();

    *out = NULL;
    *out_count = 0;
    snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        snprintf(err, errlen, "CreateToolhelp32Snapshot failed: %lu", GetLastError());
        return 0;
    }
    te.dwSize = sizeof(te);
    if (Thread32First(snap, &te)) {
        do {
            if (te.th32OwnerProcessID != pid || te.th32ThreadID == me)
                continue;
            if (count == cap) {
                size_t ncap = cap ? cap * 2 : 256;
                HANDLE* nl = (HANDLE*)realloc(list, ncap * sizeof(HANDLE));
                if (!nl) {
                    CloseHandle(snap);
                    free(list);
                    snprintf(err, errlen, "out of memory listing threads");
                    return 0;
                }
                list = nl;
                cap = ncap;
            }
            HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
            if (h)
                list[count++] = h;
        } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
    *out = list;
    *out_count = count;
    return 1;
}

static void resume_and_close(HANDLE* list, size_t count)
{
    for (size_t i = 0; i < count; ++i)
        ResumeThread(list[i]);
    for (size_t i = 0; i < count; ++i)
        CloseHandle(list[i]);
    free(list);
}

static int suspend_all(HANDLE* list, size_t count)
{
    size_t done = 0;
    for (; done < count; ++done) {
        if (SuspendThread(list[done]) == (DWORD)-1)
            break;
    }
    if (done != count) {
        for (size_t i = 0; i < done; ++i)
            ResumeThread(list[i]);
        return 0;
    }
    return 1;
}

static void fmt_bytes(char* out, size_t outlen, const uint8_t* p, size_t n)
{
    size_t pos = 0;
    for (size_t i = 0; i < n && pos + 4 < outlen; ++i)
        pos += (size_t)snprintf(out + pos, outlen - pos, "%02x", p[i]);
}

int cch_patch5(CchDetour* d, const char* name, void* site,
               const uint8_t expected[5], void* dest,
               char* err, size_t errlen)
{
    HANDLE* threads = NULL;
    size_t nthreads = 0;
    DWORD oldprot = 0;
    uint8_t patch[5];
    int64_t delta;
    MEMORY_BASIC_INFORMATION mbi;

    if (err && errlen)
        err[0] = 0;
    if (!d || !site || !expected || !dest) {
        snprintf(err, errlen, "invalid argument");
        return 0;
    }
    memset(d, 0, sizeof(*d));
    snprintf(d->name, sizeof(d->name), "%s", name ? name : "hook");
    d->site = (uint8_t*)site;

    if (!fits_rel32(site, dest)) {
        snprintf(err, errlen, "hook destination is not rel32-reachable");
        return 0;
    }
    if (VirtualQuery(site, &mbi, sizeof(mbi)) == 0) {
        snprintf(err, errlen, "VirtualQuery failed: %lu", GetLastError());
        return 0;
    }
    if ((((uintptr_t)site) & 0xfff) > 4096 - 5) {
        snprintf(err, errlen, "patch site crosses a page boundary");
        return 0;
    }
    if (memcmp(site, expected, 5) != 0) {
        char got[32], want[32];
        fmt_bytes(got, sizeof(got), (const uint8_t*)site, 5);
        fmt_bytes(want, sizeof(want), expected, 5);
        snprintf(err, errlen, "site bytes mismatch (got %s, expected %s)", got, want);
        return 0;
    }

    delta = (int64_t)(uintptr_t)dest - ((int64_t)(uintptr_t)site + 5);
    patch[0] = 0xe9;
    patch[1] = (uint8_t)(delta & 0xff);
    patch[2] = (uint8_t)((delta >> 8) & 0xff);
    patch[3] = (uint8_t)((delta >> 16) & 0xff);
    patch[4] = (uint8_t)((delta >> 24) & 0xff);

    if (!VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &oldprot)) {
        snprintf(err, errlen, "VirtualProtect(RWX) failed: %lu", GetLastError());
        return 0;
    }
    if (!collect_other_threads(GetCurrentProcessId(), &threads, &nthreads, err, errlen)) {
        DWORD dummy;
        VirtualProtect(site, 5, oldprot, &dummy);
        return 0;
    }
    if (!suspend_all(threads, nthreads)) {
        snprintf(err, errlen, "SuspendThread failed: %lu", GetLastError());
        resume_and_close(threads, nthreads);
        DWORD dummy;
        VirtualProtect(site, 5, oldprot, &dummy);
        return 0;
    }
    if (memcmp(site, expected, 5) != 0) {
        resume_and_close(threads, nthreads);
        DWORD dummy;
        VirtualProtect(site, 5, oldprot, &dummy);
        snprintf(err, errlen, "site bytes changed while suspending threads");
        return 0;
    }
    memcpy(site, patch, 5);
    FlushInstructionCache(GetCurrentProcess(), site, 5);
    resume_and_close(threads, nthreads);

    {
        DWORD dummy;
        VirtualProtect(site, 5, oldprot, &dummy);
    }
    memcpy(d->original, expected, 5);
    d->stub = (uint8_t*)dest;
    d->installed = 1;
    return 1;
}

int cch_unpatch5(CchDetour* d, void* dest, char* err, size_t errlen)
{
    HANDLE* threads = NULL;
    size_t nthreads = 0;
    DWORD oldprot = 0;
    uint8_t expect_jmp[5];
    int64_t delta;
    MEMORY_BASIC_INFORMATION mbi;

    if (err && errlen)
        err[0] = 0;
    if (!d || !d->site) {
        snprintf(err, errlen, "not installed");
        return 0;
    }
    if (!d->installed)
        return 1;
    if (!dest)
        dest = d->stub;
    delta = (int64_t)(uintptr_t)dest - ((int64_t)(uintptr_t)d->site + 5);
    expect_jmp[0] = 0xe9;
    expect_jmp[1] = (uint8_t)(delta & 0xff);
    expect_jmp[2] = (uint8_t)((delta >> 8) & 0xff);
    expect_jmp[3] = (uint8_t)((delta >> 16) & 0xff);
    expect_jmp[4] = (uint8_t)((delta >> 24) & 0xff);
    if (memcmp(d->site, expect_jmp, 5) != 0) {
        snprintf(err, errlen, "site no longer contains our jump; refusing restore");
        return 0;
    }
    if (VirtualQuery(d->site, &mbi, sizeof(mbi)) == 0) {
        snprintf(err, errlen, "VirtualQuery failed: %lu", GetLastError());
        return 0;
    }
    if (!VirtualProtect(d->site, 5, PAGE_EXECUTE_READWRITE, &oldprot)) {
        snprintf(err, errlen, "VirtualProtect(RWX) failed: %lu", GetLastError());
        return 0;
    }
    if (!collect_other_threads(GetCurrentProcessId(), &threads, &nthreads, err, errlen)) {
        DWORD dummy;
        VirtualProtect(d->site, 5, oldprot, &dummy);
        return 0;
    }
    if (!suspend_all(threads, nthreads)) {
        snprintf(err, errlen, "SuspendThread failed: %lu", GetLastError());
        resume_and_close(threads, nthreads);
        DWORD dummy;
        VirtualProtect(d->site, 5, oldprot, &dummy);
        return 0;
    }
    if (memcmp(d->site, expect_jmp, 5) != 0) {
        resume_and_close(threads, nthreads);
        DWORD dummy;
        VirtualProtect(d->site, 5, oldprot, &dummy);
        snprintf(err, errlen, "site bytes changed while suspending threads");
        return 0;
    }
    memcpy(d->site, d->original, 5);
    FlushInstructionCache(GetCurrentProcess(), d->site, 5);
    resume_and_close(threads, nthreads);
    {
        DWORD dummy;
        VirtualProtect(d->site, 5, oldprot, &dummy);
    }
    d->installed = 0;
    return 1;
}
