#include "hooks.h"
#include "translator.h"

#include <commctrl.h>
#include <commdlg.h>
#include <cwctype>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

constexpr UINT_PTR kMainFrameSubclassId = 0x56455354; // 'VEST'

CRITICAL_SECTION g_lock;
bool g_lockInit = false;
thread_local bool g_inHook = false;

struct ScopedGuard {
    bool active = false;
    ScopedGuard() {
        if (!g_inHook) {
            g_inHook = true;
            active = true;
        }
    }
    ~ScopedGuard() {
        if (active) g_inHook = false;
    }
};

struct LockGuard {
    CRITICAL_SECTION* cs;
    explicit LockGuard(CRITICAL_SECTION* c) : cs(c) { EnterCriticalSection(cs); }
    ~LockGuard() { LeaveCriticalSection(cs); }
};

// ---------------- State Registries ----------------
struct MenuItemKey {
    bool isSubMenu = false;
    UINT_PTR id = 0; // wID for command items, HMENU handle for popup submenus
    std::wstring origEn;
};

struct MenuRecord {
    bool isTopLevelBar = false;
    std::unordered_map<UINT_PTR, std::wstring> cmdOrig;
    std::unordered_map<HMENU, std::wstring> subOrig;
};

struct HwndTextRecord {
    std::wstring origEn;
    bool isTitle = false; // top-level window / dialog title (uses Bilingual)
};

struct TooltipKey {
    HWND tipHwnd;
    UINT_PTR uId;
    bool operator==(const TooltipKey& o) const { return tipHwnd == o.tipHwnd && uId == o.uId; }
};
struct TooltipKeyHash {
    size_t operator()(const TooltipKey& k) const {
        return std::hash<void*>()(k.tipHwnd) ^ (std::hash<UINT_PTR>()(k.uId) << 1);
    }
};
struct TooltipRecord {
    HWND ownerHwnd = nullptr;
    HINSTANCE hinst = nullptr;
    std::wstring origEn;
};

std::unordered_map<HMENU, MenuRecord> g_menus;
std::unordered_set<HWND> g_mainFrames;
std::unordered_map<HWND, HwndTextRecord> g_hwndText;
std::unordered_map<HWND, std::unordered_map<int, std::wstring>> g_tabText;
std::unordered_map<HWND, std::unordered_map<int, std::wstring>> g_headerText;
std::unordered_map<HWND, std::unordered_map<int, std::wstring>> g_listColText;
std::unordered_map<HWND, std::unordered_map<int, std::wstring>> g_statusText;
std::unordered_map<TooltipKey, TooltipRecord, TooltipKeyHash> g_tooltips;

