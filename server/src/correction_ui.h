// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What 改错 shows: the window under the text (CorrectionPanel), a recorder of calls in tests.
#ifndef CXXIME_SERVER_CORRECTION_UI_H_
#define CXXIME_SERVER_CORRECTION_UI_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/correction_wire.h>
#include <cxxime/popup_views.h>

// As the service sees it; the panel makes the cxxime::CorrectionView of it.
struct CorrectionState {
    enum class Notice {
        kNone,
        kWorking,
        kLoading,     // the model is being loaded for this text
        kNoChanges,
        kPrivate,
        kUnreadable,  // the program does not give its text
        kTooLong,
        kNothing,     // no text before the caret
        kBusy,        // typing or recording goes on
        kNoModel,     // not downloaded
        kUnavailable,
        kStarting,    // the user's own model did not finish starting in time
        kFailed,
        kSomeFailed,  // `count` pieces
        kLost,        // the program's text is another one now
        kNotWritten,  // the program refused the changes
    };
    using Change = cxxime::CorrectionView::Change;
    std::wstring text;                      // empty: only the notice, as a small box that goes away by itself
    std::vector<Change> changes;
    Notice notice = Notice::kNone;
    int count = 0;
    std::wstring trouble;                   // of the user's own model (plugin_trouble.h): says more than kUnavailable and kFailed
    std::size_t done = 0;
    bool can_apply = false, can_copy = false;
    int current = -1;
    bool reveal = false;
};
// The text with the changes that are on.
std::wstring corrected_text(const CorrectionState& state);

// Calls return at once. They come one at a time, from any thread.
class CorrectionUi {
public:
    using Clicked = std::function<void(std::uint32_t session, cxxime::PopupHit hit)>;  // on any thread, no lock held
    virtual ~CorrectionUi() = default;
    virtual void start(Clicked clicked) = 0;
    virtual void stop() = 0;                // `clicked` is not called any more when it returns
    virtual void update_config(const std::shared_ptr<const cxxime::Config>& config) = 0;
    virtual void open(std::uint32_t session, const cxxime::CorrectionStart& place) = 0;  // where; show() follows
    virtual void show(const CorrectionState& state) = 0;
    virtual void hide() = 0;
    virtual void copy(const std::wstring& text) = 0;  // to the clipboard
};

#endif  // CXXIME_SERVER_CORRECTION_UI_H_
