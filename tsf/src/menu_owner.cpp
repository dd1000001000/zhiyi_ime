// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "menu_owner.h"

#include "globals.h"

namespace cxxime_tsf {
namespace {

constexpr wchar_t kMenuOwnerClass[] = L"ZhiyiIME.MenuOwner";

thread_local HWND t_owner = nullptr;
thread_local int t_raises = 0;

LRESULT CALLBACK menu_owner_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    // Sent while the menu waits for input (TrackPopupMenuEx without TPM_NONOTIFY); lparam is the
    // menu's window. Something raised itself above it: put the menu back on top, without
    // activating anything.
    if (message == WM_ENTERIDLE && wparam == MSGF_MENU && lparam) {
        const HWND menu = reinterpret_cast<HWND>(lparam);
        if (GetTopWindow(nullptr) != menu) {
            SetWindowPos(menu, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
            ++t_raises;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

}  // namespace

HWND menu_owner_window() {
    if (t_owner && IsWindow(t_owner)) {
        t_raises = 0;
        return t_owner;
    }
    WNDCLASSEXW window_class = {sizeof(window_class)};
    window_class.lpfnWndProc = menu_owner_proc;
    window_class.hInstance = g_hInst;
    window_class.lpszClassName = kMenuOwnerClass;
    if (!RegisterClassExW(&window_class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return nullptr;
    }
    // A top-level window (a message-only one cannot own a menu that shows over other programs),
    // never shown.
    t_owner = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kMenuOwnerClass, L"", WS_POPUP,
                              0, 0, 0, 0, nullptr, nullptr, g_hInst, nullptr);
    t_raises = 0;
    return t_owner;
}

void destroy_menu_owner_window() {
    if (t_owner) {
        DestroyWindow(t_owner);
        t_owner = nullptr;
    }
}

void unregister_menu_owner_class() {
    // Fails harmlessly while a window of the class is left on another thread.
    UnregisterClassW(kMenuOwnerClass, g_hInst);
}

int menu_raise_count() {
    return t_raises;
}

bool menu_exclude_params(const RECT* area, TPMPARAMS* params) {
    if (!area || !params) return false;
    *params = {};
    params->cbSize = sizeof(*params);
    params->rcExclude = *area;
    return true;
}

}  // namespace cxxime_tsf