// ---------------- Real Function Pointers ----------------
using FnAppendMenuW = BOOL(WINAPI*)(HMENU, UINT, UINT_PTR, LPCWSTR);
using FnInsertMenuW = BOOL(WINAPI*)(HMENU, UINT, UINT, UINT_PTR, LPCWSTR);
using FnInsertMenuItemW = BOOL(WINAPI*)(HMENU, UINT, BOOL, LPCMENUITEMINFOW);
using FnModifyMenuW = BOOL(WINAPI*)(HMENU, UINT, UINT, UINT_PTR, LPCWSTR);
using FnSetMenuItemInfoW = BOOL(WINAPI*)(HMENU, UINT, BOOL, LPCMENUITEMINFOW);
using FnSetMenu = BOOL(WINAPI*)(HWND, HMENU);
using FnTrackPopupMenu = BOOL(WINAPI*)(HMENU, UINT, int, int, int, HWND, CONST RECT*);
using FnCreateWindowExW = HWND(WINAPI*)(DWORD, LPCWSTR, LPCWSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
using FnSetWindowTextW = BOOL(WINAPI*)(HWND, LPCWSTR);
using FnSendMessageW = LRESULT(WINAPI*)(HWND, UINT, WPARAM, LPARAM);
using FnDrawTextW = int(WINAPI*)(HDC, LPCWSTR, int, LPRECT, UINT);
using FnMessageBoxW = int(WINAPI*)(HWND, LPCWSTR, LPCWSTR, UINT);
using FnMessageBoxA = int(WINAPI*)(HWND, LPCSTR, LPCSTR, UINT);
using FnGetOpenFileNameW = BOOL(WINAPI*)(LPOPENFILENAMEW);
using FnGetSaveFileNameW = BOOL(WINAPI*)(LPOPENFILENAMEW);
using FnExtTextOutW = BOOL(WINAPI*)(HDC, int, int, UINT, CONST RECT*, LPCWSTR, UINT, CONST INT*);
using FnGetTextExtentPoint32W = BOOL(WINAPI*)(HDC, LPCWSTR, int, LPSIZE);
using FnGetTextExtentExPointW = BOOL(WINAPI*)(HDC, LPCWSTR, int, int, LPINT, LPINT, LPSIZE);

FnAppendMenuW RealAppendMenuW = nullptr;
FnInsertMenuW RealInsertMenuW = nullptr;
FnInsertMenuItemW RealInsertMenuItemW = nullptr;
FnModifyMenuW RealModifyMenuW = nullptr;
FnSetMenuItemInfoW RealSetMenuItemInfoW = nullptr;
FnSetMenu RealSetMenu = nullptr;
FnTrackPopupMenu RealTrackPopupMenu = nullptr;
FnCreateWindowExW RealCreateWindowExW = nullptr;
FnSetWindowTextW RealSetWindowTextW = nullptr;
FnSendMessageW RealSendMessageW = nullptr;
FnDrawTextW RealDrawTextW = nullptr;
FnMessageBoxW RealMessageBoxW = nullptr;
FnMessageBoxA RealMessageBoxA = nullptr;
FnGetOpenFileNameW RealGetOpenFileNameW = nullptr;
FnGetSaveFileNameW RealGetSaveFileNameW = nullptr;
FnExtTextOutW RealExtTextOutW = nullptr;
FnGetTextExtentPoint32W RealGetTextExtentPoint32W = nullptr;
FnGetTextExtentExPointW RealGetTextExtentExPointW = nullptr;

// Helper to ensure fallback real pointers even if not imported by exe
template <typename T>
T ResolveFallback(HMODULE mod, const char* name, T current) {
    if (current) return current;
    return reinterpret_cast<T>(GetProcAddress(mod, name));
}

bool IsEditableClass(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[64] = {};
    if (!GetClassNameW(hwnd, cls, 64)) return false;
    if (_wcsicmp(cls, L"Edit") == 0) return true;
    if (_wcsnicmp(cls, L"RICHEDIT", 8) == 0) return true;
    if (_wcsicmp(cls, L"Scintilla") == 0) return true;
    return false;
}

bool IsTitleWindow(HWND hwnd) {
    if (!hwnd) return false;
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if (style & WS_CHILD) return false;
    return (style & WS_CAPTION) == WS_CAPTION;
}

bool IsToggleButtonText(const std::wstring& s) {
    return s == L"[切换英文]" || s == L"[一键汉化]";
}

void RecordMenuString(HMENU hMenu, UINT uFlagsOrType, bool isPopup, UINT_PTR uID, HMENU hSubMenu, const std::wstring& text) {
    if (!hMenu || text.empty() || uID == IDM_VESTA_TOGGLE_LANG || IsToggleButtonText(text)) return;
    if ((uFlagsOrType & MF_BITMAP) || (uFlagsOrType & MF_OWNERDRAW) || (uFlagsOrType & MF_SEPARATOR)) return;
    LockGuard lk(&g_lock);
    auto& rec = g_menus[hMenu];
    if (isPopup && hSubMenu) {
        rec.subOrig[hSubMenu] = text;
        g_menus[hSubMenu]; // ensure child record exists
    } else {
        rec.cmdOrig[uID] = text;
    }
}

TranslateMode GetMenuMode(HMENU hMenu) {
    LockGuard lk(&g_lock);
    auto it = g_menus.find(hMenu);
    if (it != g_menus.end() && it->second.isTopLevelBar) return TranslateMode::Compact;
    return TranslateMode::Bilingual;
}

void EnsureToggleMenuItem(HMENU hMenu) {
    if (!hMenu) return;
    std::wstring label = g_translator.GetToggleButtonLabel();

    MENUITEMINFOW check{};
    check.cbSize = sizeof(check);
    check.fMask = MIIM_ID | MIIM_STRING;
    if (GetMenuItemInfoW(hMenu, IDM_VESTA_TOGGLE_LANG, FALSE, &check)) {
        // Update existing item text
        MENUITEMINFOW upd{};
        upd.cbSize = sizeof(upd);
        upd.fMask = MIIM_STRING;
        upd.dwTypeData = const_cast<LPWSTR>(label.c_str());
        if (RealSetMenuItemInfoW) RealSetMenuItemInfoW(hMenu, IDM_VESTA_TOGGLE_LANG, FALSE, &upd);
        else SetMenuItemInfoW(hMenu, IDM_VESTA_TOGGLE_LANG, FALSE, &upd);
    } else {
        // Append toggle button at the far right of top-level menu bar
        if (RealAppendMenuW) RealAppendMenuW(hMenu, MF_STRING | MF_RIGHTJUSTIFY, IDM_VESTA_TOGGLE_LANG, label.c_str());
        else AppendMenuW(hMenu, MF_STRING | MF_RIGHTJUSTIFY, IDM_VESTA_TOGGLE_LANG, label.c_str());
    }
}

void SyncMenuRecursive(HMENU hMenu, bool isTopLevel) {
    if (!hMenu || !IsMenu(hMenu)) return;

    int count = GetMenuItemCount(hMenu);
    if (count < 0) return;

    for (int i = 0; i < count; ++i) {
        MENUITEMINFOW mii{};
        mii.cbSize = sizeof(mii);
        mii.fMask = MIIM_ID | MIIM_SUBMENU | MIIM_FTYPE | MIIM_STRING;
        if (!GetMenuItemInfoW(hMenu, static_cast<UINT>(i), TRUE, &mii)) continue;
        if (mii.fType & MFT_SEPARATOR) continue;
        if (mii.wID == IDM_VESTA_TOGGLE_LANG) {
            if (isTopLevel) {
                std::wstring label = g_translator.GetToggleButtonLabel();
                MENUITEMINFOW upd{};
                upd.cbSize = sizeof(upd);
                upd.fMask = MIIM_STRING;
                upd.dwTypeData = const_cast<LPWSTR>(label.c_str());
                if (RealSetMenuItemInfoW) RealSetMenuItemInfoW(hMenu, static_cast<UINT>(i), TRUE, &upd);
                else SetMenuItemInfoW(hMenu, static_cast<UINT>(i), TRUE, &upd);
            }
            continue;
        }
        if (mii.cch == 0 && !mii.hSubMenu) continue;

        std::wstring origEn;
        {
            LockGuard lk(&g_lock);
            auto& rec = g_menus[hMenu];
            rec.isTopLevelBar = isTopLevel;
            if (mii.hSubMenu) {
                auto it = rec.subOrig.find(mii.hSubMenu);
                if (it != rec.subOrig.end()) origEn = it->second;
            } else {
                auto it = rec.cmdOrig.find(mii.wID);
                if (it != rec.cmdOrig.end()) origEn = it->second;
            }
        }

        // If item was added before we tracked it, read current string and store as English origin
        if (origEn.empty()) {
            std::wstring cur(mii.cch + 1, L'\0');
            mii.dwTypeData = cur.data();
            mii.cch += 1;
            if (GetMenuItemInfoW(hMenu, static_cast<UINT>(i), TRUE, &mii) && mii.cch > 0) {
                cur.resize(mii.cch);
                if (!IsToggleButtonText(cur)) {
                    origEn = cur;
                    LockGuard lk(&g_lock);
                    auto& rec = g_menus[hMenu];
                    if (mii.hSubMenu) rec.subOrig[mii.hSubMenu] = origEn;
                    else rec.cmdOrig[mii.wID] = origEn;
                }
            }
        }

        if (!origEn.empty()) {
            TranslateMode mode = isTopLevel ? TranslateMode::Compact : TranslateMode::Bilingual;
            std::wstring target = g_translator.IsChinese()
                ? g_translator.Translate(origEn, mode, true)
                : origEn;

            MENUITEMINFOW upd{};
            upd.cbSize = sizeof(upd);
            upd.fMask = MIIM_STRING;
            upd.dwTypeData = const_cast<LPWSTR>(target.c_str());
            if (RealSetMenuItemInfoW) RealSetMenuItemInfoW(hMenu, static_cast<UINT>(i), TRUE, &upd);
            else SetMenuItemInfoW(hMenu, static_cast<UINT>(i), TRUE, &upd);
        }

        if (mii.hSubMenu) {
            SyncMenuRecursive(mii.hSubMenu, false);
        }
    }

    if (isTopLevel) {
        EnsureToggleMenuItem(hMenu);
    }
}

void RefreshControlsForWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;

    // 1. Standard window/control text
    {
        std::wstring origEn;
        bool isTitle = false;
        bool found = false;
        {
            LockGuard lk(&g_lock);
            auto it = g_hwndText.find(hwnd);
            if (it != g_hwndText.end()) {
                origEn = it->second.origEn;
                isTitle = it->second.isTitle;
                found = true;
            }
        }
        if (found && !origEn.empty() && !IsEditableClass(hwnd)) {
            TranslateMode mode = isTitle ? TranslateMode::Bilingual : TranslateMode::Compact;
            std::wstring target = g_translator.IsChinese()
                ? g_translator.Translate(origEn, mode, false)
                : origEn;
            if (RealSetWindowTextW) RealSetWindowTextW(hwnd, target.c_str());
            else SetWindowTextW(hwnd, target.c_str());

            // Auto-widen checkboxes/radios/pushbuttons on live toggle using the actual target string width
            wchar_t cls[32] = {};
            if (GetClassNameW(hwnd, cls, 32) && _wcsicmp(cls, L"Button") == 0) {
                LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
                DWORD type = static_cast<DWORD>(style & BS_TYPEMASK);
                bool isCheckOrRadio = (type == BS_AUTOCHECKBOX || type == BS_CHECKBOX || type == BS_AUTORADIOBUTTON || type == BS_RADIOBUTTON);
                bool isPush = (type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON);
                if (isCheckOrRadio || isPush) {
                    HDC hdc = GetDC(hwnd);
                    if (hdc) {
                        HFONT hFont = reinterpret_cast<HFONT>(RealSendMessageW(hwnd, WM_GETFONT, 0, 0));
                        HGDIOBJ oldObj = hFont ? SelectObject(hdc, hFont) : nullptr;
                        SIZE sz{};
                        if (RealGetTextExtentPoint32W) RealGetTextExtentPoint32W(hdc, target.c_str(), static_cast<int>(target.size()), &sz);
                        else GetTextExtentPoint32W(hdc, target.c_str(), static_cast<int>(target.size()), &sz);
                        if (oldObj) SelectObject(hdc, oldObj);
                        ReleaseDC(hwnd, hdc);

                        RECT rc{};
                        GetWindowRect(hwnd, &rc);
                        int curW = rc.right - rc.left;
                        int curH = rc.bottom - rc.top;
                        int needW = sz.cx + (isCheckOrRadio ? 34 : 18);
                        HWND hParent = GetParent(hwnd);
                        if (isCheckOrRadio && hParent) {
                            wchar_t pcls[32] = {};
                            if (GetClassNameW(hParent, pcls, 32) && _wcsicmp(pcls, L"Button") == 0) {
                                hParent = GetParent(hParent);
                            }
                            POINT pt{ rc.left, rc.top };
                            ScreenToClient(hParent, &pt);
                            RECT prc{};
                            GetClientRect(hParent, &prc);
                            int maxW = prc.right - pt.x - 10;
                            if (maxW > 60 && needW > maxW) needW = maxW;
                        }
                        if (needW > curW) {
                            if (isPush && hParent) {
                                // Shift slightly left if right edge would exceed parent
                                POINT pt{ rc.left, rc.top };
                                ScreenToClient(hParent, &pt);
                                RECT prc{};
                                GetClientRect(hParent, &prc);
                                int newX = pt.x;
                                if (newX + needW > prc.right - 4) {
                                    newX = (prc.right - 4) - needW;
                                    if (newX < 2) newX = 2;
                                }
                                SetWindowPos(hwnd, nullptr, newX, pt.y, needW, curH, SWP_NOZORDER | SWP_NOACTIVATE);
                            } else {
                                SetWindowPos(hwnd, nullptr, 0, 0, needW, curH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                            }
                        }
                    }
                }
            }
        }
    }

    // 2. SysTabControl32
    {
        std::vector<std::pair<int, std::wstring>> items;
        {
            LockGuard lk(&g_lock);
            auto it = g_tabText.find(hwnd);
            if (it != g_tabText.end()) items.assign(it->second.begin(), it->second.end());
        }
        for (const auto& kv : items) {
            std::wstring target = g_translator.IsChinese()
                ? g_translator.Translate(kv.second, TranslateMode::Compact, false)
                : kv.second;
            TCITEMW tci{};
            tci.mask = TCIF_TEXT;
            tci.pszText = const_cast<LPWSTR>(target.c_str());
            RealSendMessageW(hwnd, TCM_SETITEMW, static_cast<WPARAM>(kv.first), reinterpret_cast<LPARAM>(&tci));
        }
    }

    // 3. SysHeader32
    {
        std::vector<std::pair<int, std::wstring>> items;
        {
            LockGuard lk(&g_lock);
            auto it = g_headerText.find(hwnd);
            if (it != g_headerText.end()) items.assign(it->second.begin(), it->second.end());
        }
        for (const auto& kv : items) {
            std::wstring target = g_translator.IsChinese()
                ? g_translator.Translate(kv.second, TranslateMode::Compact, false)
                : kv.second;
            HDITEMW hdi{};
            hdi.mask = HDI_TEXT;
            hdi.pszText = const_cast<LPWSTR>(target.c_str());
            RealSendMessageW(hwnd, HDM_SETITEMW, static_cast<WPARAM>(kv.first), reinterpret_cast<LPARAM>(&hdi));
        }
    }

    // 4. SysListView32 columns
    {
        std::vector<std::pair<int, std::wstring>> items;
        {
            LockGuard lk(&g_lock);
            auto it = g_listColText.find(hwnd);
            if (it != g_listColText.end()) items.assign(it->second.begin(), it->second.end());
        }
        for (const auto& kv : items) {
            std::wstring target = g_translator.IsChinese()
                ? g_translator.Translate(kv.second, TranslateMode::Compact, false)
                : kv.second;
            LVCOLUMNW lvc{};
            lvc.mask = LVCF_TEXT;
            lvc.pszText = const_cast<LPWSTR>(target.c_str());
            RealSendMessageW(hwnd, LVM_SETCOLUMNW, static_cast<WPARAM>(kv.first), reinterpret_cast<LPARAM>(&lvc));
        }
    }

    // 5. msctls_statusbar32
    {
        std::vector<std::pair<int, std::wstring>> items;
        {
            LockGuard lk(&g_lock);
            auto it = g_statusText.find(hwnd);
            if (it != g_statusText.end()) items.assign(it->second.begin(), it->second.end());
        }
        for (const auto& kv : items) {
            std::wstring target = g_translator.IsChinese()
                ? g_translator.Translate(kv.second, TranslateMode::Compact, false)
                : kv.second;
            RealSendMessageW(hwnd, SB_SETTEXTW, static_cast<WPARAM>(kv.first), reinterpret_cast<LPARAM>(target.c_str()));
        }
    }
}

BOOL CALLBACK EnumChildRefreshProc(HWND hwnd, LPARAM) {
    RefreshControlsForWindow(hwnd);
    return TRUE;
}

BOOL CALLBACK EnumTopRefreshProc(HWND hwnd, LPARAM lParam) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != static_cast<DWORD>(lParam)) return TRUE;

    RefreshControlsForWindow(hwnd);
    EnumChildWindows(hwnd, EnumChildRefreshProc, 0);

    HMENU hMenu = GetMenu(hwnd);
    if (hMenu) {
        bool isMain = false;
        {
            LockGuard lk(&g_lock);
            isMain = g_mainFrames.count(hwnd) > 0;
        }
        if (isMain) {
            SyncMenuRecursive(hMenu, true);
            DrawMenuBar(hwnd);
        }
    }

    RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME | RDW_UPDATENOW);
    return TRUE;
}

