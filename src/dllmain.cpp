#include <windows.h>
#include <string>
#include "hooks.h"

namespace {

HMODULE g_hSelf = nullptr;
std::wstring g_selfDir;

// Real %SystemRoot%\System32\msimg32.dll lazy loader (never called inside DllMain)
INIT_ONCE g_msimgOnce = INIT_ONCE_STATIC_INIT;
HMODULE g_hRealMsimg32 = nullptr;

using FnAlphaBlend = BOOL(WINAPI*)(HDC, int, int, int, int, HDC, int, int, int, int, BLENDFUNCTION);
using FnGradientFill = BOOL(WINAPI*)(HDC, PTRIVERTEX, ULONG, PVOID, ULONG, ULONG);
using FnTransparentBlt = BOOL(WINAPI*)(HDC, int, int, int, int, HDC, int, int, int, int, UINT);
using FnDllInitialize = BOOL(WINAPI*)(HINSTANCE, DWORD, LPVOID);
using FnVSetDdrawflag = VOID(WINAPI*)(VOID);

FnAlphaBlend pAlphaBlend = nullptr;
FnGradientFill pGradientFill = nullptr;
FnTransparentBlt pTransparentBlt = nullptr;
FnDllInitialize pDllInitialize = nullptr;
FnVSetDdrawflag pVSetDdrawflag = nullptr;

BOOL CALLBACK LoadRealMsimg32(PINIT_ONCE, PVOID, PVOID*) {
    wchar_t sysDir[MAX_PATH] = {};
    UINT n = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH - 16) return FALSE;
    std::wstring path(sysDir, n);
    if (path.back() != L'\\') path.push_back(L'\\');
    path += L"msimg32.dll";

    g_hRealMsimg32 = LoadLibraryW(path.c_str());
    if (!g_hRealMsimg32) return FALSE;

    pAlphaBlend = reinterpret_cast<FnAlphaBlend>(GetProcAddress(g_hRealMsimg32, "AlphaBlend"));
    pGradientFill = reinterpret_cast<FnGradientFill>(GetProcAddress(g_hRealMsimg32, "GradientFill"));
    pTransparentBlt = reinterpret_cast<FnTransparentBlt>(GetProcAddress(g_hRealMsimg32, "TransparentBlt"));
    pDllInitialize = reinterpret_cast<FnDllInitialize>(GetProcAddress(g_hRealMsimg32, "DllInitialize"));
    pVSetDdrawflag = reinterpret_cast<FnVSetDdrawflag>(GetProcAddress(g_hRealMsimg32, "vSetDdrawflag"));
    return TRUE;
}

void EnsureRealMsimg32() {
    InitOnceExecuteOnce(&g_msimgOnce, LoadRealMsimg32, nullptr, nullptr);
}

void InitSelfDirectory(HMODULE hMod) {
    wchar_t path[MAX_PATH * 2] = {};
    DWORD len = GetModuleFileNameW(hMod, path, MAX_PATH * 2);
    if (len == 0) return;
    std::wstring full(path, len);
    size_t pos = full.find_last_of(L"\\/");
    if (pos != std::wstring::npos) {
        g_selfDir = full.substr(0, pos + 1);
    }
}

} // namespace

std::wstring GetSelfDllDirectory() {
    return g_selfDir;
}

// ---------------- Proxy Exports for MSIMG32.dll ----------------
extern "C" {

BOOL WINAPI ProxyAlphaBlend(HDC hdcDest, int xoriginDest, int yoriginDest, int wDest, int hDest,
                            HDC hdcSrc, int xoriginSrc, int yoriginSrc, int wSrc, int hSrc,
                            BLENDFUNCTION ftn) {
    EnsureRealMsimg32();
    return pAlphaBlend ? pAlphaBlend(hdcDest, xoriginDest, yoriginDest, wDest, hDest,
                                     hdcSrc, xoriginSrc, yoriginSrc, wSrc, hSrc, ftn) : FALSE;
}

BOOL WINAPI ProxyGradientFill(HDC hdc, PTRIVERTEX pVertex, ULONG nVertex,
                              PVOID pMesh, ULONG nMesh, ULONG ulMode) {
    EnsureRealMsimg32();
    return pGradientFill ? pGradientFill(hdc, pVertex, nVertex, pMesh, nMesh, ulMode) : FALSE;
}

BOOL WINAPI ProxyTransparentBlt(HDC hdcDest, int xoriginDest, int yoriginDest, int wDest, int hDest,
                                HDC hdcSrc, int xoriginSrc, int yoriginSrc, int wSrc, int hSrc,
                                UINT crTransparent) {
    EnsureRealMsimg32();
    return pTransparentBlt ? pTransparentBlt(hdcDest, xoriginDest, yoriginDest, wDest, hDest,
                                             hdcSrc, xoriginSrc, yoriginSrc, wSrc, hSrc, crTransparent) : FALSE;
}

BOOL WINAPI ProxyDllInitialize(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpReserved) {
    EnsureRealMsimg32();
    return pDllInitialize ? pDllInitialize(hinstDLL, fdwReason, lpReserved) : TRUE;
}

VOID WINAPI ProxyVSetDdrawflag(VOID) {
    EnsureRealMsimg32();
    if (pVSetDdrawflag) pVSetDdrawflag();
}

} // extern "C"

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        g_hSelf = hModule;
        DisableThreadLibraryCalls(hModule);
        InitSelfDirectory(hModule);

        // Only attach hooks when loaded inside VESTA.exe (safety check)
        HMODULE hExe = GetModuleHandleW(nullptr);
        wchar_t exePath[MAX_PATH * 2] = {};
        GetModuleFileNameW(hExe, exePath, MAX_PATH * 2);
        const wchar_t* base = wcsrchr(exePath, L'\\');
        base = base ? base + 1 : exePath;
        if (_wcsicmp(base, L"VESTA.exe") == 0) {
            InstallIATHooks(hExe);
        }
    }
    return TRUE;
}
