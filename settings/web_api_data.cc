// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The WebView2 settings pages of this group: dictionary (learning data, backup, data folder), learning (language packs).
// How to add messages and settings: web_api_pages.h. The pages themselves are web_api_data_pages.cc (the rules:
// dictionary_page.h, learning_page.h; the work on the computer: data_services.h); it registers itself here, so the
// other groups' tests that link this file need none of it.

#include "web_api.h"
#include "web_api_pages.h"

#include "data_pages.h"

namespace cxxime {
namespace settings {

std::function<void(WebApi&)>& data_pages_registrar() {
    static std::function<void(WebApi&)> registrar;
    return registrar;
}

void register_data_handlers(WebApi& api) {
    if (data_pages_registrar()) data_pages_registrar()(api);
}

}  // namespace settings
}  // namespace cxxime