void CleanupDeadHandles() {
    LockGuard lk(&g_lock);
    for (auto it = g_hwndText.begin(); it != g_hwndText.end();) {
        if (!IsWindow(it->first)) it = g_hwndText.erase(it);
        else ++it;
    }
    for (auto it = g_mainFrames.begin(); it != g_mainFrames.end();) {
        if (!IsWindow(*it)) it = g_mainFrames.erase(it);
        else ++it;
    }
    for (auto it = g_tabText.begin(); it != g_tabText.end();) {
        if (!IsWindow(it->first)) it = g_tabText.erase(it);
        else ++it;
    }
    for (auto it = g_headerText.begin(); it != g_headerText.end();) {
        if (!IsWindow(it->first)) it = g_headerText.erase(it);
        else ++it;
    }
    for (auto it = g_listColText.begin(); it != g_listColText.end();) {
        if (!IsWindow(it->first)) it = g_listColText.erase(it);
        else ++it;
    }
    for (auto it = g_statusText.begin(); it != g_statusText.end();) {
        if (!IsWindow(it->first)) it = g_statusText.erase(it);
        else ++it;
    }
    for (auto it = g_tooltips.begin(); it != g_tooltips.end();) {
        if (!IsWindow(it->first.tipHwnd)) it = g_tooltips.erase(it);
        else ++it;
    }
}

