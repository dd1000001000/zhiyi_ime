// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "dictionary_settings.h"

namespace cxxime {
namespace settings {
namespace dictionary {

const std::vector<std::string>& paths() {
    static const std::vector<std::string> list = {"engine.candidate_learning"};
    return list;
}

nlohmann::json value(const Config& config, const std::string& path) {
    if (path == "engine.candidate_learning") return config.candidate_learning;
    return nullptr;
}

general::SetError set(Config& config, const std::string& path, const nlohmann::json& value) {
    if (path != "engine.candidate_learning") return general::SetError::kUnknownPath;
    if (!value.is_boolean()) return general::SetError::kWrongType;
    config.candidate_learning = value.get<bool>();
    return general::SetError::kNone;
}

}  // namespace dictionary
}  // namespace settings
}  // namespace cxxime
