// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "correction_panel_text.h"

#include <windows.h>

#include <fstream>
#include <iterator>
#include <mutex>

#include <json.hpp>

#include <cxxime/data_path.h>

namespace {

struct Word {
    const char* key;
    const wchar_t* fallback;
};
// CorrectionView::Notice's order, from kWorking on.
constexpr Word kNotices[] = {
    {"correct.working", L"Correcting…"},
    {"correct.loading", L"Loading the model…"},
    {"correct.no_changes", L"Nothing to change"},
    {"correct.private", L"Not available in password boxes"},
    {"correct.unreadable", L"Can't read the text in this program"},
    {"correct.too_long", L"The selected text is too long"},
    {"correct.nothing", L"No text before the caret"},
    {"correct.busy", L"Not available while typing or recording"},
    {"correct.no_model", L"Download the correction model in Settings first"},
    {"correct.unavailable", L"The advanced model can't run"},
    {"correct.starting", L"The plugin is still starting, try again soon"},
    {"correct.failed", L"Didn't work, try again"},
    {"correct.some_failed", L"{0} parts failed"},
    {"correct.lost", L"The text has changed, nothing was replaced"},
    {"correct.not_written", L"Couldn't write to this program, nothing was replaced"},
};
static_assert(std::size(kNotices) == static_cast<std::size_t>(CorrectionView::Notice::kNotWritten));

std::wstring wide(const std::string& text) {
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
    return result;
}

std::wstring word(const nlohmann::json& table, const Word& from) {
    if (table.is_object()) {
        const auto found = table.find(from.key);
        if (found != table.end() && found->is_string() && !found->get_ref<const std::string&>().empty()) {
            return wide(found->get_ref<const std::string&>());
        }
    }
    return from.fallback;
}

}  // namespace

CorrectionPanelText correction_panel_text_from(const std::string& json_text) {
    const nlohmann::json table = nlohmann::json::parse(json_text, nullptr, false);
    CorrectionPanelText text;
    for (std::size_t i = 0; i < std::size(kNotices); ++i) text.notices[i + 1] = word(table, kNotices[i]);
    text.apply = word(table, {"correct.apply", L"Replace"});
    text.skip_one = word(table, {"correct.skip_one", L"Skip one"});
    text.skip_this = word(table, {"correct.skip_this", L"Skip"});
    text.restore_this = word(table, {"correct.restore_this", L"Restore"});
    text.select = word(table, {"correct.select", L"Select"});
    text.space = word(table, {"correct.space", L"Space"});
    text.cancel = word(table, {"correct.cancel", L"Close"});
    text.copy = word(table, {"correct.copy", L"Copy"});
    return text;
}

const CorrectionPanelText& correction_panel_text(const std::string& code) {
    static const char* const kCodes[] = {"en-US", "zh-CN", "zh-TW"};
    static std::once_flag once[3];
    static CorrectionPanelText texts[3];
    int index = 0;  // English for an unknown code
    for (int i = 0; i < 3; ++i) {
        if (code == kCodes[i]) index = i;
    }
    std::call_once(once[index], [index] {
        const std::string name = std::string("ui.") + kCodes[index] + ".json";
        std::ifstream file(wide(cxxime::data_path(name.c_str())), std::ios::binary);
        texts[index] = correction_panel_text_from(std::string(std::istreambuf_iterator<char>(file), {}));
    });
    return texts[index];
}

std::wstring correction_notice(const CorrectionPanelText& text, const CorrectionView& view) {
    if (!view.trouble.empty() && view.notice != CorrectionView::Notice::kSomeFailed) return view.trouble;
    std::wstring shown = text.notices[static_cast<int>(view.notice)];
    const std::size_t at = shown.find(L"{0}");
    if (at != std::wstring::npos) shown.replace(at, 3, std::to_wstring(view.count));
    return view.trouble.empty() ? shown : shown + L" · " + view.trouble;
}
