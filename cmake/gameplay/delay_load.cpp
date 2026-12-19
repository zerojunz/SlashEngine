
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define DELAYIMP_INSECURE_WRITABLE_HOOKS
#include <cstdlib>
#include <cstring>
#include <delayimp.h>

namespace {

constexpr const char* kHost = "slash-host.exe";

const char* missing = nullptr;

void missing_function() {
    std::abort();
}

FARPROC WINAPI notify(unsigned reason, PDelayLoadInfo info) {
    if (info == nullptr || info->szDll == nullptr || _stricmp(info->szDll, kHost) != 0) {
        return nullptr;
    }
    if (reason == dliNotePreLoadLibrary) {
        return reinterpret_cast<FARPROC>(GetModuleHandleW(nullptr));
    }
    if (reason == dliFailGetProc) {
        if (missing == nullptr) {
            missing = info->dlp.fImportByName ? info->dlp.szProcName : "a function by number";
        }
        return reinterpret_cast<FARPROC>(&missing_function);
    }
    return nullptr;
}

}

extern "C" PfnDliHook __pfnDliNotifyHook2 = notify;
extern "C" PfnDliHook __pfnDliFailureHook2 = notify;

extern "C" __declspec(dllexport) const char* slash_game_bind() {
    (void)__HrLoadAllImportsForDll(kHost);
    return missing;
}
