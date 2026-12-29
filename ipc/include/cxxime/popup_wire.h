// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The popups on their way to a text service that draws them itself (kClientCapabilityLocalPopups): sections behind the
// answer to any of its requests, as in view_wire.h. A popup without a section is not shown.
#ifndef CXXIME_POPUP_WIRE_H_
#define CXXIME_POPUP_WIRE_H_

#include <cstddef>
#include <string>
#include <string_view>

#include <cxxime/popup_views.h>
#include <cxxime/view_wire.h>

namespace cxxime {

// "" when nothing is shown, or when it does not fit in `max_bytes`.
std::string encode_popup_views(const PopupViews& views, std::size_t max_bytes = kMaxLocalViewBytes);
// False: malformed, and `views` is left alone. The sections of view_wire.h are passed over.
bool decode_popup_views(std::string_view bytes, PopupViews* views);

}  // namespace cxxime

#endif  // CXXIME_POPUP_WIRE_H_
