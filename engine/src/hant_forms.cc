// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/hant_forms.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <cxxime/logging.h>
#include <cxxime/utf8_path.h>

#include "candidate_tiers.h"

namespace cxxime {

namespace {

std::string weight_key(std::string_view text, std::string_view syllables) {
    std::string key(text);
    key += '\t';
    key += syllables;
    return key;
}

std::string_view variant_id(Variant variant) {
    switch (variant) {
    case Variant::kTaiwan: return "tw";
    case Variant::kHongKong: return "hk";
    case Variant::kGeneric: break;
    }
    return "generic";
}

// The Top-N index's score groups (scripts/build_pinyin_topn.py, pinyin_translator.cc): each a base
// and a log score of at most kMaxLogScore over it; below kExtensionBase the rare characters.
constexpr int kCompleteBase = 60000000;
constexpr double kLogScale = 500000.0;
constexpr int kMaxLogScore = 14999999;

int group_base(int score) {
    if (score >= kCompleteBase) return kCompleteBase;
    if (score >= candidate_tiers::kCompletionBase) return candidate_tiers::kCompletionBase;
    if (score >= candidate_tiers::kExtensionBase) return candidate_tiers::kExtensionBase;
    return -1;  // a rare character's score: left as it is
}

}  // namespace

HantForms::HantForms(Variant variant, std::string_view regions_text,
                     std::shared_ptr<const ScriptConverter> converter)
    : variant_(variant), converter_(std::move(converter)) {
    if (variant_ == Variant::kGeneric) return;  // generic: no rows, no forms
    const std::string_view id = variant_id(variant_);
    std::size_t start = 0;
    while (start < regions_text.size()) {
        std::size_t end = regions_text.find('\n', start);
        if (end == std::string_view::npos) end = regions_text.size();
        std::string_view line = regions_text.substr(start, end - start);
        start = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty() || line[0] == '#') continue;
        // variant, text, syllables, weight
        std::string_view fields[4];
        std::size_t count = 0;
        for (std::size_t from = 0; count < 4;) {
            const std::size_t tab = line.find('\t', from);
            fields[count++] = line.substr(from, tab == std::string_view::npos ? std::string_view::npos : tab - from);
            if (tab == std::string_view::npos) break;
            from = tab + 1;
        }
        if (count != 4 || fields[0] != id || fields[1].empty() || fields[2].empty()) continue;
        const int weight = std::atoi(std::string(fields[3]).c_str());
        if (weight > 0) {
            weights_[weight_key(fields[1], fields[2])] = weight;
            weighted_syllables_.emplace(fields[2]);
        }
    }
}

std::shared_ptr<const HantForms> HantForms::load(Variant variant, const std::string& regions_path,
                                                 std::shared_ptr<const ScriptConverter> converter) {
    std::string text;
    if (variant != Variant::kGeneric && !regions_path.empty() && !read_text_file_utf8(regions_path, &text)) {
        CXXIME_LOG(L"HantForms: cannot read %ls; no regional weights", utf8_to_wide_path(regions_path).c_str());
        text.clear();
    }
    return std::make_shared<const HantForms>(variant, text, std::move(converter));
}

int HantForms::weight(std::string_view text, std::string_view syllables) const {
    if (weights_.empty()) return 0;
    const auto found = weights_.find(weight_key(text, syllables));
    return found == weights_.end() ? 0 : found->second;
}

bool HantForms::weights_syllables(std::string_view syllables) const {
    return !weighted_syllables_.empty() && weighted_syllables_.count(std::string(syllables)) != 0;
}

std::string HantForms::shown(std::string_view text) const {
    if (!converter_ || variant_ == Variant::kGeneric) return std::string(text);
    return converter_->apply_variants(text, variant_);
}

std::string HantForms::taiwan(std::string_view text) const {
    return converter_ ? converter_->apply_variants(text, Variant::kTaiwan) : std::string(text);
}

void HantForms::apply(Candidate& candidate, int frequency_boost) const {
    const int region = weight(candidate.text, candidate.syllables);
    if (region > candidate.source_frequency) {
        candidate.source_frequency = region;
        candidate.frequency = region + frequency_boost;
    }
    if (converter_ && variant_ != Variant::kGeneric) candidate.text = shown(candidate.text);
    candidate.traditional = true;
}

void HantForms::apply_topn(std::vector<Candidate>& candidates) const {
    bool moved = false;
    for (Candidate& candidate : candidates) {
        const int region = weight(candidate.text, candidate.syllables);
        if (region > candidate.source_frequency) {
            const int base = group_base(candidate.frequency);
            if (base >= 0) {
                const double gain = kLogScale * (std::log(region + 1.0) - std::log(candidate.source_frequency + 1.0));
                const double score = (std::min)(static_cast<double>(candidate.frequency) + std::round(gain),
                                                static_cast<double>(base) + kMaxLogScore);
                candidate.frequency = static_cast<int>(score);
                moved = true;
            }
            candidate.source_frequency = region;
        }
        if (converter_ && variant_ != Variant::kGeneric) candidate.text = shown(candidate.text);
        candidate.traditional = true;
    }
    if (moved) {
        std::stable_sort(candidates.begin(), candidates.end(),
                         [](const Candidate& a, const Candidate& b) { return a.frequency > b.frequency; });
    }
}

}  // namespace cxxime
