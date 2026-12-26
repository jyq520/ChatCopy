#include "stub.h"

#include <string.h>

typedef struct Emit {
    uint8_t* p;
    size_t len;
    size_t cap;
    int overflow;
} Emit;

static void e1(Emit* e, uint8_t v)
{
    if (e->len >= e->cap) {
        e->overflow = 1;
        return;
    }
    e->p[e->len++] = v;
}

static void ebytes(Emit* e, const uint8_t* p, size_t n)
{
    if (e->len + n > e->cap) {
        e->overflow = 1;
        return;
    }
    memcpy(e->p + e->len, p, n);
    e->len += n;
}

static void eimm64(Emit* e, uint64_t v)
{
    uint8_t b[8];
    for (int i = 0; i < 8; ++i)
        b[i] = (uint8_t)(v >> (i * 8));
    ebytes(e, b, 8);
}

static void emov_r64_imm64(Emit* e, int rex_b, int reg_low3, uint64_t v)
{
    /* 48/49 B8+rd imm64 */
    e1(e, (uint8_t)(rex_b ? 0x49 : 0x48));
    e1(e, (uint8_t)(0xb8 + reg_low3));
    eimm64(e, v);
}

size_t cch_build_stub(uint8_t* buf, size_t cap, int kind,
                      void* handler, const uint8_t original[5], void* resume)
{
    Emit e;
    static const uint8_t save_prefix[] = {
        0x9c,                   /* pushfq */
        0x50,                   /* push rax */
        0x51,                   /* push rcx */
        0x52,                   /* push rdx */
        0x41, 0x50,             /* push r8 */
        0x41, 0x51,             /* push r9 */
        0x41, 0x52,             /* push r10 */
        0x41, 0x53,             /* push r11 */
        0x48, 0x83, 0xec, 0x28  /* sub rsp, 0x28 */
    };
    static const uint8_t restore_prefix[] = {
        0x48, 0x83, 0xc4, 0x28, /* add rsp, 0x28 */
        0x41, 0x5b,             /* pop r11 */
        0x41, 0x5a,             /* pop r10 */
        0x41, 0x59,             /* pop r9 */
        0x41, 0x58,             /* pop r8 */
        0x5a,                   /* pop rdx */
        0x59,                   /* pop rcx */
        0x58,                   /* pop rax */
        0x9d                    /* popfq */
    };
    uint64_t handler_addr = (uint64_t)(uintptr_t)handler;
    uint64_t resume_addr = (uint64_t)(uintptr_t)resume;

    if (!buf || !original || !handler || !resume)
        return 0;
    memset(&e, 0, sizeof(e));
    e.p = buf;
    e.cap = cap;

    ebytes(&e, save_prefix, sizeof(save_prefix));

    if (kind == CCH_STUB_APPEND) {
        static const uint8_t load_args[] = {
            0x48, 0x8b, 0x4c, 0x24, 0x50,       /* mov rcx, [rsp+0x50] */
            0x48, 0x8b, 0x54, 0x24, 0x48,       /* mov rdx, [rsp+0x48] */
            0x4c, 0x8b, 0x44, 0x24, 0x40,       /* mov r8,  [rsp+0x40] */
            0x4c, 0x8b, 0x4c, 0x24, 0x38,       /* mov r9,  [rsp+0x38] */
            0x48, 0x8d, 0x84, 0x24, 0x90, 0, 0, 0, /* lea rax,[rsp+0x90] */
            0x48, 0x89, 0x44, 0x24, 0x20        /* mov [rsp+0x20], rax */
        };
        ebytes(&e, load_args, sizeof(load_args));
    } else if (kind == CCH_STUB_NPC_RETURN) {
        static const uint8_t load_rax_arg[] = {
            0x48, 0x8b, 0x4c, 0x24, 0x58        /* mov rcx, [rsp+0x58] */
        };
        ebytes(&e, load_rax_arg, sizeof(load_rax_arg));
    } else {
        return 0;
    }

    emov_r64_imm64(&e, 0, 0, handler_addr); /* mov rax, handler */
    e1(&e, 0xff);
    e1(&e, 0xd0);                        /* call rax */

    ebytes(&e, restore_prefix, sizeof(restore_prefix));
    ebytes(&e, original, 5);             /* relocated original instruction */
    emov_r64_imm64(&e, 1, 2, resume_addr); /* mov r10, resume */
    e1(&e, 0x41);
    e1(&e, 0xff);
    e1(&e, 0xe2);                        /* jmp r10 */

    if (e.overflow)
        return 0;
    return e.len;
}
