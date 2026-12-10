// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The Dictionary and Learning pages of the WebView2 settings window (web_api_data_pages.cc): their settings, view parts and
// messages, the list of which is at the top of web_api_data_pages.cc. web_api_data.cc's register_data_handlers() runs the
// registrar that web_api_data_pages.cc sets when it is part of the program.

#ifndef CXXIME_SETTINGS_DATA_PAGES_H_
#define CXXIME_SETTINGS_DATA_PAGES_H_

#include <functional>
#include <memory>

namespace cxxime {
namespace settings {

class DataServices;  // data_services.h (not included: the other groups' tests link web_api_data.cc without update.h)
class WebApi;

// Adds the two pages to `api` with `services` (null: the base class, nothing available). Tests call it with
// fake services.
void register_data_pages(WebApi& api, std::shared_ptr<DataServices> services);

// Set by web_api_data_pages.cc (register_data_pages with make_data_services); empty where that file is not linked.
std::function<void(WebApi&)>& data_pages_registrar();

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_DATA_PAGES_H_
