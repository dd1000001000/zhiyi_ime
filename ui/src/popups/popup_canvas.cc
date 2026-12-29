// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include <cxxime/popups/popup_canvas.h>

namespace cxxime {

IDWriteFactory* PopupCanvas::dwrite() {
    if (!dwrite_) {
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()));
    }
    return dwrite_.Get();
}

ID2D1DCRenderTarget* PopupCanvas::begin(SIZE size, float scale) {
    if (!factory_ && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf()))) return nullptr;
    if (!target_) {
        const auto properties = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (FAILED(factory_->CreateDCRenderTarget(&properties, target_.GetAddressOf()))) return nullptr;
    }
    if (!make_bitmap(size)) return nullptr;
    const RECT bounds = {0, 0, size.cx, size.cy};
    if (FAILED(target_->BindDC(dc_, &bounds))) return nullptr;
    target_->SetDpi(96.0f * scale, 96.0f * scale);
    target_->BeginDraw();
    target_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);  // the picture is see-through
    target_->Clear(D2D1::ColorF(0, 0.0f));
    return target_.Get();
}

bool PopupCanvas::end() {
    if (!target_) return false;
    const HRESULT drawn = target_->EndDraw();
    if (drawn == D2DERR_RECREATE_TARGET) target_.Reset();
    GdiFlush();
    return SUCCEEDED(drawn);
}

void PopupCanvas::clear() {
    target_.Reset();  // also when a drawing was broken off
    if (old_bitmap_) SelectObject(dc_, old_bitmap_);
    if (bitmap_) DeleteObject(bitmap_);
    if (dc_) DeleteDC(dc_);
    dc_ = nullptr;
    bitmap_ = nullptr;
    old_bitmap_ = nullptr;
    pixels_ = nullptr;
    size_ = {};
}

bool PopupCanvas::make_bitmap(SIZE size) {
    if (bitmap_ && size_.cx == size.cx && size_.cy == size.cy) return true;
    if (old_bitmap_) SelectObject(dc_, old_bitmap_);
    if (bitmap_) DeleteObject(bitmap_);
    old_bitmap_ = nullptr;
    bitmap_ = nullptr;
    pixels_ = nullptr;
    size_ = {};
    if (!dc_) dc_ = CreateCompatibleDC(nullptr);
    if (!dc_) return false;
    BITMAPINFO info = {};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), size.cx, -size.cy, 1, 32, BI_RGB};
    bitmap_ = CreateDIBSection(dc_, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels_), nullptr, 0);
    if (!bitmap_) return false;
    old_bitmap_ = SelectObject(dc_, bitmap_);
    size_ = size;
    return true;
}

}  // namespace cxxime
