// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "skin_loader.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <utility>

#include <cxxime/config_skin.h>
#include <cxxime/data_path.h>
#include <cxxime/problem_log.h>

namespace {

std::string local_file(const char* name) {
    const std::string folder = cxxime::local_data_dir();
    return folder.empty() ? std::string() : folder + name;
}

// The theme color under a skin's box (color schemes hold 0x00BBGGRR). User 2026-12-09: the
// frozen base the skin's colours come from (skin_base_scheme), not the glass themes.json now
// has, so the crash guard's flattened colours stay what they were.
cxxime::SkinColor base_background(const cxxime::Config& config,
                                  const cxxime::SkinPackage& package) {
    const cxxime::Config::SchemeColors* frozen = cxxime::skin_base_scheme(package.base);
    const auto base = config.preset_color_schemes.find(package.base);
    if (!frozen && base == config.preset_color_schemes.end()) {
        const std::uint8_t level = package.base == "moon_dark" ? 32 : 255;
        return {level, level, level, 255};
    }
    const int value = frozen ? frozen->back_color : base->second.back_color;
    return {static_cast<std::uint8_t>(value), static_cast<std::uint8_t>(value >> 8),
            static_cast<std::uint8_t>(value >> 16), 255};
}

// What the TSF modules ask for this package by (Config::skin_version). None for a skin without its
// images, whose colors they have already, for one over the limit, and where no images are drawn.
std::string version_to_offer(const cxxime::SkinPackage& package, const cxxime::Config& config) {
    std::uint64_t bytes = 0;
    for (const cxxime::SkinFile& file : package.files) bytes += file.size;
    if (package.images_disabled || package.files.empty() || config.render_backend == "gdi" ||
        bytes > std::uint64_t(config.local_skin_max_kb) * 1024) {
        return {};
    }
    return cxxime::skin_files_version(package);
}

// The crash guard: colors and geometry only, in an opaque box. Without a signature, so whoever
// draws leaves the marker alone.
std::shared_ptr<const cxxime::SkinPackage> without_images(const cxxime::SkinPackage& package,
                                                          const cxxime::SkinColor& under) {
    auto result = std::make_shared<cxxime::SkinPackage>(package);
    result->images_disabled = true;
    result->image_signature.clear();
    for (cxxime::SkinCandidate* candidate : {&result->horizontal, &result->vertical}) {
        // Colors chosen to lie on the picture (no box color, or a mostly clear one) may not be
        // readable without it: the theme's then. A translucent box color goes onto the theme's.
        std::optional<cxxime::SkinColor>& background = candidate->colors.background;
        if ((candidate->background_image && !background) || (background && background->a < 128)) {
            candidate->colors = cxxime::SkinColors{};
        } else if (background && background->a < 255) {
            background = cxxime::skin_flatten(*background, under);
        }
        candidate->background_image.reset();
        candidate->highlight_image.reset();
        candidate->preedit_icon.reset();
        candidate->shadow.reset();
        candidate->decorations.clear();
    }
    return result;
}

}  // namespace

