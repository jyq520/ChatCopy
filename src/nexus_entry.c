#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <string.h>
#include <stdio.h>

#include "Nexus.h"
#include "hook_targets.h"
#include "overlay.h"

static const char* kAddonName = "ChatCopy";
static const char* kKbToggle = "KB_CHATCOPYHOOK_TOGGLE";
static const char* kKbCopyLast = "KB_CHATCOPYHOOK_COPYLAST";

static AddonAPI_t* g_api = NULL;
static AddonDefinition_t g_def;

static void addon_log(int level, const char* text)
{
    if (g_api && g_api->Log && text)
        g_api->Log((ELogLevel)level, kAddonName, text);
}

static void on_keybind(const char* identifier, bool is_release)
{
    if (is_release || !identifier)
        return;
    if (strcmp(identifier, kKbToggle) == 0)
        cch_overlay_toggle();
    else if (strcmp(identifier, kKbCopyLast) == 0)
        cch_overlay_copy_latest(0);
}

__declspec(dllexport) void AddonLoad(AddonAPI_t* api)
{
    char err[256] = "";
    g_api = api;
    if (!cch_hooks_install(err, sizeof(err))) {
        addon_log(LOGL_CRITICAL, err[0] ? err : "hook install failed");
    } else {
        addon_log(LOGL_INFO, "decoded-text callback hook installed");
    }
    if (!cch_overlay_start())
        addon_log(LOGL_WARNING, "could not start chat-line icon overlay");
    if (g_api && g_api->InputBinds_RegisterWithString) {
        g_api->InputBinds_RegisterWithString(kKbToggle, on_keybind, "CTRL+ALT+C");
        g_api->InputBinds_RegisterWithString(kKbCopyLast, on_keybind, "CTRL+ALT+X");
    }
    addon_log(LOGL_INFO, "ChatCopy loaded (Ctrl+Alt+C toggle, Ctrl+Alt+X copy latest)");
}

__declspec(dllexport) void AddonUnload(void)
{
    if (g_api && g_api->InputBinds_Deregister) {
        g_api->InputBinds_Deregister(kKbToggle);
        g_api->InputBinds_Deregister(kKbCopyLast);
    }
    cch_overlay_stop();
    {
        char err[160] = "";
        cch_hooks_uninstall(err, sizeof(err));
    }
    addon_log(LOGL_INFO, "ChatCopy unloaded");
    g_api = NULL;
}

__declspec(dllexport) AddonDefinition_t* GetAddonDef(void)
{
    memset(&g_def, 0, sizeof(g_def));
    g_def.Signature = 0x434B4831u; /* "1HKC" */
    g_def.APIVersion = NEXUS_API_VERSION;
    g_def.Name = kAddonName;
    g_def.Version.Major = 1;
    g_def.Version.Minor = 0;
    g_def.Version.Build = 4;
    g_def.Version.Revision = 0;
    g_def.Author = "jyq520";
    g_def.Description = "快速复制游戏聊天内容到当前频道。 指挥官，只要他们有的你在聊天频道都能有。";
    g_def.Load = AddonLoad;
    g_def.Unload = AddonUnload;
    g_def.Flags = AF_DisableHotloading;
    g_def.Provider = UP_GitHub;
    g_def.UpdateLink = "https://github.com/jyq520/ChatCopy";
    return &g_def;
}
