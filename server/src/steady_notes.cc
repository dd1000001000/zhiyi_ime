// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "steady_notes.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <iterator>
#include <utility>
#include <vector>

namespace {

std::size_t characters(const std::string& text) {
    return static_cast<std::size_t>(
        std::count_if(text.begin(), text.end(), [](unsigned char c) { return (c & 0xC0) != 0x80; }));
}

}  // namespace

// A new line is a new beginning. A few characters taken back are not.
bool SteadyNotes::grows(const std::string& text) const {
    const bool longer = text.compare(0, text_.size(), text_) == 0;
    if (longer) return text.find('\n', text_.size()) == std::string::npos;
    return !text.empty() && text_.compare(0, text.size(), text) == 0;
}

const cxxime::FoundMemories& SteadyNotes::next(cxxime::FoundMemories found, const std::string& tag, const std::string& text,
                                               std::uint64_t revision, const cxxime::Config::UniConfig::Memory& limits) {
    const bool same_kind = revision_ == revision && tag_ == tag && notes_.pinned == found.pinned;
    const bool stay = same_kind && grows(text);
    tag_ = tag;
    text_ = text;
    revision_ = revision;

    std::vector<std::string>& kept = notes_.recalled;
    const auto in = [](const std::vector<std::string>& notes) {
        return [&notes](const std::string& note) { return std::find(notes.begin(), notes.end(), note) != notes.end(); };
    };
    // A new beginning takes what is found; the same notes as before stay in their order.
    const bool same_notes = kept.size() == found.recalled.size() && std::all_of(kept.begin(), kept.end(), in(found.recalled));
    if (!stay && !(same_kind && same_notes)) {
        notes_ = std::move(found);
        return notes_;
    }
    std::vector<std::string> added;
    std::remove_copy_if(found.recalled.begin(), found.recalled.end(), std::back_inserter(added), in(kept));
    std::size_t count = 0, length = 0;
    for (const std::vector<std::string>* notes : {&notes_.pinned, &kept, &added}) {
        count += notes->size();
        for (const std::string& note : *notes) length += characters(note);
    }
    if (count > static_cast<std::size_t>(limits.notes_per_prompt) ||
        kept.size() + added.size() > static_cast<std::size_t>(limits.found_per_prompt) ||
        length > static_cast<std::size_t>(limits.prompt_chars)) {
        // No room for all: without those that no longer fit it is what was found, and that has room.
        kept.erase(std::remove_if(kept.begin(), kept.end(), std::not_fn(in(found.recalled))), kept.end());
    }
    kept.insert(kept.end(), added.begin(), added.end());
    return notes_;
}
