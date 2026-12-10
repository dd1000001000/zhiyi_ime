// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "plugin_translation.h"

#include <utility>

#include <cxxime/candidate_presentation.h>
#include <cxxime/glossary.h>
#include <cxxime/input_limits.h>

namespace cxxime::plugin {

namespace {

// At most `bytes` bytes, ending on a character.
std::string cut(std::string text, std::size_t bytes) {
    if (text.size() <= bytes) return text;
    std::size_t end = bytes;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
    text.resize(end);
    return text;
}

// One gloss of the plugin as a sense of `source`; empty text = none.
cxxime::mt::Translation sense(const std::string& source, const Gloss& gloss) {
    cxxime::mt::Translation out;
    out.text = cut(cxxime::mt::clean_translation(source, gloss.text), kMaxSenseBytes);
    for (const PosTag& tag : gloss.pos) out.pos.emplace_back(tag.tag, static_cast<float>(tag.p));
    return out;
}

}  // namespace

TranslateRequest translate_request(const std::vector<cxxime::mt::Item>& items, const std::string& context) {
    TranslateRequest request;
    request.context = context;
    for (const cxxime::mt::Item& item : items) request.items.push_back({item.text, item.source, item.target});
    return request;
}

std::vector<std::vector<cxxime::mt::Translation>> translation_senses(
    const std::vector<cxxime::mt::Item>& items, const std::vector<std::optional<Translation>>& answers) {
    std::vector<std::vector<cxxime::mt::Translation>> out(items.size());
    for (std::size_t i = 0; i < items.size() && i < answers.size(); ++i) {
        if (!answers[i]) continue;
        std::vector<const Gloss*> glosses{&answers[i]->gloss};
        for (const Gloss& alternative : answers[i]->alternatives) glosses.push_back(&alternative);
        for (const Gloss* gloss : glosses) {
            if (out[i].size() >= static_cast<std::size_t>(cxxime::kMaxGlossSenses)) break;
            cxxime::mt::Translation one = sense(items[i].text, *gloss);
            if (one.text.empty()) continue;
            bool repeated = false;
            for (const cxxime::mt::Translation& known : out[i]) repeated = repeated || known.text == one.text;
            if (!repeated) out[i].push_back(std::move(one));
        }
    }
    return out;
}

std::string joined_gloss(const std::vector<cxxime::mt::Translation>& senses, const cxxime::mt::PosLabels& labels) {
    std::string joined;
    for (const cxxime::mt::Translation& one : senses) {
        const std::string labelled = cxxime::mt::labelled_translation(one, labels);
        if (labelled.empty()) continue;
        if (joined.empty()) {
            joined = labelled;
            continue;
        }
        // With the separator and the terminator.
        if (joined.size() + 1 + labelled.size() + 1 > cxxime::kCandidateGlossCapacity) break;
        joined += cxxime::kGlossSenseSeparator;
        joined += labelled;
    }
    return joined;
}

}  // namespace cxxime::plugin