void RefreshTooltips() {
    std::vector<std::pair<TooltipKey, TooltipRecord>> tips;
    {
        LockGuard lk(&g_lock);
        tips.assign(g_tooltips.begin(), g_tooltips.end());
    }
    for (const auto& kv : tips) {
        if (!IsWindow(kv.first.tipHwnd)) continue;
        std::wstring target = g_translator.IsChinese()
            ? g_translator.Translate(kv.second.origEn, TranslateMode::Bilingual, false)
            : kv.second.origEn;
        TOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.hwnd = kv.second.ownerHwnd;
        ti.uId = kv.first.uId;
        ti.hinst = kv.second.hinst;
        ti.lpszText = const_cast<LPWSTR>(target.c_str());
        RealSendMessageW(kv.first.tipHwnd, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
    }
}

LRESULT CALLBACK MainFrameSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR uIdSubclass, DWORD_PTR) {
    if (msg == WM_COMMAND && LOWORD(wParam) == IDM_VESTA_TOGGLE_LANG) {
        ToggleLanguageAndRefresh();
        return 0;
    }
    if (msg == WM_INITMENUPOPUP) {
        ScopedGuard guard;
        if (guard.active) {
            EnsureTranslatorInitialized();
            HMENU hPopup = reinterpret_cast<HMENU>(wParam);
            if (hPopup && IsMenu(hPopup)) {
                SyncMenuRecursive(hPopup, false);
            }
        }
    }
    if (msg == WM_NCDESTROY) {
        {
            LockGuard lk(&g_lock);
            g_mainFrames.erase(hwnd);
        }
        RemoveWindowSubclass(hwnd, MainFrameSubclassProc, uIdSubclass);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

// ---------------- Hook Implementations ----------------
BOOL WINAPI HookAppendMenuW(HMENU hMenu, UINT uFlags, UINT_PTR uIDNewItem, LPCWSTR lpNewItem) {
    ScopedGuard guard;
    if (!guard.active || !lpNewItem || IS_INTRESOURCE(lpNewItem) || (uFlags & (MF_BITMAP | MF_OWNERDRAW | MF_SEPARATOR))) {
        return RealAppendMenuW(hMenu, uFlags, uIDNewItem, lpNewItem);
    }
    EnsureTranslatorInitialized();
    std::wstring orig(lpNewItem);
    bool isPopup = (uFlags & MF_POPUP) != 0;
    HMENU hSub = isPopup ? reinterpret_cast<HMENU>(uIDNewItem) : nullptr;
    RecordMenuString(hMenu, uFlags, isPopup, uIDNewItem, hSub, orig);

    std::wstring translated = g_translator.IsChinese()
        ? g_translator.Translate(orig, GetMenuMode(hMenu), true)
        : orig;
    return RealAppendMenuW(hMenu, uFlags, uIDNewItem, translated.c_str());
}

BOOL WINAPI HookInsertMenuW(HMENU hMenu, UINT uPosition, UINT uFlags, UINT_PTR uIDNewItem, LPCWSTR lpNewItem) {
    ScopedGuard guard;
    if (!guard.active || !lpNewItem || IS_INTRESOURCE(lpNewItem) || (uFlags & (MF_BITMAP | MF_OWNERDRAW | MF_SEPARATOR))) {
        return RealInsertMenuW(hMenu, uPosition, uFlags, uIDNewItem, lpNewItem);
    }
    EnsureTranslatorInitialized();
    std::wstring orig(lpNewItem);
    bool isPopup = (uFlags & MF_POPUP) != 0;
    HMENU hSub = isPopup ? reinterpret_cast<HMENU>(uIDNewItem) : nullptr;
    RecordMenuString(hMenu, uFlags, isPopup, uIDNewItem, hSub, orig);

    std::wstring translated = g_translator.IsChinese()
        ? g_translator.Translate(orig, GetMenuMode(hMenu), true)
        : orig;
    return RealInsertMenuW(hMenu, uPosition, uFlags, uIDNewItem, translated.c_str());
}

static bool IsStringMenuItemInfo(LPCMENUITEMINFOW lpmi) {
    if (!lpmi || !lpmi->dwTypeData || IS_INTRESOURCE(lpmi->dwTypeData)) return false;
    if ((lpmi->fType & (MFT_SEPARATOR | MFT_BITMAP | MFT_OWNERDRAW)) != 0) return false;
    if ((lpmi->fMask & MIIM_STRING) != 0) return true;
    if ((lpmi->fMask & MIIM_TYPE) != 0) return true;
    return false;
}

BOOL WINAPI HookInsertMenuItemW(HMENU hMenu, UINT item, BOOL fByPosition, LPCMENUITEMINFOW lpmi) {
    ScopedGuard guard;
    if (!guard.active || !IsStringMenuItemInfo(lpmi)) {
        return RealInsertMenuItemW(hMenu, item, fByPosition, lpmi);
    }
    EnsureTranslatorInitialized();
    std::wstring orig(lpmi->dwTypeData);
    bool isPopup = (lpmi->fMask & MIIM_SUBMENU) && lpmi->hSubMenu != nullptr;
    RecordMenuString(hMenu, 0, isPopup, lpmi->wID, lpmi->hSubMenu, orig);

    std::wstring translated = g_translator.IsChinese()
        ? g_translator.Translate(orig, GetMenuMode(hMenu), true)
        : orig;
    MENUITEMINFOW copy = *lpmi;
    copy.dwTypeData = const_cast<LPWSTR>(translated.c_str());
    copy.cch = static_cast<UINT>(translated.size());
    return RealInsertMenuItemW(hMenu, item, fByPosition, &copy);
}

BOOL WINAPI HookModifyMenuW(HMENU hMenu, UINT uPosition, UINT uFlags, UINT_PTR uIDNewItem, LPCWSTR lpNewItem) {
    ScopedGuard guard;
    if (!guard.active || !lpNewItem || IS_INTRESOURCE(lpNewItem) || (uFlags & (MF_BITMAP | MF_OWNERDRAW | MF_SEPARATOR))) {
        return RealModifyMenuW(hMenu, uPosition, uFlags, uIDNewItem, lpNewItem);
    }
    EnsureTranslatorInitialized();
    std::wstring orig(lpNewItem);
    bool isPopup = (uFlags & MF_POPUP) != 0;
    HMENU hSub = isPopup ? reinterpret_cast<HMENU>(uIDNewItem) : nullptr;
    RecordMenuString(hMenu, uFlags, isPopup, uIDNewItem, hSub, orig);

    std::wstring translated = g_translator.IsChinese()
        ? g_translator.Translate(orig, GetMenuMode(hMenu), true)
        : orig;
    return RealModifyMenuW(hMenu, uPosition, uFlags, uIDNewItem, translated.c_str());
}

BOOL WINAPI HookSetMenuItemInfoW(HMENU hMenu, UINT item, BOOL fByPosition, LPCMENUITEMINFOW lpmi) {
    ScopedGuard guard;
    if (!guard.active || !IsStringMenuItemInfo(lpmi)) {
        return RealSetMenuItemInfoW(hMenu, item, fByPosition, lpmi);
    }
    EnsureTranslatorInitialized();
    std::wstring orig(lpmi->dwTypeData);
    if (IsToggleButtonText(orig)) {
        return RealSetMenuItemInfoW(hMenu, item, fByPosition, lpmi);
    }

    MENUITEMINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = MIIM_ID | MIIM_SUBMENU;
    GetMenuItemInfoW(hMenu, item, fByPosition, &info);
    bool isPopup = info.hSubMenu != nullptr;
    RecordMenuString(hMenu, 0, isPopup, info.wID, info.hSubMenu, orig);

    std::wstring translated = g_translator.IsChinese()
        ? g_translator.Translate(orig, GetMenuMode(hMenu), true)
        : orig;
    MENUITEMINFOW copy = *lpmi;
    copy.dwTypeData = const_cast<LPWSTR>(translated.c_str());
    copy.cch = static_cast<UINT>(translated.size());
    return RealSetMenuItemInfoW(hMenu, item, fByPosition, &copy);
}

BOOL WINAPI HookSetMenu(HWND hWnd, HMENU hMenu) {
    ScopedGuard guard;
    BOOL ok = RealSetMenu(hWnd, hMenu);
    if (!guard.active || !ok || !hWnd || !hMenu) return ok;

    EnsureTranslatorInitialized();
    if (GetParent(hWnd) == nullptr) {
        {
            LockGuard lk(&g_lock);
            g_menus[hMenu].isTopLevelBar = true;
            g_mainFrames.insert(hWnd);
        }
        SetWindowSubclass(hWnd, MainFrameSubclassProc, kMainFrameSubclassId, 0);
        SyncMenuRecursive(hMenu, true);
        DrawMenuBar(hWnd);
    }
    return ok;
}

BOOL WINAPI HookTrackPopupMenu(HMENU hMenu, UINT uFlags, int x, int y, int nReserved, HWND hWnd, CONST RECT* prcRect) {
    ScopedGuard guard;
    if (guard.active && hMenu) {
        EnsureTranslatorInitialized();
        SyncMenuRecursive(hMenu, false);
    }
    return RealTrackPopupMenu(hMenu, uFlags, x, y, nReserved, hWnd, prcRect);
}

HWND WINAPI HookCreateWindowExW(DWORD dwExStyle, LPCWSTR lpClassName, LPCWSTR lpWindowName, DWORD dwStyle,
                                int X, int Y, int nWidth, int nHeight, HWND hWndParent, HMENU hMenu,
                                HINSTANCE hInstance, LPVOID lpParam) {
    ScopedGuard guard;
    if (!guard.active || !lpWindowName || IS_INTRESOURCE(lpWindowName) || lpWindowName[0] == L'\0') {
        return RealCreateWindowExW(dwExStyle, lpClassName, lpWindowName, dwStyle, X, Y, nWidth, nHeight, hWndParent, hMenu, hInstance, lpParam);
    }
    EnsureTranslatorInitialized();

    bool isEdit = false;
    if (!IS_INTRESOURCE(lpClassName) && lpClassName) {
        if (_wcsicmp(lpClassName, L"Edit") == 0 || _wcsnicmp(lpClassName, L"RICHEDIT", 8) == 0) isEdit = true;
    }
    if (isEdit) {
        return RealCreateWindowExW(dwExStyle, lpClassName, lpWindowName, dwStyle, X, Y, nWidth, nHeight, hWndParent, hMenu, hInstance, lpParam);
    }

    std::wstring orig(lpWindowName);
    bool isTitle = !(dwStyle & WS_CHILD) && ((dwStyle & WS_CAPTION) == WS_CAPTION);
    TranslateMode mode = isTitle ? TranslateMode::Bilingual : TranslateMode::Compact;
    std::wstring target = g_translator.IsChinese() ? g_translator.Translate(orig, mode, false) : orig;

    HWND hwnd = RealCreateWindowExW(dwExStyle, lpClassName, target.c_str(), dwStyle, X, Y, nWidth, nHeight, hWndParent, hMenu, hInstance, lpParam);
    if (hwnd) {
        LockGuard lk(&g_lock);
        g_hwndText[hwnd] = { orig, isTitle };
    }
    return hwnd;
}

BOOL WINAPI HookSetWindowTextW(HWND hWnd, LPCWSTR lpString) {
    ScopedGuard guard;
    if (!guard.active || !hWnd || !lpString || IsEditableClass(hWnd)) {
        return RealSetWindowTextW(hWnd, lpString);
    }
    EnsureTranslatorInitialized();
    std::wstring orig(lpString);
    bool isTitle = IsTitleWindow(hWnd);
    {
        LockGuard lk(&g_lock);
        g_hwndText[hWnd] = { orig, isTitle };
    }
    TranslateMode mode = isTitle ? TranslateMode::Bilingual : TranslateMode::Compact;
    std::wstring target = g_translator.IsChinese() ? g_translator.Translate(orig, mode, false) : orig;
    return RealSetWindowTextW(hWnd, target.c_str());
}

LRESULT WINAPI HookSendMessageW(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam) {
    ScopedGuard guard;
    if (!guard.active || !hWnd) {
        return RealSendMessageW(hWnd, Msg, wParam, lParam);
    }

    if (Msg == WM_SETTEXT && lParam && !IsEditableClass(hWnd)) {
        EnsureTranslatorInitialized();
        std::wstring orig(reinterpret_cast<LPCWSTR>(lParam));
        bool isTitle = IsTitleWindow(hWnd);
        {
            LockGuard lk(&g_lock);
            g_hwndText[hWnd] = { orig, isTitle };
        }
        TranslateMode mode = isTitle ? TranslateMode::Bilingual : TranslateMode::Compact;
        std::wstring target = g_translator.IsChinese() ? g_translator.Translate(orig, mode, false) : orig;
        return RealSendMessageW(hWnd, Msg, wParam, reinterpret_cast<LPARAM>(target.c_str()));
    }

    if ((Msg == TCM_INSERTITEMW || Msg == TCM_SETITEMW) && lParam) {
        auto* p = reinterpret_cast<TCITEMW*>(lParam);
        if ((p->mask & TCIF_TEXT) && p->pszText && !IS_INTRESOURCE(p->pszText)) {
            EnsureTranslatorInitialized();
            std::wstring orig(p->pszText);
            std::wstring target = g_translator.IsChinese() ? g_translator.Translate(orig, TranslateMode::Compact, false) : orig;
            TCITEMW copy = *p;
            copy.pszText = const_cast<LPWSTR>(target.c_str());
            LRESULT r = RealSendMessageW(hWnd, Msg, wParam, reinterpret_cast<LPARAM>(&copy));
            int idx = (Msg == TCM_INSERTITEMW) ? static_cast<int>(r) : static_cast<int>(wParam);
            if (idx >= 0) {
                LockGuard lk(&g_lock);
                g_tabText[hWnd][idx] = orig;
            }
            return r;
        }
    }

    if ((Msg == HDM_INSERTITEMW || Msg == HDM_SETITEMW) && lParam) {
        auto* p = reinterpret_cast<HDITEMW*>(lParam);
        if ((p->mask & HDI_TEXT) && p->pszText && !IS_INTRESOURCE(p->pszText)) {
            EnsureTranslatorInitialized();
            std::wstring orig(p->pszText);
            std::wstring target = g_translator.IsChinese() ? g_translator.Translate(orig, TranslateMode::Compact, false) : orig;
            HDITEMW copy = *p;
            copy.pszText = const_cast<LPWSTR>(target.c_str());
            LRESULT r = RealSendMessageW(hWnd, Msg, wParam, reinterpret_cast<LPARAM>(&copy));
            int idx = (Msg == HDM_INSERTITEMW) ? static_cast<int>(r) : static_cast<int>(wParam);
            if (idx >= 0) {
                LockGuard lk(&g_lock);
                g_headerText[hWnd][idx] = orig;
            }
            return r;
        }
    }

    if ((Msg == LVM_INSERTCOLUMNW || Msg == LVM_SETCOLUMNW) && lParam) {
        auto* p = reinterpret_cast<LVCOLUMNW*>(lParam);
        if ((p->mask & LVCF_TEXT) && p->pszText && !IS_INTRESOURCE(p->pszText)) {
            EnsureTranslatorInitialized();
            std::wstring orig(p->pszText);
            std::wstring target = g_translator.IsChinese() ? g_translator.Translate(orig, TranslateMode::Compact, false) : orig;
            LVCOLUMNW copy = *p;
            copy.pszText = const_cast<LPWSTR>(target.c_str());
            LRESULT r = RealSendMessageW(hWnd, Msg, wParam, reinterpret_cast<LPARAM>(&copy));
            int idx = (Msg == LVM_INSERTCOLUMNW) ? static_cast<int>(r) : static_cast<int>(wParam);
            if (idx >= 0) {
                LockGuard lk(&g_lock);
                g_listColText[hWnd][idx] = orig;
            }
            return r;
        }
    }

    if (Msg == SB_SETTEXTW && lParam && !(LOWORD(wParam) & SBT_OWNERDRAW)) {
        EnsureTranslatorInitialized();
        std::wstring orig(reinterpret_cast<LPCWSTR>(lParam));
        int part = static_cast<int>(LOWORD(wParam));
        {
            LockGuard lk(&g_lock);
            g_statusText[hWnd][part] = orig;
        }
        std::wstring target = g_translator.IsChinese() ? g_translator.Translate(orig, TranslateMode::Compact, false) : orig;
        return RealSendMessageW(hWnd, Msg, wParam, reinterpret_cast<LPARAM>(target.c_str()));
    }

    if ((Msg == TTM_ADDTOOLW || Msg == TTM_UPDATETIPTEXTW || Msg == TTM_SETTOOLINFOW) && lParam) {
        auto* p = reinterpret_cast<TOOLINFOW*>(lParam);
        if (p->lpszText && p->lpszText != LPSTR_TEXTCALLBACKW && !IS_INTRESOURCE(p->lpszText)) {
            EnsureTranslatorInitialized();
            std::wstring orig(p->lpszText);
            {
                LockGuard lk(&g_lock);
                TooltipKey k{ hWnd, p->uId };
                g_tooltips[k] = { p->hwnd, p->hinst, orig };
            }
            std::wstring target = g_translator.IsChinese() ? g_translator.Translate(orig, TranslateMode::Bilingual, false) : orig;
            TOOLINFOW copy = *p;
            copy.lpszText = const_cast<LPWSTR>(target.c_str());
            return RealSendMessageW(hWnd, Msg, wParam, reinterpret_cast<LPARAM>(&copy));
        }
    }

    return RealSendMessageW(hWnd, Msg, wParam, lParam);
}

int WINAPI HookDrawTextW(HDC hdc, LPCWSTR lpchText, int cchText, LPRECT lprc, UINT format) {
    ScopedGuard guard;
    if (!guard.active || !lpchText || (format & DT_MODIFYSTRING)) {
        return RealDrawTextW(hdc, lpchText, cchText, lprc, format);
    }
    EnsureTranslatorInitialized();
    if (!g_translator.IsChinese()) {
        return RealDrawTextW(hdc, lpchText, cchText, lprc, format);
    }
    std::wstring orig = (cchText < 0) ? std::wstring(lpchText) : std::wstring(lpchText, static_cast<size_t>(cchText));
    std::wstring translated;
    if (g_translator.TryTranslateExactUI(orig, translated)) {
        return RealDrawTextW(hdc, translated.c_str(), static_cast<int>(translated.size()), lprc, format);
    }
    return RealDrawTextW(hdc, lpchText, cchText, lprc, format);
}

int WINAPI HookMessageBoxW(HWND hWnd, LPCWSTR lpText, LPCWSTR lpCaption, UINT uType) {
    ScopedGuard guard;
    if (!guard.active) return RealMessageBoxW(hWnd, lpText, lpCaption, uType);
    EnsureTranslatorInitialized();
    if (!g_translator.IsChinese()) return RealMessageBoxW(hWnd, lpText, lpCaption, uType);

    std::wstring tText = lpText ? g_translator.Translate(lpText, TranslateMode::Compact, false) : std::wstring();
    std::wstring tCap = lpCaption ? g_translator.Translate(lpCaption, TranslateMode::Bilingual, false) : std::wstring();
    return RealMessageBoxW(hWnd, lpText ? tText.c_str() : nullptr, lpCaption ? tCap.c_str() : nullptr, uType);
}

int WINAPI HookMessageBoxA(HWND hWnd, LPCSTR lpText, LPCSTR lpCaption, UINT uType) {
    ScopedGuard guard;
    if (!guard.active) return RealMessageBoxA(hWnd, lpText, lpCaption, uType);
    EnsureTranslatorInitialized();
    if (!g_translator.IsChinese()) return RealMessageBoxA(hWnd, lpText, lpCaption, uType);

    auto a2w = [](LPCSTR s) -> std::wstring {
        if (!s) return {};
        int n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
        if (n <= 1) return {};
        std::wstring w(n - 1, L'\0');
        MultiByteToWideChar(CP_ACP, 0, s, -1, w.data(), n - 1);
        return w;
    };
    std::wstring tText = lpText ? g_translator.Translate(a2w(lpText), TranslateMode::Compact, false) : std::wstring();
    std::wstring tCap = lpCaption ? g_translator.Translate(a2w(lpCaption), TranslateMode::Bilingual, false) : std::wstring();
    if (RealMessageBoxW) {
        return RealMessageBoxW(hWnd, lpText ? tText.c_str() : nullptr, lpCaption ? tCap.c_str() : nullptr, uType);
    }
    return MessageBoxW(hWnd, lpText ? tText.c_str() : nullptr, lpCaption ? tCap.c_str() : nullptr, uType);
}

BOOL WINAPI HookGetOpenFileNameW(LPOPENFILENAMEW ofn) {
    ScopedGuard guard;
    if (!guard.active || !ofn) return RealGetOpenFileNameW(ofn);
    EnsureTranslatorInitialized();
    if (!g_translator.IsChinese()) return RealGetOpenFileNameW(ofn);

    OPENFILENAMEW copy = *ofn;
    std::wstring tTitle;
    if (ofn->lpstrTitle) {
        tTitle = g_translator.Translate(ofn->lpstrTitle, TranslateMode::Bilingual, false);
        copy.lpstrTitle = tTitle.c_str();
    }
    return RealGetOpenFileNameW(&copy);
}

BOOL WINAPI HookGetSaveFileNameW(LPOPENFILENAMEW ofn) {
    ScopedGuard guard;
    if (!guard.active || !ofn) return RealGetSaveFileNameW(ofn);
    EnsureTranslatorInitialized();
    if (!g_translator.IsChinese()) return RealGetSaveFileNameW(ofn);

    OPENFILENAMEW copy = *ofn;
    std::wstring tTitle;
    if (ofn->lpstrTitle) {
        tTitle = g_translator.Translate(ofn->lpstrTitle, TranslateMode::Bilingual, false);
        copy.lpstrTitle = tTitle.c_str();
    }
    return RealGetSaveFileNameW(&copy);
}

BOOL WINAPI HookExtTextOutW(HDC hdc, int x, int y, UINT options, CONST RECT* lprect,
                            LPCWSTR lpString, UINT c, CONST INT* lpDx) {
    ScopedGuard guard;
    if (!guard.active || !lpString || c < 2 || (options & ETO_GLYPH_INDEX) || lpDx != nullptr) {
        return RealExtTextOutW(hdc, x, y, options, lprect, lpString, c, lpDx);
    }
    EnsureTranslatorInitialized();
    if (!g_translator.IsChinese()) {
        return RealExtTextOutW(hdc, x, y, options, lprect, lpString, c, lpDx);
    }
    std::wstring orig(lpString, c);
    std::wstring translated;
    if (g_translator.TryTranslateExactUI(orig, translated)) {
        return RealExtTextOutW(hdc, x, y, options, lprect, translated.c_str(), static_cast<UINT>(translated.size()), nullptr);
    }
    return RealExtTextOutW(hdc, x, y, options, lprect, lpString, c, lpDx);
}

BOOL WINAPI HookGetTextExtentPoint32W(HDC hdc, LPCWSTR lpString, int c, LPSIZE psizl) {
    ScopedGuard guard;
    if (!guard.active || !lpString || c < 2) {
        return RealGetTextExtentPoint32W(hdc, lpString, c, psizl);
    }
    EnsureTranslatorInitialized();
    if (!g_translator.IsChinese()) {
        return RealGetTextExtentPoint32W(hdc, lpString, c, psizl);
    }
    std::wstring orig(lpString, static_cast<size_t>(c));
    std::wstring translated;
    if (g_translator.TryTranslateExactUI(orig, translated)) {
        return RealGetTextExtentPoint32W(hdc, translated.c_str(), static_cast<int>(translated.size()), psizl);
    }
    return RealGetTextExtentPoint32W(hdc, lpString, c, psizl);
}

BOOL WINAPI HookGetTextExtentExPointW(HDC hdc, LPCWSTR lpszString, int cchString, int nMaxExtent,
                                      LPINT lpnFit, LPINT lpnDx, LPSIZE lpSize) {
    ScopedGuard guard;
    if (!guard.active || !lpszString || cchString < 2 || lpnDx != nullptr || lpnFit != nullptr) {
        return RealGetTextExtentExPointW(hdc, lpszString, cchString, nMaxExtent, lpnFit, lpnDx, lpSize);
    }
    EnsureTranslatorInitialized();
    if (!g_translator.IsChinese()) {
        return RealGetTextExtentExPointW(hdc, lpszString, cchString, nMaxExtent, lpnFit, lpnDx, lpSize);
    }
    std::wstring orig(lpszString, static_cast<size_t>(cchString));
    std::wstring translated;
    if (g_translator.TryTranslateExactUI(orig, translated)) {
        return RealGetTextExtentExPointW(hdc, translated.c_str(), static_cast<int>(translated.size()), nMaxExtent, lpnFit, lpnDx, lpSize);
    }
    return RealGetTextExtentExPointW(hdc, lpszString, cchString, nMaxExtent, lpnFit, lpnDx, lpSize);
}

// ---------------- IAT Patching ----------------
struct HookSpec {
    const char* dll;
    const char* name;
    void* hookFn;
    void** origFn;
};

void PatchSingleIAT(HMODULE hMod, const HookSpec* specs, size_t count) {
    auto* base = reinterpret_cast<BYTE*>(hMod);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return;

    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || !dir.Size) return;

    auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
    for (; imp->Name; ++imp) {
        const char* dllName = reinterpret_cast<const char*>(base + imp->Name);
        if (!imp->FirstThunk) continue;
        auto* oft = imp->OriginalFirstThunk
            ? reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk)
            : reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        auto* ft = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);

        for (; oft->u1.AddressOfData; ++oft, ++ft) {
            if (IMAGE_SNAP_BY_ORDINAL(oft->u1.Ordinal)) continue;
            auto* ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + oft->u1.AddressOfData);
            const char* fnName = reinterpret_cast<const char*>(ibn->Name);

            for (size_t i = 0; i < count; ++i) {
                if (_stricmp(dllName, specs[i].dll) == 0 && strcmp(fnName, specs[i].name) == 0) {
                    DWORD oldProt = 0;
                    if (VirtualProtect(&ft->u1.Function, sizeof(void*), PAGE_READWRITE, &oldProt)) {
                        if (*specs[i].origFn == nullptr) {
                            *specs[i].origFn = reinterpret_cast<void*>(ft->u1.Function);
                        }
                        ft->u1.Function = reinterpret_cast<ULONG_PTR>(specs[i].hookFn);
                        VirtualProtect(&ft->u1.Function, sizeof(void*), oldProt, &oldProt);
                    }
                    break;
                }
            }
        }
    }
}

} // namespace

