#ifndef CCH_STUB_H
#define CCH_STUB_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    CCH_STUB_APPEND = 1,
    CCH_STUB_NPC_RETURN = 2
};

/*
 * Builds an x64 stub that:
 *   - saves every volatile GPR and RFLAGS,
 *   - calls handler with the original arguments (append) or original RAX (NPC),
 *   - restores every register,
 *   - executes the relocated five-byte instruction in original[5],
 *   - jumps to resume.
 * The caller supplies a rel32-reachable buffer. Returns bytes written or 0.
 */
size_t cch_build_stub(uint8_t* buf, size_t cap, int kind,
                      void* handler, const uint8_t original[5], void* resume);

#ifdef __cplusplus
}
#endif

#endif
