// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "skin_control_handler.h"

#include <algorithm>
#include <utility>

#include <cxxime/skin_control.h>
#include <cxxime/skin_package.h>

void SkinControlHandler::update_config(std::shared_ptr<const cxxime::Config> config) {
    const std::lock_guard<std::mutex> lock(mutex_);
    config_ = std::move(config);
}

bool SkinControlHandler::handle_request(const std::string& payload, std::string* response) {
    std::shared_ptr<const cxxime::Config> config;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        config = config_;
    }
    cxxime::SkinPartRequest request;
    if (!cxxime::decode_skin_request(payload, &request) || !config || !config->skin_package ||
        config->skin_version.empty() || request.version != config->skin_version) {
        return false;
    }
    const std::vector<cxxime::SkinFile>& files = config->skin_package->files;
    const auto file = std::find_if(files.begin(), files.end(),
                                   [&](const cxxime::SkinFile& known) { return known.path == request.file; });
    if (file == files.end() || request.offset > file->size) return false;

    cxxime::SkinPart part;
    part.size = file->size;
    if (request.offset == 0 && file == files.begin()) {
        for (const cxxime::SkinFile& known : files) part.files.push_back({known.path, known.size});
    }
    const auto count = static_cast<std::size_t>(
        (std::min)(std::uint64_t{cxxime::kSkinPartBytes}, file->size - request.offset));
    if (!cxxime::read_skin_file(*file, request.offset, count, &part.bytes)) return false;
    *response = cxxime::encode_skin_part(part);
    return true;
}
