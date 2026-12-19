// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/yue_colloquial.h>

#include <mutex>

#include "user_data_file.h"

namespace cxxime {

namespace {

std::mutex shared_mutex;
std::shared_ptr<const YueColloquial> shared_table;

}  // namespace

std::shared_ptr<const YueColloquial> YueColloquial::load(const std::string& path) {
    std::string text;
    if (path.empty() || !read_user_data_file(path, &text)) return nullptr;
    return parse(text);
}

std::shared_ptr<const YueColloquial> YueColloquial::parse(std::string_view text) {
    auto table = std::make_shared<YueColloquial>();
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
        if (line.size() >= 3 && line.substr(0, 3) == "\xEF\xBB\xBF") line.remove_prefix(3);  // a BOM
        if (line.empty() || line.front() == '#') continue;
        table->texts_.emplace(line);
    }
    if (table->texts_.empty()) return nullptr;
    return table;
}

std::shared_ptr<const YueColloquial> YueColloquial::shared() {
    std::lock_guard<std::mutex> lock(shared_mutex);
    return shared_table;
}

void YueColloquial::set_shared(std::shared_ptr<const YueColloquial> table) {
    std::lock_guard<std::mutex> lock(shared_mutex);
    shared_table = std::move(table);
}

}  // namespace cxxime
