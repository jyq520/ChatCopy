#ifndef CCH_OVERLAY_H
#define CCH_OVERLAY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int cch_overlay_start(void);
void cch_overlay_stop(void);
void cch_overlay_toggle(void);
int cch_overlay_copy_latest(int fill);

#ifdef __cplusplus
}
#endif

#endif
