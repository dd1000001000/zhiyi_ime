// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The file and folder dialogs of the WebView2 settings window (WebApiHost::pick_file, web_api.h):
// IFileOpenDialog / IFileSaveDialog owned by the window, so the system makes it modal.

#ifndef CXXIME_SETTINGS_WEB_FILE_DIALOG_H_
#define CXXIME_SETTINGS_WEB_FILE_DIALOG_H_

#include <string>
#include <utility>
#include <vector>

#include <windows.h>

namespace cxxime {
namespace settings {

struct FileDialogRequest {
    enum class Kind { kOpen, kSave, kFolder };
    Kind kind = Kind::kOpen;
    std::wstring title;                                       // "" = the system's
    std::vector<std::pair<std::wstring, std::wstring>> filters;  // {name, "*.zip;*.json"}
    std::wstring file_name;          // kSave
    std::wstring default_extension;  // kSave, without the dot
    bool start_in_downloads = false;
    std::wstring start_folder;  // opened there (the backup's last folder); "" = the system's choice
};

// Runs the dialog (a nested message loop: call it from the window procedure, never inside a
// WebView2 event). True with the chosen path; false when cancelled or the dialog failed.
bool run_file_dialog(HWND owner, const FileDialogRequest& request, std::wstring* path);

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_WEB_FILE_DIALOG_H_
