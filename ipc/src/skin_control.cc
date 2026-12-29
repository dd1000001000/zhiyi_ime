// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include <cxxime/skin_control.h>

#include <utility>

#include <json.hpp>

#include <cxxime/skin_package.h>

namespace cxxime {
namespace {

using json = nlohmann::json;

// The whole file: the first part, and more until it is complete. `first` (optional) gets the first part.
bool fetch_file(const std::string& version, const std::string& file, std::uint64_t max_bytes,
                const std::function<bool()>& stop, int timeout_ms, const std::wstring& pipe_name, void* stop_event,
                std::string* bytes, SkinPart* first = nullptr) {
    std::uint64_t size = 0;
    do {
        if (stop()) return false;
        ControlMessage message;
        SkinPart part;
        if (!send_control_request(ControlMessageType::kSkinRequest,
                                  encode_skin_request({version, file, bytes->size()}), ControlMessageType::kSkinPart,
                                  &message, nullptr, timeout_ms, pipe_name, 0, stop_event) ||
            !decode_skin_part(message.payload, &part)) {
            return false;
        }
        if (bytes->empty()) size = part.size;
        if (part.size != size || size > max_bytes || part.bytes.empty() ||
            part.bytes.size() > size - bytes->size()) {
            return false;
        }
        *bytes += part.bytes;
        if (first && bytes->size() == part.bytes.size()) *first = std::move(part);
    } while (bytes->size() < size);
    return true;
}

}  // namespace

std::string encode_skin_request(const SkinPartRequest& request) {
    return json{{"version", request.version}, {"file", request.file}, {"offset", request.offset}}.dump();
}

bool decode_skin_request(const std::string& payload, SkinPartRequest* request) {
    try {
        const json document = json::parse(payload);
        *request = {document.at("version").get<std::string>(), document.at("file").get<std::string>(),
                    document.at("offset").get<std::uint64_t>()};
        return true;
    } catch (const json::exception&) {
        return false;
    }
}

std::string encode_skin_part(const SkinPart& part) {
    json document = {{"size", part.size}};
    for (const SkinPart::File& file : part.files) {
        document["files"].push_back({{"path", file.path}, {"size", file.size}});
    }
    return document.dump() + "\n" + part.bytes;
}

bool decode_skin_part(const std::string& payload, SkinPart* part) {
    const std::size_t line = payload.find('\n');
    if (line == std::string::npos) return false;
    try {
        const json document = json::parse(payload.begin(), payload.begin() + line);
        SkinPart result;
        result.size = document.at("size").get<std::uint64_t>();
        for (const json& file : document.value("files", json::array())) {
            result.files.push_back({file.at("path").get<std::string>(), file.at("size").get<std::uint64_t>()});
        }
        result.bytes = payload.substr(line + 1);
        *part = std::move(result);
        return true;
    } catch (const json::exception&) {
        return false;
    }
}

bool fetch_skin_files(const std::string& version, std::uint64_t max_bytes, const std::function<bool()>& stop,
                      std::map<std::string, std::string>* files, int timeout_ms, const std::wstring& pipe_name,
                      void* stop_event) {
    std::map<std::string, std::string> result;
    SkinPart first;
    if (!fetch_file(version, kSkinDocumentName, kSkinMaxJsonBytes, stop, timeout_ms, pipe_name, stop_event,
                    &result[kSkinDocumentName], &first) ||
        first.files.size() > kSkinMaxImages + 1) {
        return false;
    }
    std::uint64_t total = 0;
    for (const SkinPart::File& file : first.files) {
        if (file.size > max_bytes - total) return false;
        total += file.size;
    }
    for (const SkinPart::File& file : first.files) {
        std::string& bytes = result[file.path];
        if (bytes.empty() &&
            (!fetch_file(version, file.path, file.size, stop, timeout_ms, pipe_name, stop_event, &bytes) ||
             bytes.size() != file.size)) {
            return false;
        }
    }
    *files = std::move(result);
    return true;
}

}  // namespace cxxime
