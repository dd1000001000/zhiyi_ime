// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// zhiyi-skin preview: the candidate window with a skin in a set of states, drawn offscreen by the
// input method's own code. Writes a transparent PNG of each state, document.png (the basic state
// over a stand-in document with the caret line marked), sheet.png (all states) and layout.json.
#ifndef CXXIME_SKIN_TOOL_PREVIEW_H_
#define CXXIME_SKIN_TOOL_PREVIEW_H_

#include <string>
#include <vector>

#include <cxxime/skin_package.h>

namespace cxxime {
namespace skin_tool {

struct PreviewRequest {
    SkinLoadResult skin;       // loaded without errors
    std::wstring folder;       // the output folder, created when missing
    std::vector<int> percent;  // display scales: 100, 150, 200
};

struct PreviewReport {
    std::vector<std::string> files;     // names inside the output folder, UTF-8
    std::vector<SkinDiagnostic> notes;  // what the author should know (never errors)
    std::string error;                  // why nothing (or not everything) was written
};

bool write_preview(const PreviewRequest& request, PreviewReport* report);

}  // namespace skin_tool
}  // namespace cxxime

#endif  // CXXIME_SKIN_TOOL_PREVIEW_H_
