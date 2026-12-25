// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 改错's window under the text (correction_painter.h draws it). Its own thread; it never takes the focus.
#ifndef CXXIME_SERVER_CORRECTION_PANEL_H_
#define CXXIME_SERVER_CORRECTION_PANEL_H_

#include <memory>

#include "correction_ui.h"

class CorrectionPanel : public CorrectionUi {
public:
    CorrectionPanel();
    ~CorrectionPanel() override;
    bool start(Events events) override;
    void stop() override;
    void update_config(const std::shared_ptr<const cxxime::Config>& config) override;
    void open(const cxxime::CorrectionStart& place) override;
    void show(const CorrectionView& view) override;
    void hide() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

#endif  // CXXIME_SERVER_CORRECTION_PANEL_H_
