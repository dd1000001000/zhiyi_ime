// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The words of 改错's window, from the UI string tables data/ui.<language>.json (as voice_bar_text.h). A key that is
// missing falls back to English.
#ifndef CXXIME_SERVER_CORRECTION_PANEL_TEXT_H_
#define CXXIME_SERVER_CORRECTION_PANEL_TEXT_H_

#include <string>

#include "correction_ui.h"

struct CorrectionPanelText {
    std::wstring notices[static_cast<int>(CorrectionView::Notice::kNotWritten) + 1];  // Notice's order; kNone: empty
    std::wstring apply, cancel, copy;
    std::wstring skip_one, skip_this, restore_this;  // one of several changes; the only or present one; it is off
    std::wstring select, space;                      // the arrow keys' word; the name of the space key
};

CorrectionPanelText correction_panel_text_from(const std::string& json_text);
// The words of the table `code` ("zh-CN", "zh-TW", "en-US"), read from the data folder once.
const CorrectionPanelText& correction_panel_text(const std::string& code);
// The notice as shown: {0} is `count`.
std::wstring correction_notice(const CorrectionPanelText& text, CorrectionView::Notice notice, int count);

#endif  // CXXIME_SERVER_CORRECTION_PANEL_TEXT_H_
