// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/word_counts.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <utility>

#include <cxxime/data_path.h>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/utf8_path.h>
#include <cxxime/word_gap.h>

namespace cxxime {

std::shared_ptr<const WordCounts> WordCounts::shared(bool traditional) {
    static std::mutex mutex;
    static std::array<std::weak_ptr<const WordCounts>, 2> lists;
    static std::array<std::string, 2> paths;
    std::string path = data_path(traditional ? "words.zh-Hant.tsv" : "words.zh-Hans.tsv");
    if (traditional) path = hant_resource_path("data/words.zh-Hant.tsv", path);
    if (path.empty()) return nullptr;
    const std::lock_guard<std::mutex> lock(mutex);
    std::string& previous = paths[traditional ? 1 : 0];
    std::weak_ptr<const WordCounts>& kept = lists[traditional ? 1 : 0];
    if (previous == path) {
        if (std::shared_ptr<const WordCounts> list = kept.lock()) return list;
    }
    std::string text;
    if (!read_text_file_utf8(path, &text)) return nullptr;
    previous = path;
    std::shared_ptr<const WordCounts> list = parse(std::move(text), traditional ? ScriptConverter::shared() : nullptr);
    kept = list;
    return list;
}

std::shared_ptr<const WordCounts> WordCounts::parse(std::string text, std::shared_ptr<const ScriptConverter> converter) {
    constexpr std::string_view kTotal = "#total\t";
    auto list = std::make_shared<WordCounts>();
    list->text_ = std::move(text);
    list->converter_ = std::move(converter);
    const std::string& all = list->text_;
    double total = 0.0;
    std::string_view before;
    for (std::size_t begin = 0; begin < all.size();) {
        const std::size_t end = (std::min)(all.find('\n', begin), all.size());
        const std::string_view line(all.data() + begin, end - begin);
        if (line.substr(0, kTotal.size()) == kTotal) {
            total = std::strtod(all.c_str() + begin + kTotal.size(), nullptr);
        } else if (!line.empty() && line[0] != '#') {
            const std::string_view word = line.substr(0, line.find('\t'));
            if (word.size() == line.size() || word <= before) return nullptr;
            before = word;
            list->lines_.push_back(static_cast<std::uint32_t>(begin));
        }
        begin = end + 1;
    }
    if (list->lines_.empty() || total < 1.0) return nullptr;
    list->lines_.shrink_to_fit();
    list->log_total_ = std::log10(total);
    return list;
}

std::string WordCounts::in_list_forms(std::string_view text) const {
    if (!converter_) return std::string(text);
    return converter_->apply_variants(converter_->apply_variants(text, Variant::kHongKong), Variant::kTaiwan);
}

std::string_view WordCounts::word_at(std::uint32_t line) const {
    return std::string_view(text_).substr(line, text_.find('\t', line) - line);
}

std::optional<double> WordCounts::log_p(std::string_view word) const {
    const auto found = std::lower_bound(lines_.begin(), lines_.end(), word,
                                        [&](std::uint32_t line, std::string_view wanted) { return word_at(line) < wanted; });
    if (found != lines_.end() && word_at(*found) == word) {
        const double count = std::strtod(text_.c_str() + *found + word.size() + 1, nullptr);
        return std::log10((std::max)(count, 1.0)) - log_total_;
    }
    std::size_t end = 0;
    if (!word.empty()) utf8_code_point_at(word, &end);
    if (end == 0 || end != word.size()) return std::nullopt;
    return -log_total_;
}

}  // namespace cxxime
