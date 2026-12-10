// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "web_file_dialog.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

namespace cxxime {
namespace settings {

bool run_file_dialog(HWND owner, const FileDialogRequest& request, std::wstring* path) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileDialog> dialog;
    const bool save = request.kind == FileDialogRequest::Kind::kSave;
    HRESULT hr = save ? CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))
                      : CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
    if (FAILED(hr)) return false;
    DWORD options = 0;
    dialog->GetOptions(&options);
    options |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR;
    if (request.kind == FileDialogRequest::Kind::kFolder) options |= FOS_PICKFOLDERS;
    if (request.kind == FileDialogRequest::Kind::kOpen) options |= FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST;
    if (save) options |= FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST;
    dialog->SetOptions(options);
    if (!request.title.empty()) dialog->SetTitle(request.title.c_str());
    if (request.kind != FileDialogRequest::Kind::kFolder && !request.filters.empty()) {
        std::vector<COMDLG_FILTERSPEC> specs;
        for (const auto& filter : request.filters) specs.push_back({filter.first.c_str(), filter.second.c_str()});
        dialog->SetFileTypes(static_cast<UINT>(specs.size()), specs.data());
        dialog->SetFileTypeIndex(1);
    }
    if (save && !request.file_name.empty()) dialog->SetFileName(request.file_name.c_str());
    if (save && !request.default_extension.empty()) dialog->SetDefaultExtension(request.default_extension.c_str());
    if (request.start_in_downloads) {
        ComPtr<IShellItem> downloads;
        if (SUCCEEDED(SHGetKnownFolderItem(FOLDERID_Downloads, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&downloads)))) {
            dialog->SetDefaultFolder(downloads.Get());
        }
    }
    if (!request.start_folder.empty()) {
        ComPtr<IShellItem> folder;
        if (SUCCEEDED(SHCreateItemFromParsingName(request.start_folder.c_str(), nullptr, IID_PPV_ARGS(&folder)))) {
            dialog->SetFolder(folder.Get());
        }
    }
    if (FAILED(dialog->Show(owner))) return false;  // cancelled too
    ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(&item))) return false;
    PWSTR chosen = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &chosen)) || !chosen) return false;
    *path = chosen;
    CoTaskMemFree(chosen);
    return true;
}

}  // namespace settings
}  // namespace cxxime
