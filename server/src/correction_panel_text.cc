// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "correction_panel_text.h"

#include <iterator>

#include "ui_table.h"

namespace {

struct Word {
    const char* key;
    const wchar_t* fallback;
};
// CorrectionState::Notice's order, from kWorking on.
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
static_assert(std::size(kNotices) == static_cast<std::size_t>(CorrectionState::Notice::kNotWritten));

}  // namespace

CorrectionPanelText correction_panel_text_from(const std::string& json_text) {
    const UiTable table(json_text);
    CorrectionPanelText text;
    for (std::size_t i = 0; i < std::size(kNotices); ++i) text.notices[i + 1] = table.word(kNotices[i].key, kNotices[i].fallback);
    text.words.apply = table.word("correct.apply", L"Replace");
    text.words.skip_one = table.word("correct.skip_one", L"Skip one");
    text.words.skip_this = table.word("correct.skip_this", L"Skip");
    text.words.restore_this = table.word("correct.restore_this", L"Restore");
    text.words.select = table.word("correct.select", L"Select");
    text.words.space = table.word("correct.space", L"Space");
    text.words.cancel = table.word("correct.cancel", L"Close");
    text.words.copy = table.word("correct.copy", L"Copy");
    return text;
}

const CorrectionPanelText& correction_panel_text(const std::string& code) {
    return words_of_table(code, correction_panel_text_from);
}

std::wstring correction_notice(const CorrectionPanelText& text, const CorrectionState& state) {
    if (!state.trouble.empty() && state.notice != CorrectionState::Notice::kSomeFailed) return state.trouble;
    std::wstring shown = text.notices[static_cast<int>(state.notice)];
    const std::size_t at = shown.find(L"{0}");
    if (at != std::wstring::npos) shown.replace(at, 3, std::to_wstring(state.count));
    return state.trouble.empty() ? shown : shown + L" · " + state.trouble;
}
