// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "plugin_trouble.h"

#include <array>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <optional>

#include <json.hpp>

#include <cxxime/data_path.h>
#include <cxxime/input_limits.h>
#include <cxxime/model_provider.h>
#include <cxxime/ui_language.h>

namespace cxxime::plugin {

namespace {

constexpr std::size_t kReasons = static_cast<std::size_t>(Reason::kOther) + 1;
using Words = std::array<std::string, kReasons>;

// English for an unknown language, and the reason's own name for a missing key.
const Words& words_of(const std::string& table) {
    static const char* const kCodes[] = {"en-US", "zh-CN", "zh-TW"};
    static std::once_flag once[3];
    static Words words[3];
    int index = 0;
    for (int i = 0; i < 3; ++i) {
        if (table == kCodes[i]) index = i;
    }
    std::call_once(once[index], [index] {
        const std::string name = std::string("ui.") + kCodes[index] + ".json";
        std::ifstream file(std::filesystem::u8path(data_path(name.c_str())), std::ios::binary);
        const nlohmann::json json =
            nlohmann::json::parse(std::string(std::istreambuf_iterator<char>(file), {}), nullptr, false);
        for (std::size_t i = 0; i < kReasons; ++i) {
            const std::string reason = reason_name(static_cast<Reason>(i));
            const auto found = json.is_object() ? json.find("plugins.error_" + reason) : json.end();
            words[index][i] = found != json.end() && found->is_string() ? found->get<std::string>() : reason;
        }
    });
    return words[index];
}

}  // namespace

std::string trouble_text(const Trouble& trouble, const std::string& ui_language) {
    const std::string table = ime_ui_table(ui_language);
    const std::string end = (table == "en-US" ? ": " : "：") + words_of(table)[static_cast<std::size_t>(trouble.reason)];
    const std::string begin = "⚠ ";
    std::string name = trouble.plugin;
    if (begin.size() + name.size() + end.size() >= kCandidateCommentCapacity) {
        const std::string dots = "…";
        const std::size_t used = begin.size() + dots.size() + end.size() + 1;
        std::size_t cut = used < kCandidateCommentCapacity ? kCandidateCommentCapacity - used : 0;
        if (cut > name.size()) cut = name.size();
        while (cut > 0 && (static_cast<unsigned char>(name[cut]) & 0xC0) == 0x80) --cut;
        name = name.substr(0, cut) + dots;
    }
    return begin + name + end;
}

std::string trouble_text(const Host* host, Capability capability, const Config& config) {
    const std::optional<Trouble> trouble = host ? host->trouble(capability) : std::nullopt;
    return trouble ? trouble_text(*trouble, config.ui_language) : std::string();
}

std::string Notices::text(const Config& config, bool pinyin, bool jyutping, Told* told) {
    const auto own = [&](bool on, AdvancedFunction function) {
        return config.uni.enable && on && !own_model(config.plugins, function).empty() &&
               !asked_already(config.plugins, function);
    };
    const bool translates = !config.chinese_gloss_target.empty() || !config.english_gloss_target.empty();
    const struct {
        bool used;
        Capability capability;
    } live[] = {
        {config.laya.rank && !jyutping, Capability::kRank},
        {config.laya.compose && pinyin, Capability::kCompose},
        {config.laya.rank && !jyutping && own(config.uni.choice.enable, AdvancedFunction::kRank), Capability::kAdvancedRank},
        {translates, Capability::kTranslate},
    };
    for (const auto& one : live) {
        const std::string text = one.used ? trouble_text(&host_, one.capability, config) : std::string();
        if (!text.empty()) return text;
    }

    if (!config.laya.next_words) return {};
    const struct {
        bool used;
        Capability capability;
        std::uint64_t& here;
        std::uint64_t& last;
    } once[] = {
        {true, Capability::kNext, told->next, next_told_},
        {own(config.uni.predict.enable, AdvancedFunction::kNext), Capability::kAdvancedNext, told->advanced_next, advanced_next_told_},
    };
    for (const auto& one : once) {
        const std::optional<Trouble> trouble = one.used ? host_.trouble(one.capability) : std::nullopt;
        if (!trouble) continue;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (one.here != trouble->outage && one.last == trouble->outage) continue;
            one.here = one.last = trouble->outage;
        }
        return trouble_text(*trouble, config.ui_language);
    }
    return {};
}

}  // namespace cxxime::plugin
