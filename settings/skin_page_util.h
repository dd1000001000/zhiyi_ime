// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The part of the Skin page (web_api_lists.cc) that needs no window: what a failed delete of the skin
// in use puts back. Header only, so a test can use it without the settings window.

#ifndef CXXIME_SETTINGS_SKIN_PAGE_UTIL_H_
#define CXXIME_SETTINGS_SKIN_PAGE_UTIL_H_

#include <string>

namespace cxxime {
namespace settings {
namespace skins {

// What a delete of skin `id` that did not go through puts back (SK-R7, SU-DEL-11). A skin in use is
// switched away from first (skin = "", `switched_away`), so the server lets go of it; `skin_before`
// is the selection the file held then. When the delete then fails and the folder is still there,
// that selection is patched in again; a folder that is gone is not chosen again (the page would
// only show a "missing" row).
struct SkinDeleteUndo {
    bool restore = false;
    std::string skin;  // the selection to put back
};

inline SkinDeleteUndo failed_skin_delete_undo(const std::string& id, const std::string& skin_before,
                                              bool switched_away, bool folder_still_there) {
    SkinDeleteUndo undo;
    if (!switched_away || skin_before.empty()) return undo;
    if (skin_before == id && !folder_still_there) return undo;
    undo.restore = true;
    undo.skin = skin_before;
    return undo;
}

}  // namespace skins
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_SKIN_PAGE_UTIL_H_
