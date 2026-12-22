// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The one setting of Settings > Dictionary, engine.candidate_learning (self-learning), as a JSON path
// with its check. The page's backup and data folder are dictionary_page.h.

#ifndef CXXIME_SETTINGS_DICTIONARY_SETTINGS_H_
#define CXXIME_SETTINGS_DICTIONARY_SETTINGS_H_

#include <string>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>

#include "settings_view_model.h"

namespace cxxime {
namespace settings {
namespace dictionary {

const std::vector<std::string>& paths();
nlohmann::json value(const Config& config, const std::string& path);
general::SetError set(Config& config, const std::string& path, const nlohmann::json& value);

}  // namespace dictionary
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_DICTIONARY_SETTINGS_H_
