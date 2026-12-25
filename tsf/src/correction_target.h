// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 改错's text in the program: read once when its key is pressed, checked and changed when the user takes the changes.

#ifndef ZHIYI_TSF_CORRECTION_TARGET_H_
#define ZHIYI_TSF_CORRECTION_TARGET_H_

#include "pch.h"

#include <cstddef>
#include <string>
#include <vector>

#include <cxxime/correction_wire.h>

class CorrectionTarget {
public:
    // The selection, at most max_chars UTF-16 units; without one the sentence before the caret, looked for in
    // sentence_chars units. `voice` (may be empty): text just put in, taken as a whole when it stands before the caret.
    // With it before_chars units of the text before it, and one more: it shows whether a sentence begins there.
    // A synchronous read-only edit session; call it while handling a key.
    cxxime::CorrectionStart read(ITfContext* context, TfClientId client, std::size_t max_chars, std::size_t sentence_chars,
                                 std::size_t before_chars, const std::wstring& voice);
    // Puts the changes in, all of them or none, in one synchronous edit session.
    cxxime::CorrectionWrite write(TfClientId client, const std::vector<cxxime::TextEdit>& edits);
    // The selection is still the one of read() (asked in OnEndEdit).
    bool same_selection(TfEditCookie ec, ITfRange* now) const;
    void clear();

private:
    friend class CorrectionReadSession;
    friend class CorrectionWriteSession;
    com_ptr<ITfContext> _context;
    com_ptr<ITfRange> _range, _selection;
    std::wstring _text;
};

#endif  // ZHIYI_TSF_CORRECTION_TARGET_H_
