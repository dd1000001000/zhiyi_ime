// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The fingerprint of an installed model plugin's whole folder, which the consent to run it covers
// (decided 2026-12-06, N3): any file added, removed, renamed or changed (scripts, programs, models,
// plugin.json) gives another digest, so the plugin must be confirmed again. Used by the server's
// plugin host before it starts a plugin and by Settings when the user confirms one.
//
// SHA-256 over every regular file under `folder`, recursively, sorted by relative path (UTF-8, '/'
// between the parts, case kept, ordinal byte order). For each file: the relative path's bytes, a 0
// byte, the size as 8 bytes little-endian, then the file's bytes. Folders named __pycache__ (Python's
// bytecode cache) are left out, nothing else. A junction or symbolic link inside the folder is an
// error and is never followed. Files are read in 1 MB pieces (models may be large), shared for
// reading and deleting only. An empty or unreadable folder is an error too.
#ifndef CXXIME_PLUGIN_PACKAGE_DIGEST_H_
#define CXXIME_PLUGIN_PACKAGE_DIGEST_H_

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace cxxime {

struct PackageDigest {
    bool ok = false;
    std::string hex;    // 64 lower-case hex digits when ok
    std::string error;  // English, names the path when one is at fault; empty when ok
    std::uint64_t files = 0;
    std::uint64_t bytes = 0;  // of the files' contents
    bool stopped = false;     // not ok because `stop` said so (nothing wrong with the folder)
};

PackageDigest plugin_package_digest(const std::filesystem::path& folder);
// The same; `stop` is asked between pieces (a server shutting down): true ends it with ok = false and
// `stopped` set.
PackageDigest plugin_package_digest(const std::filesystem::path& folder,
                                    const std::function<bool()>& stop);

}  // namespace cxxime

#endif  // CXXIME_PLUGIN_PACKAGE_DIGEST_H_
