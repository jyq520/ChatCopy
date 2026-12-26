#ifndef CCH_DETOUR_H
#define CCH_DETOUR_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CchDetour {
    uint8_t* site;
    uint8_t original[5];
    uint8_t* stub;
    volatile long installed;
    char name[40];
} CchDetour;

/* Allocates executable memory whose distance from near_site is rel32-reachable. */
void* cch_alloc_exec_near(void* near_site, size_t size);
void cch_free_exec(void* ptr);

/*
 * Replaces exactly five bytes at site with an E9 rel32 jump to dest.
 * expected[5] must equal the bytes currently at site; the old bytes are saved
 * in d->original. Other process threads are suspended while the five-byte
 * write happens so a thread cannot observe a torn instruction.
 */
int cch_patch5(CchDetour* d, const char* name, void* site,
               const uint8_t expected[5], void* dest,
               char* err, size_t errlen);

/* Restores d->original if site still contains the jump to d->dest. */
int cch_unpatch5(CchDetour* d, void* dest, char* err, size_t errlen);

#ifdef __cplusplus
}
#endif

#endif
