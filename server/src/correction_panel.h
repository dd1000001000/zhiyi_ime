// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 改错's window as a popup (popup_host.h): its place, its words, its time.
#ifndef CXXIME_SERVER_CORRECTION_PANEL_H_
#define CXXIME_SERVER_CORRECTION_PANEL_H_

#include <cstdint>
#include <memory>

#include <windows.h>

#include "correction_ui.h"
#include "popup_host.h"

class CorrectionPanel : public CorrectionUi {
public:
    explicit CorrectionPanel(PopupHost& host) : host_(host) {}
    void start(Clicked clicked) override;
    void stop() override;
    void update_config(const std::shared_ptr<const cxxime::Config>& config) override { config_ = config; }
    void open(std::uint32_t session, const cxxime::CorrectionStart& place) override;
    void show(const CorrectionState& state) override;
    void hide() override;
    void copy(const std::wstring& text) override { host_.copy_text(text); }

private:
    PopupHost& host_;
    std::shared_ptr<const cxxime::Config> config_;
    std::uint32_t session_ = 0;
    std::uint64_t number_ = 0;  // of texts opened
    RECT text_ = {};
    HWND front_ = nullptr;
};

#endif  // CXXIME_SERVER_CORRECTION_PANEL_H_
