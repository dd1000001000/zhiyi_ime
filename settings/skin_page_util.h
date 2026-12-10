// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The parts of the Skin page (editor_skin_panel.cc) that need no window: the {0} filling of its
// strings, the one-time line after an import, what a failed delete of the skin in use puts back,
// and where a row of the list puts the name and its tags. Header only, so a test can use it without
// the settings window.

#ifndef CXXIME_SETTINGS_SKIN_PAGE_UTIL_H_
#define CXXIME_SETTINGS_SKIN_PAGE_UTIL_H_

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <string>
#include <vector>

#include <cxxime/skin_manage.h>
#include <cxxime/skin_package.h>

namespace cxxime {
namespace settings {
namespace skins {

// `text` with {0} .. {9} replaced, in one pass: what is put in is never looked at again; a value
// that is not given is left out.
inline std::wstring format_text(const std::wstring& text, std::initializer_list<std::wstring> values) {
    std::wstring result;
    for (std::size_t i = 0; i < text.size();) {
        if (i + 2 < text.size() && text[i] == L'{' && text[i + 1] >= L'0' && text[i + 1] <= L'9' &&
            text[i + 2] == L'}') {
            const std::size_t index = static_cast<std::size_t>(text[i + 1] - L'0');
            if (index < values.size()) result += *(values.begin() + index);
            i += 3;
        } else {
            result += text[i++];
        }
    }
    return result;
}

// The first warning (not an error) of a parse, an import or a load; nullptr when there is none.
inline const SkinDiagnostic* first_warning(const std::vector<SkinDiagnostic>& items) {
    for (const SkinDiagnostic& item : items) {
        if (!item.error) return &item;
    }
    return nullptr;
}

// The one-time line under the list after a successful import (SK-K4). The status line shows this
// note before anything else, so the skin's first warning goes on its second line in the page's
// warning wording (`warning_format`, "Note: {0}"); otherwise the warnings would stay hidden until
// the row is picked again. `text(diagnostic)` words a diagnostic as the page does.
template <typename Text>
std::wstring import_note(const SkinImportResult& result, const std::wstring& done,
                         const std::wstring& warning_format, Text text) {
    const SkinDiagnostic* warning = first_warning(result.diagnostics);
    if (!warning) return done;
    return done + L"\n" + format_text(warning_format, {text(*warning)});
}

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

// Line 1 of a row of the list: the name from `left`, then its tags ("in use", "cannot be used",
// ...) each `gap` after the one before, all before `right` (SU-SKN-03). The tags win over the end of
// a long name, which is cut (the page draws it with an ellipsis up to `name_right`), as long as the
// name keeps `min_name` (or its whole width when that is less); otherwise the last tags are left
// out first (tag_left -1), never drawn in part.
struct RowLine {
    int name_right = 0;
    std::vector<int> tag_left;  // per tag: its left edge, or -1 when it is not drawn
};

inline RowLine name_and_tags(int left, int right, int name_width, const std::vector<int>& tag_widths,
                             int gap, int min_name) {
    const int room = (std::max)(0, right - left);
    const int least_name = (std::max)(0, (std::min)((std::max)(0, name_width), min_name));
    const auto tags_room = [&](std::size_t count) {
        int total = 0;
        for (std::size_t i = 0; i < count; ++i) total += gap + (std::max)(0, tag_widths[i]);
        return total;
    };
    std::size_t shown = tag_widths.size();
    while (shown > 0 && room - tags_room(shown) < least_name) --shown;
    RowLine line;
    const int name_room = (std::max)(0, room - tags_room(shown));
    line.name_right = left + (std::min)((std::max)(0, name_width), name_room);
    int x = line.name_right;
    line.tag_left.assign(tag_widths.size(), -1);
    for (std::size_t i = 0; i < shown; ++i) {
        x += gap;
        line.tag_left[i] = x;
        x += (std::max)(0, tag_widths[i]);
    }
    return line;
}

}  // namespace skins
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_SKIN_PAGE_UTIL_H_
