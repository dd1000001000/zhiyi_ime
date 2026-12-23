// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#ifndef CXXIME_INSTALLER_USER_DATA_H_
#define CXXIME_INSTALLER_USER_DATA_H_

#include <string>

namespace cxxime {
namespace installer {

// Deletes one of Zhiyi's data folders with everything in it, for the uninstaller when the user
// chose to delete the personal data. Only a full path whose last folder is named exactly "zhiyi"
// is accepted. Links (junctions, symbolic links) in it are removed, never followed; a folder that
// is a link itself is kept as it is, for the user to look at. *left is the number of files, links
// and folders that were not deleted. False: the path is refused, nothing was deleted. A folder that does not exist is no error.
bool delete_data_folder(const std::wstring& folder, unsigned* left);

// Exit code: 0 deleted, 1 something is left, 64 path refused.
int delete_data_folder_command(const wchar_t* folder);

} // namespace installer
} // namespace cxxime

#endif // CXXIME_INSTALLER_USER_DATA_H_
