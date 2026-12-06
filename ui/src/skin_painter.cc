// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/skin_painter.h>

#include <atomic>

namespace cxxime {
namespace {

std::atomic<SkinPainterFactory> g_factory{nullptr};

}  // namespace

void set_skin_painter_factory(SkinPainterFactory factory) { g_factory.store(factory); }

std::unique_ptr<SkinPainter> create_skin_painter() {
    const SkinPainterFactory factory = g_factory.load();
    return factory ? factory() : nullptr;
}

}  // namespace cxxime
