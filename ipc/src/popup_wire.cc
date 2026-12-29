// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include <cxxime/popup_wire.h>

#include <array>
#include <cstdint>
#include <utility>

#include "section_wire.h"

namespace cxxime {
namespace {

using section_wire::Reader;
using section_wire::Section;
using section_wire::Writer;

constexpr std::uint32_t kLongestMs = 60000;

constexpr std::array<COLORREF PopupStyle::*, 6> kColors = {&PopupStyle::background, &PopupStyle::text,   &PopupStyle::hint,
                                                           &PopupStyle::border,     &PopupStyle::accent, &PopupStyle::on_accent};
constexpr std::array<std::wstring CorrectionWords::*, 8> kCorrectionWords = {
    &CorrectionWords::apply,     &CorrectionWords::cancel,       &CorrectionWords::copy,   &CorrectionWords::skip_one,
    &CorrectionWords::skip_this, &CorrectionWords::restore_this, &CorrectionWords::select, &CorrectionWords::space};
constexpr std::array<std::wstring VoiceView::*, 4> kVoiceTexts = {&VoiceView::label, &VoiceView::partial, &VoiceView::time,
                                                                 &VoiceView::time_widest};
constexpr std::array<LONG RECT::*, 4> kSides = {&RECT::left, &RECT::top, &RECT::right, &RECT::bottom};

std::string encode_style(const PopupStyle& style) {
    Writer out;
    for (const auto color : kColors) out.number(static_cast<std::uint32_t>(style.*color));
    out.text(style.font);
    out.number(style.font_size);
    out.text(style.table);
    out.number(style.frame_ms);
    out.number(style.refresh_ms);
    return out.take();
}

// The numbers in the limits of config.cc.
bool decode_style(std::string_view bytes, PopupStyle* style) {
    Reader in(bytes);
    for (const auto color : kColors) style->*color = in.number<std::uint32_t>();
    style->font = in.wide_text();
    style->font_size = in.number<std::uint32_t>();
    style->table = in.text();
    style->frame_ms = in.number<std::uint32_t>();
    style->refresh_ms = in.number<std::uint32_t>();
    in.expect(style->font_size >= 8 && style->font_size <= 72);
    in.expect(style->frame_ms >= 16 && style->frame_ms <= 200);
    in.expect(style->refresh_ms >= 200 && style->refresh_ms <= 10000);
    return in.ok();
}

std::string encode_correction(const CorrectionView& view) {
    Writer out;
    out.number(view.revision);
    out.number(view.number);
    out.text(view.text);
    out.size(view.changes.size());
    for (const CorrectionView::Change& change : view.changes) {
        out.size(change.start);
        out.size(change.length);
        out.text(change.text);
        out.flag(change.on);
    }
    out.size(view.done);
    out.flag(view.can_apply);
    out.flag(view.can_copy);
    out.number(static_cast<std::int32_t>(view.current));
    out.flag(view.reveal);
    out.text(view.message);
    out.flag(view.waiting);
    for (const auto word : kCorrectionWords) out.text(view.words.*word);
    for (const auto side : kSides) out.number(static_cast<std::int32_t>(view.text_on_screen.*side));
    out.number(view.close_after_ms);
    return out.take();
}

bool decode_correction(std::string_view bytes, CorrectionView* view) {
    Reader in(bytes);
    view->revision = in.number<std::uint64_t>();
    view->number = in.number<std::uint64_t>();
    view->text = in.wide_text();
    const std::size_t size = view->text.size();
    std::size_t at = 0;
    view->changes = in.list<CorrectionView::Change>([&] {
        CorrectionView::Change change;
        change.start = in.offset(size);
        in.expect(change.start >= at);  // in order, none in another
        change.length = in.offset(size - change.start);
        at = change.start + change.length;
        change.text = in.wide_text();
        change.on = in.flag();
        return change;
    });
    view->done = in.offset(size);
    view->can_apply = in.flag();
    view->can_copy = in.flag();
    view->current = in.number<std::int32_t>();
    in.expect(view->current >= -1 && view->current < static_cast<int>(view->changes.size()));
    view->reveal = in.flag();
    view->message = in.wide_text();
    view->waiting = in.flag();
    for (const auto word : kCorrectionWords) view->words.*word = in.wide_text();
    for (const auto side : kSides) view->text_on_screen.*side = in.number<std::int32_t>();
    view->close_after_ms = in.number<std::uint32_t>();
    in.expect(view->close_after_ms <= kLongestMs);
    return in.ok();
}

std::string encode_voice(const VoiceView& view) {
    Writer out;
    out.number(view.revision);
    out.number(static_cast<std::uint32_t>(view.mode));
    for (const auto text : kVoiceTexts) out.text(view.*text);
    out.size(view.levels.size());
    for (const std::uint8_t level : view.levels) out.number(level);
    out.number(view.level_count);
    out.number(view.close_after_ms);
    return out.take();
}

bool decode_voice(std::string_view bytes, VoiceView* view) {
    Reader in(bytes);
    view->revision = in.number<std::uint64_t>();
    view->mode = in.enumerator(VoiceView::Mode::kRecognizing);
    for (const auto text : kVoiceTexts) view->*text = in.wide_text();
    view->levels = in.list<std::uint8_t>([&] { return in.number<std::uint8_t>(); });
    in.expect(view->levels.size() <= VoiceView::kMostLevels);
    view->level_count = in.number<std::uint32_t>();
    view->close_after_ms = in.number<std::uint32_t>();
    in.expect(view->close_after_ms <= kLongestMs);
    return in.ok();
}

}  // namespace

std::string encode_popup_views(const PopupViews& views, std::size_t max_bytes) {
    if (!views.any()) return {};
    std::string bytes = section_wire::section(Section::kPopupStyle, encode_style(views.style));
    if (views.correction) bytes += section_wire::section(Section::kCorrection, encode_correction(*views.correction));
    if (views.voice) bytes += section_wire::section(Section::kVoice, encode_voice(*views.voice));
    return bytes.size() <= max_bytes ? bytes : std::string();
}

bool decode_popup_views(std::string_view bytes, PopupViews* views) {
    PopupViews result;
    bool styled = false;
    const bool read = section_wire::read_sections(bytes, [&](Section tag, std::string_view body) {
        switch (tag) {
        case Section::kPopupStyle: return styled = decode_style(body, &result.style);
        case Section::kCorrection: return decode_correction(body, &result.correction.emplace());
        case Section::kVoice: return decode_voice(body, &result.voice.emplace());
        default: return true;
        }
    });
    if (!read || (result.any() && !styled)) return false;
    *views = std::move(result);
    return true;
}

}  // namespace cxxime
