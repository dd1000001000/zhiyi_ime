// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #78: the Profile page (个人主页, settings/web/pages/profile.js). zhiyi-server keeps the counts
// (engine/include/cxxime/profile_stats.h) and writes profile_stats.json; this only reads the file. The
// page works out every total, range, streak and chart from the days itself. How to add messages:
// web_api_pages.h. Clearing the counts is the Privacy page's (profile.clear, web_api_basic.cc).
//
//   profile.get -> {name, stats}   name: the Windows account's display name (else its user name);
//                                  stats: the file as it is ({} when there is none). In test mode a
//                                  made-up year of typing ending today, never the user's file.

#include "web_api.h"
#include "web_api_pages.h"

#include <cstdint>
#include <cstdio>
#include <string>

#include <windows.h>
#define SECURITY_WIN32
#include <security.h>

#include <cxxime/data_path.h>
#include <cxxime/utf8_path.h>

#pragma comment(lib, "secur32.lib")

namespace cxxime {
namespace settings {

namespace {

using Json = nlohmann::json;

std::string account_name() {
    wchar_t name[256];
    ULONG size = static_cast<ULONG>(std::size(name));
    if (GetUserNameExW(NameDisplay, name, &size) && size > 0) return wide_to_utf8_path(std::wstring(name, size));
    DWORD length = static_cast<DWORD>(std::size(name));
    if (GetUserNameW(name, &length) && length > 1) return wide_to_utf8_path(std::wstring(name, length - 1));
    return {};
}

// Days since 1970-01-01 and back (H. Hinnant's civil calendar algorithms).
long long day_number(int y, int m, int d) {
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const long long yoe = y - era * 400;
    const long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

std::string day_text(long long z) {
    z += 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const long long doe = z - era * 146097;
    const long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long long mp = (5 * doy + 2) / 153;
    const int d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    const int m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    const int y = static_cast<int>(yoe + era * 400 + (m <= 2));
    char text[16];
    std::snprintf(text, sizeof(text), "%04d-%02d-%02d", y, m, d);
    return text;
}

// Test mode: 300 days of made-up typing ending today, the same every time (a fixed generator), with
// days off, the built-in word model (updated 20 days ago), the translator and a voice model; no plugin.
Json sample_stats() {
    SYSTEMTIME now;
    GetLocalTime(&now);
    const long long today = day_number(now.wYear, now.wMonth, now.wDay);
    std::uint32_t seed = 78;
    auto next = [&seed](int lo, int hi) {
        seed = seed * 1664525u + 1013904223u;
        return lo + static_cast<int>((seed >> 8) % static_cast<std::uint32_t>(hi - lo + 1));
    };
    Json days = Json::object();
    for (long long day = today - 299; day <= today; ++day) {
        const int weekday = static_cast<int>(((day % 7) + 11) % 7);  // 0 = Monday
        if (next(0, 99) < (weekday >= 5 ? 45 : 10)) continue;        // a day off
        const int volume = next(weekday >= 5 ? 200 : 900, weekday >= 5 ? 2500 : 7000);
        Json typing;
        typing["hans"]["full"] = {{"han", volume}, {"latin", volume / next(25, 60)}, {"commits", volume / 3}};
        if (next(0, 9) < 3) typing["hans"]["voice"] = {{"han", next(80, 600)}, {"commits", next(3, 20)}};
        typing["hans"]["next"] = {{"han", volume / next(12, 20)}, {"commits", volume / 30}};
        if (next(0, 9) < 2) typing["hant"]["zhuyin"] = {{"han", next(50, 900)}, {"commits", next(20, 200)}};
        typing["en"]["english"] = {{"latin", next(20, 400)}, {"commits", next(10, 200)}};
        Json models;
        const char* model = day < today - 20 ? "builtin:zhiyi_feather_1212" : "builtin:zhiyi_feather_1222";
        const int words = volume / 4;
        const int sentences = volume / 25;
        const int shown = volume / 3;
        const int taken = shown * next(10, 17) / 100;
        models[model]["word"] = {{"use", words}, {"top", words * next(88, 95) / 100}, {"helped", words * next(3, 7) / 100}};
        models[model]["sentence"] = {
            {"use", sentences}, {"top", sentences * next(52, 70) / 100}, {"helped", sentences * next(8, 16) / 100}};
        models[model]["next"] = {{"shown", shown}, {"taken", taken}, {"first", taken * next(50, 70) / 100}};
        models[model]["word"]["lat"] = {0, words / 6, words / 2, words / 4, words / 20, words / 100, 0, 0, 0};
        if (next(0, 9) < 3) {
            const int pages = next(2, 30);
            models["builtin:translator"]["translate"] = {{"use", pages}};
            models["builtin:translator"]["translate"]["lat"] = {0, 0, 0, 0, 0, pages / 4, pages / 2, pages - pages / 4 - pages / 2, 0};
        }
        if (typing["hans"].contains("voice")) {
            const int clips = typing["hans"]["voice"]["commits"];
            models["builtin:sensevoice"]["voice"] = {{"use", clips}, {"han", typing["hans"]["voice"]["han"]}};
            models["builtin:sensevoice"]["voice"]["lat"] = {0, 0, 0, 0, 0, 0, clips / 3, clips - clips / 3, 0};
        }
        days[day_text(day)] = {{"typing", typing}, {"models", models}};
    }
    return {{"version", 1}, {"first_day", day_text(today - 299)}, {"latency_bounds_ms", {2, 5, 10, 20, 50, 100, 200, 500}},
            {"names", Json::object()}, {"days", days}};
}

Json read_stats() {
    std::string text;
    if (!read_text_file_utf8(user_data_path("profile_stats.json"), &text)) return Json::object();
    Json stats = Json::parse(text, nullptr, false);
    return stats.is_object() ? stats : Json::object();
}

}  // namespace

void register_profile_handlers(WebApi& api) {
    WebApi* self = &api;
    api.on("profile.get", [self](const Json&, const WebBridge::Reply& reply) {
        if (self->host().test_mode()) return reply.ok({{"name", "Zhiyi Test"}, {"stats", sample_stats()}});
        reply.ok({{"name", account_name()}, {"stats", read_stats()}});
    });
}

}  // namespace settings
}  // namespace cxxime
