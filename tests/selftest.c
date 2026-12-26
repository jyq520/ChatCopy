#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "../src/detour.h"
#include "../src/stub.h"

static volatile LONG g_hits = 0;
static uint64_t g_seen[8];

static void test_append_handler(uint64_t rcx, uint64_t rdx, uint64_t r8,
                                uint64_t r9, const uint64_t* stk)
{
    InterlockedIncrement(&g_hits);
    g_seen[0] = rcx;
    g_seen[1] = rdx;
    g_seen[2] = r8;
    g_seen[3] = r9;
    g_seen[4] = stk[0];
    g_seen[5] = stk[1];
    g_seen[6] = stk[2];
    g_seen[7] = stk[3];
}

static void test_npc_handler(uint64_t rax)
{
    InterlockedIncrement(&g_hits);
    g_seen[0] = rax;
}

typedef uint64_t (*Fn8)(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t,
                        uint64_t, uint64_t);
typedef uint64_t (*Fn0)(void);

static int test_append(void)
{
    static const uint8_t original[5] = {0x48, 0x89, 0x6c, 0x24, 0x18};
    static const uint8_t code[] = {
        0x48, 0x89, 0x5c, 0x24, 0x10,
        0x48, 0x89, 0x6c, 0x24, 0x18,
        0x48, 0x89, 0xc8,
        0x48, 0x01, 0xd0,
        0x4c, 0x01, 0xc0,
        0x4c, 0x01, 0xc8,
        0x48, 0x03, 0x44, 0x24, 0x28,
        0x48, 0x03, 0x44, 0x24, 0x30,
        0x48, 0x03, 0x44, 0x24, 0x38,
        0x48, 0x03, 0x44, 0x24, 0x40,
        0xc3
    };
    uint8_t* target;
    uint8_t* stub;
    size_t stub_len;
    CchDetour det;
    char err[256] = "";
    Fn8 fn;
    uint64_t r;
    int ok = 1;

    target = (uint8_t*)VirtualAlloc(NULL, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (!target) {
        printf("append: VirtualAlloc target failed\n");
        return 0;
    }
    memcpy(target, code, sizeof(code));
    FlushInstructionCache(GetCurrentProcess(), target, sizeof(code));
    stub = (uint8_t*)cch_alloc_exec_near(target + 5, 4096);
    if (!stub) {
        printf("append: alloc near failed\n");
        VirtualFree(target, 0, MEM_RELEASE);
        return 0;
    }
    stub_len = cch_build_stub(stub, 4096, CCH_STUB_APPEND, (void*)&test_append_handler,
                              original, target + 10);
    if (!stub_len) {
        printf("append: build stub failed\n");
        cch_free_exec(stub);
        VirtualFree(target, 0, MEM_RELEASE);
        return 0;
    }
    FlushInstructionCache(GetCurrentProcess(), stub, stub_len);
    if (!cch_patch5(&det, "selftest-append", target + 5, original, stub, err, sizeof(err))) {
        printf("append: patch failed: %s\n", err);
        cch_free_exec(stub);
        VirtualFree(target, 0, MEM_RELEASE);
        return 0;
    }
    g_hits = 0;
    memset(g_seen, 0, sizeof(g_seen));
    fn = (Fn8)(void*)target;
    r = fn(1, 2, 3, 4, 5, 6, 7, 8);
    if (r != 36) {
        printf("append: return %llu, expected 36\n", (unsigned long long)r);
        ok = 0;
    }
    if (g_hits != 1) {
        printf("append: handler hits %ld, expected 1\n", (long)g_hits);
        ok = 0;
    }
    for (int i = 0; i < 8; ++i) {
        if (g_seen[i] != (uint64_t)(i + 1)) {
            printf("append: arg[%d]=%llu, expected %d\n", i,
                   (unsigned long long)g_seen[i], i + 1);
            ok = 0;
        }
    }
    if (!cch_unpatch5(&det, stub, err, sizeof(err))) {
        printf("append: unpatch failed: %s\n", err);
        ok = 0;
    }
    r = fn(1, 2, 3, 4, 5, 6, 7, 8);
    if (r != 36 || g_hits != 1) {
        printf("append: after unpatch r=%llu hits=%ld\n", (unsigned long long)r, (long)g_hits);
        ok = 0;
    }
    cch_free_exec(stub);
    VirtualFree(target, 0, MEM_RELEASE);
    printf("append selftest: %s\n", ok ? "PASS" : "FAIL");
    return ok;
}

static int test_npc(void)
{
    static const uint8_t original[5] = {0x48, 0x89, 0x6c, 0x24, 0x18};
    static const uint8_t code[] = {
        0xb8, 0x34, 0x12, 0x00, 0x00,
        0x48, 0x89, 0x6c, 0x24, 0x18,
        0xc3
    };
    uint8_t* target;
    uint8_t* stub;
    size_t stub_len;
    CchDetour det;
    char err[256] = "";
    Fn0 fn;
    uint64_t r;
    int ok = 1;

    target = (uint8_t*)VirtualAlloc(NULL, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (!target) {
        printf("npc: VirtualAlloc target failed\n");
        return 0;
    }
    memcpy(target, code, sizeof(code));
    FlushInstructionCache(GetCurrentProcess(), target, sizeof(code));
    stub = (uint8_t*)cch_alloc_exec_near(target + 5, 4096);
    if (!stub) {
        printf("npc: alloc near failed\n");
        VirtualFree(target, 0, MEM_RELEASE);
        return 0;
    }
    stub_len = cch_build_stub(stub, 4096, CCH_STUB_NPC_RETURN, (void*)&test_npc_handler,
                              original, target + 10);
    if (!stub_len) {
        printf("npc: build stub failed\n");
        cch_free_exec(stub);
        VirtualFree(target, 0, MEM_RELEASE);
        return 0;
    }
    FlushInstructionCache(GetCurrentProcess(), stub, stub_len);
    if (!cch_patch5(&det, "selftest-npc", target + 5, original, stub, err, sizeof(err))) {
        printf("npc: patch failed: %s\n", err);
        cch_free_exec(stub);
        VirtualFree(target, 0, MEM_RELEASE);
        return 0;
    }
    g_hits = 0;
    memset(g_seen, 0, sizeof(g_seen));
    fn = (Fn0)(void*)target;
    r = fn();
    if (r != 0x1234 || g_hits != 1 || g_seen[0] != 0x1234) {
        printf("npc: r=0x%llx hits=%ld seen=0x%llx\n", (unsigned long long)r,
               (long)g_hits, (unsigned long long)g_seen[0]);
        ok = 0;
    }
    if (!cch_unpatch5(&det, stub, err, sizeof(err))) {
        printf("npc: unpatch failed: %s\n", err);
        ok = 0;
    }
    r = fn();
    if (r != 0x1234 || g_hits != 1) {
        printf("npc: after unpatch r=0x%llx hits=%ld\n", (unsigned long long)r, (long)g_hits);
        ok = 0;
    }
    cch_free_exec(stub);
    VirtualFree(target, 0, MEM_RELEASE);
    printf("npc selftest: %s\n", ok ? "PASS" : "FAIL");
    return ok;
}

int main(void)
{
    int a = test_append();
    int n = test_npc();
    printf("SELFTEST: %s\n", (a && n) ? "PASS" : "FAIL");
    return (a && n) ? 0 : 1;
}
