// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_RESOURCE_CXXIME_RESOURCE_IDS_H_
#define CXXIME_RESOURCE_CXXIME_RESOURCE_IDS_H_

#define IDI_CXXIME 100
#define IDI_ICON_ZH 102
#define IDI_ICON_EN 103
#define IDI_ICON_C 104
// Issue #56: the same three on a dark taskbar (light brand blue) and on a taskbar showing the
// accent colour (white). The ones above are for a light taskbar.
#define IDI_ICON_ZH_DARK 105
#define IDI_ICON_EN_DARK 106
#define IDI_ICON_C_DARK 107
#define IDI_ICON_ZH_ACCENT 108
#define IDI_ICON_EN_ACCENT 109
#define IDI_ICON_C_ACCENT 110
// Issue #62: 繁 (Traditional Chinese) on a light, dark and accent taskbar.
#define IDI_ICON_HANT 111
#define IDI_ICON_HANT_DARK 112
#define IDI_ICON_HANT_ACCENT 113
// 混 (混输, Chinese and English in one line) on the same three.
#define IDI_ICON_MIXED 114
#define IDI_ICON_MIXED_DARK 115
#define IDI_ICON_MIXED_ACCENT 116
// 混输 in 英文 (英 over a line) and in 繁體 (繁 over a line).
#define IDI_ICON_MIXED_EN 117
#define IDI_ICON_MIXED_EN_DARK 118
#define IDI_ICON_MIXED_EN_ACCENT 119
#define IDI_ICON_MIXED_HANT 120
#define IDI_ICON_MIXED_HANT_DARK 121
#define IDI_ICON_MIXED_HANT_ACCENT 122

// Input method name shown in the Windows input list (Chinese, en-US; English otherwise).
// The profiles under Traditional Chinese languages (zh-TW, zh-HK, zh-MO) use the _HANT name.
#define IDS_DISPLAY_NAME 200
#define IDS_DISPLAY_NAME_HANT 201

#endif  // CXXIME_RESOURCE_CXXIME_RESOURCE_IDS_H_
