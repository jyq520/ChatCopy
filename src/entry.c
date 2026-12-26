#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdlib.h>
#include <wchar.h>

#include "hook_targets.h"
#include "lines.h"
#include "overlay.h"

static HMODULE g_self_module = NULL;
__declspec(dllexport) int CchInstall(void);

#ifdef CCH_TEST_AUTOSTART
static DWORD WINAPI auto_install_thread(LPVOID unused)
{
    (void)unused;
    Sleep(100);
    CchInstall();
    cch_overlay_start();
    return 0;
}
#endif

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_self_module = instance;
        DisableThreadLibraryCalls(instance);
#ifdef CCH_TEST_AUTOSTART
        HANDLE h = CreateThread(NULL, 0, auto_install_thread, NULL, 0, NULL);
        if (h)
            CloseHandle(h);
#endif
    }
    return TRUE;
}

__declspec(dllexport) int CchInstall(void)
{
    char err[256];
    return cch_hooks_install(err, sizeof(err)) ? 1 : 0;
}

__declspec(dllexport) int CchUninstall(void)
{
    char err[256];
    return cch_hooks_uninstall(err, sizeof(err)) ? 1 : 0;
}

__declspec(dllexport) int CchIsInstalled(void)
{
    return cch_hooks_installed();
}

__declspec(dllexport) void CchToggleUI(void)
{
    cch_overlay_toggle();
}

__declspec(dllexport) int CchCopyLatest(int fill)
{
    return cch_overlay_copy_latest(fill);
}

__declspec(dllexport) const wchar_t* CchLastError(void)
{
    return cch_hooks_last_error();
}

__declspec(dllexport) void CchSetLogPathW(const wchar_t* path)
{
    cch_hooks_set_log_path(path);
}

__declspec(dllexport) void CchSetDebugLog(int on)
{
    cch_hooks_set_debug_log(on);
}

__declspec(dllexport) unsigned CchLineCount(void)
{
    return (unsigned)cch_lines_count();
}

__declspec(dllexport) long CchDebugCount(int slot)
{
    return cch_hooks_debug_count(slot);
}

__declspec(dllexport) unsigned long long CchNewestSeq(void)
{
    return cch_lines_newest_seq();
}

__declspec(dllexport) int CchGetLineText(unsigned long long seq, wchar_t* buf, int max_chars)
{
    CchLine* ln;
    if (!buf || max_chars <= 0)
        return 0;
    ln = (CchLine*)malloc(sizeof(CchLine));
    if (!ln)
        return 0;
    if (!cch_lines_get((uint64_t)seq, ln)) {
        free(ln);
        return 0;
    }
    wcsncpy(buf, ln->text, (size_t)max_chars - 1);
    buf[max_chars - 1] = 0;
    free(ln);
    return 1;
}
