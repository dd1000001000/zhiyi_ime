// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include <cxxime/popups/correction_layout.h>

#include <algorithm>
#include <string_view>

namespace cxxime {

namespace {

constexpr wchar_t kNumbers[] = L"\u00B9\u00B2\u00B3\u2074\u2075\u2076\u2077\u2078\u2079";  // superscript 1-9
constexpr std::size_t kNumberCount = 9;

void add(CorrectionText* out, std::wstring_view text, CorrectionRun::Kind kind, int change) {
    if (text.empty()) return;
    out->runs.push_back({out->text.size(), text.size(), kind, change});
    out->text += text;
}

}  // namespace

CorrectionText correction_text(const CorrectionView& view) {
    using Kind = CorrectionRun::Kind;
    CorrectionText out;
    std::wstring source = view.text;
    std::replace(source.begin(), source.end(), L'\uFFFC', L' ');  // a picture in the text: nothing to draw
    const std::wstring_view text = source;
    std::size_t at = 0;
    // The text up to `end`, grey from view.done on.
    const auto between = [&](std::size_t end) {
        const std::size_t looked_at = std::clamp(view.done, at, end);
        add(&out, text.substr(at, looked_at - at), Kind::kPlain, -1);
        add(&out, text.substr(looked_at, end - looked_at), Kind::kGrey, -1);
        at = end;
    };
    for (std::size_t i = 0; i < view.changes.size(); ++i) {
        const CorrectionView::Change& change = view.changes[i];
        const int index = static_cast<int>(i);
        between(change.start);
        if (i < kNumberCount) add(&out, std::wstring_view(&kNumbers[i], 1), change.on ? Kind::kNumber : Kind::kNumberOff, index);
        add(&out, text.substr(at, change.length), change.on ? Kind::kRemoved : Kind::kPlain, index);
        if (change.on) add(&out, change.text, Kind::kAdded, index);
        if (!change.on && change.length == 0 && i >= kNumberCount) add(&out, L"+", Kind::kNumberOff, index);
        at += change.length;
    }
    between(text.size());
    return out;
}

POINT place_correction(const RECT& text, SIZE size, const RECT& work, int gap) {
    const LONG below = work.bottom - text.bottom - gap, above = text.top - gap - work.top;
    LONG y = text.bottom + gap;
    if (size.cy > below && (size.cy <= above || above > below)) y = text.top - gap - size.cy;
    // The larger bound first: a window larger than the work area begins at its top left.
    return {(std::max)(work.left, (std::min)(text.left, work.right - size.cx)),
            (std::max)(work.top, (std::min)(y, work.bottom - size.cy))};
}

}  // namespace cxxime
