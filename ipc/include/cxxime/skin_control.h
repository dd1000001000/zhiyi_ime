// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The files of the skin in use (kSkinRequest / kSkinPart), for a program whose candidate window the TSF module draws:
// Windows' search box cannot read the user's folder. Asked for only when the configuration names a version
// (Config::skin_version), so a server without these messages is never asked.
#ifndef CXXIME_SKIN_CONTROL_H_
#define CXXIME_SKIN_CONTROL_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include <cxxime/control_client.h>
#include <cxxime/control_protocol.h>

namespace cxxime {

// Of one file in an answer; the rest of CONTROL_MAX_PAYLOAD is for the line before the bytes.
constexpr std::size_t kSkinPartBytes = 48 * 1024;

// JSON.
struct SkinPartRequest {
    std::string version;  // Config::skin_version
    std::string file;     // a path inside the skin
    std::uint64_t offset = 0;
};

// One line of JSON, then the bytes.
struct SkinPart {
    struct File {
        std::string path;
        std::uint64_t size = 0;
    };
    std::vector<File> files;  // all of the skin; only with the first part of skin.json
    std::uint64_t size = 0;   // of the file asked for
    std::string bytes;        // from the offset on, as many as fit
};

std::string encode_skin_request(const SkinPartRequest& request);
bool decode_skin_request(const std::string& payload, SkinPartRequest* request);
std::string encode_skin_part(const SkinPart& part);
bool decode_skin_part(const std::string& payload, SkinPart* part);

// All files of `version`, by path. False: the server has another skin by now, or does not answer, they are more than
// `max_bytes` together, `stop` said so between two parts, or `stop_event` (a HANDLE, optional) was set.
bool fetch_skin_files(const std::string& version, std::uint64_t max_bytes, const std::function<bool()>& stop,
                      std::map<std::string, std::string>* files, int timeout_ms = CONTROL_TIMEOUT_MS,
                      const std::wstring& pipe_name = L"", void* stop_event = nullptr);

}  // namespace cxxime

#endif  // CXXIME_SKIN_CONTROL_H_
