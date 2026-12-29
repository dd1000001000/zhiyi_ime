// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 改错's window without drawing: the text with its changes as one string, and where the window goes.
#ifndef CXXIME_CORRECTION_LAYOUT_H_
#define CXXIME_CORRECTION_LAYOUT_H_

#include <windows.h>

#include <cstddef>
#include <string>
#include <vector>

#include <cxxime/popup_views.h>

namespace cxxime {

struct CorrectionRun {
    enum class Kind {
        kPlain,
        kGrey,     // not looked at yet
        kNumber,   // of a change that is on; one that is off has a kNumberOff
        kNumberOff,
        kRemoved,
        kAdded,
    };
    std::size_t start = 0, length = 0;  // of CorrectionText::text
    Kind kind = Kind::kPlain;
    int change = -1;                    // index into CorrectionView::changes; -1: text between them
};
struct CorrectionText {
    std::wstring text;
    std::vector<CorrectionRun> runs;    // in order, covering all of `text`
};
// Each change as its number (the first nine), the old text and the new one; a change that is off as its number and the
// old text (a grey + when it has neither, so that it can still be seen).
CorrectionText correction_text(const CorrectionView& view);

// Where a window of `size` goes for the text at `text`: below it, above when it does not fit there, else on the side with
// more room; always inside `work`.
POINT place_correction(const RECT& text, SIZE size, const RECT& work, int gap);

}  // namespace cxxime

#endif  // CXXIME_CORRECTION_LAYOUT_H_
