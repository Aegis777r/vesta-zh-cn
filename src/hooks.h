#pragma once

#include <windows.h>

constexpr UINT IDM_VESTA_TOGGLE_LANG = 0xE701;

// Install IAT hooks into the host executable (VESTA.exe).
// Safe to call from DllMain(DLL_PROCESS_ATTACH) as it only patches IAT pointers via VirtualProtect.
void InstallIATHooks(HMODULE hExe);

// Toggle Chinese <-> English immediately and refresh all live UI elements.
void ToggleLanguageAndRefresh();
