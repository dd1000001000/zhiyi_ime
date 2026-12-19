// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The window that owns the taskbar button's right-click menu (dev/design/bugs/menu_topmost.md §6.4).
// One hidden top-level window per UI thread: the menu's messages come to it, and while the menu is
// open it puts the menu back on top of "always on top" windows (a player that raises itself again
// would otherwise cover it). It never takes the foreground, so the program keeps its focus and
// composition.

#ifndef CXXIME_TSF_MENU_OWNER_H_
#define CXXIME_TSF_MENU_OWNER_H_

#include "pch.h"

namespace cxxime_tsf {

// This thread's owner window, made on first use (nullptr when it cannot be made).
HWND menu_owner_window();

// Destroys this thread's owner window (TSF deactivation; made again on the next menu).
void destroy_menu_owner_window();

// Unregisters the window class (DLL unload: its window procedure is in this DLL).
void unregister_menu_owner_class();

// How many times the menu was put back on top since the last menu opened (for the log).
int menu_raise_count();

// The menu keeps off the button: TPMPARAMS with rcExclude = `area`. False for no area.
bool menu_exclude_params(const RECT* area, TPMPARAMS* params);

}  // namespace cxxime_tsf

#endif  // CXXIME_TSF_MENU_OWNER_H_
