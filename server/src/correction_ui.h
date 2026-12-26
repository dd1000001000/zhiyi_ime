// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What 改错 shows: the window under the text in the server (CorrectionPanel), a recorder of calls in tests.
#ifndef CXXIME_SERVER_CORRECTION_UI_H_
#define CXXIME_SERVER_CORRECTION_UI_H_

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/correction_wire.h>

struct CorrectionView {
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
    struct Change {
        std::size_t start = 0, length = 0;  // UTF-16 units of CorrectionView::text
        std::wstring text;
        bool on = true;
    };
    std::wstring text;                      // empty: only the notice, as a small box that goes away by itself
    std::vector<Change> changes;            // in order; the first nine have a number
    Notice notice = Notice::kNone;
    int count = 0;
    std::wstring trouble;                   // of the user's own model (plugin_trouble.h): says more than kUnavailable and kFailed
    std::size_t done = 0;                   // the text up to here has been looked at, the rest is drawn grey
    bool can_apply = false, can_copy = false;
    int current = -1;                       // index into `changes`: the one the arrow keys are at; -1: none yet
    bool reveal = false;                    // a key was pressed for it: it is scrolled into sight
};
// The text with the changes that are on.
std::wstring corrected_text(const CorrectionView& view);

class CorrectionUi {                        // calls return at once, any thread
public:
    struct Events {                         // on the window's thread, no lock held
        std::function<void(std::size_t change)> toggled;
        std::function<void()> apply;
        std::function<void()> closed;       // the time of a message is over, or another window came to the front
    };
    virtual ~CorrectionUi() = default;
    virtual bool start(Events events) = 0;
    virtual void stop() = 0;
    virtual void update_config(const std::shared_ptr<const cxxime::Config>& config) = 0;
    virtual void open(const cxxime::CorrectionStart& place) = 0;  // where; show() follows
    virtual void show(const CorrectionView& view) = 0;
    virtual void hide() = 0;
};

#endif  // CXXIME_SERVER_CORRECTION_UI_H_
