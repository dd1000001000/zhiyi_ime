// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#ifndef CXXIME_INSTALLER_USER_DATA_H_
#define CXXIME_INSTALLER_USER_DATA_H_

#include <string>

namespace cxxime {
namespace installer {

// Deletes Zhiyi's own files and folders (cxxime/data_files.h) in one of its data folders, for the
// uninstaller when the user chose to delete the personal data; the folder itself goes when nothing
// else is in it. The user's other files stay and count as left. Only a full path whose last folder is named exactly "zhiyi"
// is accepted. Links (junctions, symbolic links) in it are removed, never followed; a folder that
// is a link itself is kept as it is, for the user to look at. *left is the number of files, links
// and folders that were not deleted. False: the path is refused, nothing was deleted. A folder that
// does not exist is no error.
bool delete_data_folder(const std::wstring& folder, unsigned* left);

// Exit code: 0 deleted, 1 something is left, 64 path refused.
int delete_data_folder_command(const wchar_t* folder);

} // namespace installer
} // namespace cxxime

#endif // CXXIME_INSTALLER_USER_DATA_H_
