// A stand-in plugin for reloadtest: reports the path Windows gives it for itself.
#include <windows.h>

static HMODULE g_self;

extern "C" __declspec(dllexport) DWORD pluginPathW(wchar_t* buf, DWORD n) { return GetModuleFileNameW(g_self, buf, n); }
extern "C" __declspec(dllexport) DWORD pluginPathA(char* buf, DWORD n) { return GetModuleFileNameA(g_self, buf, n); }

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) g_self = module;
    return TRUE;
}