void InstallIATHooks(HMODULE hExe) {
    if (!g_lockInit) {
        InitializeCriticalSection(&g_lock);
        g_lockInit = true;
    }

    const HookSpec specs[] = {
        { "USER32.dll", "AppendMenuW", reinterpret_cast<void*>(&HookAppendMenuW), reinterpret_cast<void**>(&RealAppendMenuW) },
        { "USER32.dll", "InsertMenuW", reinterpret_cast<void*>(&HookInsertMenuW), reinterpret_cast<void**>(&RealInsertMenuW) },
        { "USER32.dll", "InsertMenuItemW", reinterpret_cast<void*>(&HookInsertMenuItemW), reinterpret_cast<void**>(&RealInsertMenuItemW) },
        { "USER32.dll", "ModifyMenuW", reinterpret_cast<void*>(&HookModifyMenuW), reinterpret_cast<void**>(&RealModifyMenuW) },
        { "USER32.dll", "SetMenuItemInfoW", reinterpret_cast<void*>(&HookSetMenuItemInfoW), reinterpret_cast<void**>(&RealSetMenuItemInfoW) },
        { "USER32.dll", "SetMenu", reinterpret_cast<void*>(&HookSetMenu), reinterpret_cast<void**>(&RealSetMenu) },
        { "USER32.dll", "TrackPopupMenu", reinterpret_cast<void*>(&HookTrackPopupMenu), reinterpret_cast<void**>(&RealTrackPopupMenu) },
        { "USER32.dll", "CreateWindowExW", reinterpret_cast<void*>(&HookCreateWindowExW), reinterpret_cast<void**>(&RealCreateWindowExW) },
        { "USER32.dll", "SetWindowTextW", reinterpret_cast<void*>(&HookSetWindowTextW), reinterpret_cast<void**>(&RealSetWindowTextW) },
        { "USER32.dll", "SendMessageW", reinterpret_cast<void*>(&HookSendMessageW), reinterpret_cast<void**>(&RealSendMessageW) },
        { "USER32.dll", "DrawTextW", reinterpret_cast<void*>(&HookDrawTextW), reinterpret_cast<void**>(&RealDrawTextW) },
        { "USER32.dll", "MessageBoxW", reinterpret_cast<void*>(&HookMessageBoxW), reinterpret_cast<void**>(&RealMessageBoxW) },
        { "USER32.dll", "MessageBoxA", reinterpret_cast<void*>(&HookMessageBoxA), reinterpret_cast<void**>(&RealMessageBoxA) },
        { "COMDLG32.dll", "GetOpenFileNameW", reinterpret_cast<void*>(&HookGetOpenFileNameW), reinterpret_cast<void**>(&RealGetOpenFileNameW) },
        { "COMDLG32.dll", "GetSaveFileNameW", reinterpret_cast<void*>(&HookGetSaveFileNameW), reinterpret_cast<void**>(&RealGetSaveFileNameW) },
        { "GDI32.dll", "ExtTextOutW", reinterpret_cast<void*>(&HookExtTextOutW), reinterpret_cast<void**>(&RealExtTextOutW) },
        { "GDI32.dll", "GetTextExtentPoint32W", reinterpret_cast<void*>(&HookGetTextExtentPoint32W), reinterpret_cast<void**>(&RealGetTextExtentPoint32W) },
        { "GDI32.dll", "GetTextExtentExPointW", reinterpret_cast<void*>(&HookGetTextExtentExPointW), reinterpret_cast<void**>(&RealGetTextExtentExPointW) },
    };

    PatchSingleIAT(hExe, specs, sizeof(specs) / sizeof(specs[0]));

    HMODULE hUser32 = GetModuleHandleW(L"USER32.dll");
    if (hUser32) {
        RealAppendMenuW = ResolveFallback(hUser32, "AppendMenuW", RealAppendMenuW);
        RealSetMenuItemInfoW = ResolveFallback(hUser32, "SetMenuItemInfoW", RealSetMenuItemInfoW);
        RealSetWindowTextW = ResolveFallback(hUser32, "SetWindowTextW", RealSetWindowTextW);
        RealSendMessageW = ResolveFallback(hUser32, "SendMessageW", RealSendMessageW);
        RealMessageBoxW = ResolveFallback(hUser32, "MessageBoxW", RealMessageBoxW);
    }
}

void ToggleLanguageAndRefresh() {
    ScopedGuard guard;
    if (!guard.active) return;
    EnsureTranslatorInitialized();
    g_translator.ToggleChinese();
    CleanupDeadHandles();
    EnumWindows(EnumTopRefreshProc, static_cast<LPARAM>(GetCurrentProcessId()));
    RefreshTooltips();
}