void SkinLoader::apply(cxxime::Config* config) {
    if (!config) return;
    try {
        // Following Windows' app mode without a skin: the skin chosen for the current mode.
        Mode mode = Mode::kNone;
        if (config->skin.empty() && config->theme_follow_system &&
            !(config->skin_light.empty() && config->skin_dark.empty())) {
            mode = light_mode() ? Mode::kLight : Mode::kDark;
        }
        mode_ = mode;
        const std::string id = mode == Mode::kLight  ? config->skin_light
                               : mode == Mode::kDark ? config->skin_dark
                                                     : config->skin;
        const bool first = !applied_;
        const bool selected = applied_ && id != last_id_;
        applied_ = true;
        last_id_ = id;
        if (id.empty()) {
            if (reported_) {
                cxxime::SkinStatus status;
                status.ok = true;
                write_status(std::move(status));
                reported_ = false;
            }
            logged_.clear();
            return;
        }

        // Crash guard: a marker present at server start means the images of that version of
        // the skin were never drawn. Choosing a skin again during the run tries once more.
        const std::string marker = local_file(cxxime::kSkinLoadingMarkerName);
        if (first && !marker.empty()) crashed_ = cxxime::read_skin_loading_marker(marker);
        if (selected && !crashed_.empty()) {
            crashed_.clear();
            cxxime::remove_skin_loading_marker(marker);
        }

        cxxime::SkinLoadResult result =
            cxxime::load_skin(cxxime::default_skin_roots(), id);
        // The parser reads only the images' headers: the skin's are decoded here, and one that
        // cannot be is an error like any other. Not those the crash guard keeps off.
        if (result.ok() && image_check_) {
            const auto& package = result.package;
            std::string failed;
            if (!package->image_signature.empty() && package->image_signature != crashed_ &&
                !image_check_(*package, &failed)) {
                result.diagnostics.push_back(
                    {true, "", "图片解不开（文件损坏？）：" + failed,
                     "an image cannot be decoded (a damaged file?): " + failed});
                result.package.reset();
            }
        }
        cxxime::SkinStatus status;
        status.id = id;
        for (const cxxime::SkinDiagnostic& item : result.diagnostics) {
            (item.error ? status.errors : status.warnings).push_back(item);
        }
        const cxxime::SkinLoadResult* use = nullptr;
        if (result.ok()) {
            status.ok = true;
            use = &(last_good_[id] = std::move(result));
        } else {
            const auto earlier = last_good_.find(id);
            if (earlier != last_good_.end()) {
                status.using_last_good = true;
                use = &earlier->second;
            }
        }
        if (use) {
            auto package = use->package;
            // A skin chosen by the mode: the theme is its base, as Use writes it for `skin`, so what
            // goes by the theme (the voice window, light or dark glass) matches the skin.
            if (mode != Mode::kNone && config->preset_color_schemes.count(package->base)) {
                config->theme = package->base;
            }
            // Keeps the earlier version's pixels while the files are broken.
            std::string unused;
            if (status.using_last_good && image_check_ && package->image_signature != crashed_) {
                image_check_(*package, &unused);
            }
            if (!crashed_.empty() && package->image_signature == crashed_) {
                package = without_images(*package, base_background(*config, *package));
                status.images_disabled = true;
                status.warnings.push_back(
                    {false, "", "上次启动没能画出这个皮肤的图片，现在只用颜色和布局；改动图片或重新选择皮肤后再试",
                     "the last start did not finish drawing this skin's images; only its colors "
                     "and geometry are used until the images change or it is chosen again"});
            }
            cxxime::apply_skin_to_config(config, package);
            config->skin_version = version_to_offer(*package, *config);
        }

        // One line in problems.log for each new problem, not for every configuration change.
        std::string problem;
        if (!status.errors.empty()) {
            const cxxime::SkinDiagnostic& error = status.errors.front();
            problem = "skin " + id + ": " + error.en +
                      (error.pointer.empty() ? "" : " at " + error.pointer) +
                      (status.using_last_good ? " (the version loaded before stays in use)" : "");
        } else if (status.images_disabled) {
            problem = "skin " + id + ": images are off, the last start did not finish drawing them";
        }
        if (!problem.empty() && problem != logged_) cxxime::log_problem("skin", problem);
        logged_ = problem;

        write_status(std::move(status));
        reported_ = true;
    } catch (const std::exception& e) {
        cxxime::log_problem("skin", std::string("cannot load the skin: ") + e.what());
    }
}

bool SkinLoader::mode_outdated() const {
    const Mode mode = mode_;
    return mode != Mode::kNone &&
           (mode == Mode::kLight) != light_mode();
}

void SkinLoader::write_status(cxxime::SkinStatus status) {
    SYSTEMTIME now = {};
    GetLocalTime(&now);
    char time[32] = {};
    std::snprintf(time, sizeof(time), "%04u-%02u-%02uT%02u:%02u:%02u", now.wYear, now.wMonth,
                  now.wDay, now.wHour, now.wMinute, now.wSecond);
    status.time = time;
    const std::string path = local_file(cxxime::kSkinStatusName);
    if (!path.empty() && !cxxime::write_skin_status(path, status)) {
        cxxime::log_problem("skin", "cannot write skin_status.json");
    }
}
