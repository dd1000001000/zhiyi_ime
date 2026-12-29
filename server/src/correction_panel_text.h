// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The words of 改错's window, from the UI string tables (ui_table.h).
#ifndef CXXIME_SERVER_CORRECTION_PANEL_TEXT_H_
#define CXXIME_SERVER_CORRECTION_PANEL_TEXT_H_

#include <string>

#include "correction_ui.h"

struct CorrectionPanelText {
    std::wstring notices[static_cast<int>(CorrectionState::Notice::kNotWritten) + 1];  // Notice's order; kNone: empty
    cxxime::CorrectionWords words;
};

CorrectionPanelText correction_panel_text_from(const std::string& json_text);
// The words of the table `code` ("zh-CN", "zh-TW", "en-US"), read from the data folder once.
const CorrectionPanelText& correction_panel_text(const std::string& code);
// The notice as shown: {0} is state.count. "" for none.
std::wstring correction_notice(const CorrectionPanelText& text, const CorrectionState& state);

#endif  // CXXIME_SERVER_CORRECTION_PANEL_TEXT_H_
