// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The see-through picture a popup is drawn in. In software: no graphics card to depend on. One thread.
#ifndef CXXIME_POPUP_CANVAS_H_
#define CXXIME_POPUP_CANVAS_H_

#include <cstdint>

#include <windows.h>

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

namespace cxxime {

class PopupCanvas {
public:
    PopupCanvas() = default;
    ~PopupCanvas() { clear(); }
    PopupCanvas(const PopupCanvas&) = delete;
    PopupCanvas& operator=(const PopupCanvas&) = delete;

    IDWriteFactory* dwrite();  // to measure text before begin(); null: not to be had
    // An empty picture of `size` pixels, to be drawn in DIPs (`scale`: DPI / 96); null: it cannot be made.
    ID2D1DCRenderTarget* begin(SIZE size, float scale);
    bool end();
    void clear();  // frees the picture

    HDC dc() const { return dc_; }
    SIZE size() const { return size_; }
    const std::uint32_t* pixels() const { return pixels_; }  // BGRA, premultiplied; complete after end()

private:
    bool make_bitmap(SIZE size);

    Microsoft::WRL::ComPtr<ID2D1Factory> factory_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<ID2D1DCRenderTarget> target_;
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ old_bitmap_ = nullptr;
    std::uint32_t* pixels_ = nullptr;
    SIZE size_ = {};
};

}  // namespace cxxime

#endif  // CXXIME_POPUP_CANVAS_H_
