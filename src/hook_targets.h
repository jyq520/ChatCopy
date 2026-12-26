#ifndef CCH_HOOK_TARGETS_H
#define CCH_HOOK_TARGETS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Game callback that receives a fully decoded rich-text string from the
 * client's text pipeline. We patch at +5, where the original five bytes are
 * "mov [rsp+0x10], rbp"; this avoids the first five bytes used by other
 * addons' entry detours and remains compatible whether or not they are loaded.
 */
#define CCH_RVA_CALLBACK_PATCH 0x108D205u
#define CCH_RVA_CALLBACK_RESUME 0x108D20Au

int cch_hooks_install(char* err, size_t errlen);
int cch_hooks_uninstall(char* err, size_t errlen);
int cch_hooks_installed(void);
void cch_hooks_set_log_path(const wchar_t* path);
void cch_hooks_set_debug_log(int on);
const wchar_t* cch_hooks_last_error(void);
long cch_hooks_debug_count(int slot);

#ifdef __cplusplus
}
#endif

#endif
