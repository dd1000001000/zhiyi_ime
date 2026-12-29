// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include <cxxime/view_wire.h>

#include <array>
#include <cstdint>
#include <utility>

#include <cxxime/input_limits.h>

#include "section_wire.h"

namespace cxxime {
namespace {

using section_wire::Reader;
using section_wire::Section;
using section_wire::Writer;

constexpr std::array<std::wstring MixedTexts::*, 10> kTextFields = {
    &MixedTexts::convert, &MixedTexts::commit, &MixedTexts::change,  &MixedTexts::correct,  &MixedTexts::letters,
    &MixedTexts::done,    &MixedTexts::cancel, &MixedTexts::loading, &MixedTexts::not_used, &MixedTexts::starting};

void write(Writer* out, const MixedView::Span& span) {
    out->size(span.begin);
    out->size(span.end);
}

void write(Writer* out, const std::vector<MixedView::Span>& spans) {
    out->size(spans.size());
    for (const MixedView::Span& span : spans) write(out, span);
}

MixedView::Span read_span(Reader* in, std::size_t limit) {
    MixedView::Span span;
    span.begin = in->offset(limit);
    span.end = in->offset(limit);
    in->expect(span.begin <= span.end);
    return span;
}

std::vector<MixedView::Span> read_spans(Reader* in, std::size_t limit) {
    return in->list<MixedView::Span>([&] { return read_span(in, limit); });
}

std::string encode_mixed(const MixedView& view) {
    Writer out;
    out.number(view.candidate_revision);
    out.flag(view.private_box);
    out.text(view.keys);
    write(&out, view.focused_keys);
    out.offset(view.keys_caret);
    out.text(view.text);
    out.offset(view.caret);
    write(&out, view.focus);
    out.size(view.groups.size());
    for (const std::size_t group : view.groups) out.size(group);
    write(&out, view.unsure);
    write(&out, view.fixed);
    write(&out, view.changed);
    out.number(static_cast<std::uint32_t>(view.hint));
    out.number(static_cast<std::uint32_t>(view.notice));
    out.text(view.trouble);
    return out.take();
}

bool decode_mixed(std::string_view bytes, MixedView* view) {
    Reader in(bytes);
    view->open = true;
    view->candidate_revision = in.number<std::uint64_t>();
    view->private_box = in.flag();
    view->keys = in.text();
    view->focused_keys = read_span(&in, view->keys.size());
    view->keys_caret = in.offset_or_none(view->keys.size());
    view->text = in.text();
    const std::size_t size = view->text.size();
    view->caret = in.offset_or_none(size);
    view->focus = read_span(&in, size);
    view->groups = in.list<std::size_t>([&] { return in.offset(size); });
    view->unsure = read_spans(&in, size);
    view->fixed = read_spans(&in, size);
    view->changed = read_spans(&in, size);
    view->hint = in.enumerator(MixedView::Hint::kCorrecting);
    view->notice = in.enumerator(MixedView::Notice::kStarting);
    view->trouble = in.text();
    return in.ok();
}

std::string encode_texts(const MixedTexts& texts) {
    Writer out;
    for (const auto field : kTextFields) out.text(texts.*field);
    return out.take();
}

bool decode_texts(std::string_view bytes, MixedTexts* texts) {
    Reader in(bytes);
    for (const auto field : kTextFields) texts->*field = in.wide_text();
    return in.ok();
}

std::string encode_expanded(const ExpandedCandidateView& view) {
    Writer out;
    out.number(view.revision);
    out.number(view.candidate_revision);
    out.flag(view.allowed);
    out.flag(view.expandable);
    out.flag(view.open);
    out.flag(view.has_more);
    for (const int value : {view.columns, view.row0_offset, view.row0_count, view.grid_offset, view.highlighted,
                            view.first_index, view.scroll_row, view.known_rows}) {
        out.number(static_cast<std::int32_t>(value));
    }
    out.size(view.cells.size());
    for (std::size_t i = 0; i < view.cells.size(); ++i) {
        const Candidate& cell = view.cells[i];
        const ExpandedCellPlace place = i < view.places.size() ? view.places[i] : ExpandedCellPlace{};
        out.text(cell.text);
        out.text(cell.comment);
        out.text(cell.gloss);
        out.flag(cell.recommended);
        out.flag(cell.learned);
        out.number(static_cast<std::int32_t>(place.row));
        out.number(static_cast<std::int32_t>(place.column));
        out.number(static_cast<std::int32_t>(place.span));
    }
    return out.take();
}

bool decode_expanded(std::string_view bytes, ExpandedCandidateView* view) {
    Reader in(bytes);
    view->revision = in.number<std::uint64_t>();
    view->candidate_revision = in.number<std::uint64_t>();
    view->allowed = in.flag();
    view->expandable = in.flag();
    view->open = in.flag();
    view->has_more = in.flag();
    for (int* value : {&view->columns, &view->row0_offset, &view->row0_count, &view->grid_offset, &view->highlighted,
                       &view->first_index, &view->scroll_row, &view->known_rows}) {
        *value = in.number<std::int32_t>();
    }
    in.expect(view->columns >= 0 && view->columns <= static_cast<int>(kCandidateCapacity) && view->row0_offset >= 0 &&
              view->row0_count >= 0 && view->row0_count <= static_cast<int>(kCandidateCapacity) &&
              view->grid_offset >= 0 && view->highlighted >= -1 && view->first_index >= 0 && view->scroll_row >= 0 &&
              view->known_rows >= 0 && (!view->open || view->columns > 0));
    view->cells = in.list<Candidate>([&] {
        in.expect(view->places.size() < kExpandedCandidateCapacity);
        Candidate cell;
        cell.text = in.text();
        cell.comment = in.text();
        cell.gloss = in.text();
        cell.recommended = in.flag();
        cell.learned = in.flag();
        ExpandedCellPlace place;
        place.row = in.number<std::int32_t>();
        place.column = in.number<std::int32_t>();
        place.span = in.number<std::int32_t>();
        in.expect(place.row >= 0 && place.column >= 0 && place.column < view->columns && place.span >= 1 &&
                  place.span <= view->columns - place.column);
        view->places.push_back(place);
        return cell;
    });
    return in.ok();
}

}  // namespace

std::string encode_local_view(const LocalView& view, std::size_t max_bytes) {
    std::string bytes;
    if (view.mixed.open) {
        bytes = section_wire::section(Section::kMixed, encode_mixed(view.mixed)) +
                section_wire::section(Section::kMixedTexts, encode_texts(view.texts));
        if (bytes.size() > max_bytes) bytes.clear();
    }
    if (view.expanded.open || view.expanded.allowed) {
        const std::string expanded = section_wire::section(Section::kExpanded, encode_expanded(view.expanded));
        if (bytes.size() + expanded.size() <= max_bytes) bytes += expanded;
    }
    return bytes;
}

bool decode_local_view(std::string_view bytes, LocalView* view) {
    LocalView result;
    const bool read = section_wire::read_sections(bytes, [&](Section tag, std::string_view body) {
        switch (tag) {
        case Section::kMixed: return decode_mixed(body, &result.mixed);
        case Section::kMixedTexts: return decode_texts(body, &result.texts);
        case Section::kExpanded: return decode_expanded(body, &result.expanded);
        default: return true;
        }
    });
    if (!read) return false;
    *view = std::move(result);
    return true;
}

}  // namespace cxxime
