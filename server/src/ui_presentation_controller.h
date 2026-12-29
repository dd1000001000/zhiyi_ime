// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_SERVER_UI_PRESENTATION_CONTROLLER_H_
#define CXXIME_SERVER_UI_PRESENTATION_CONTROLLER_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/mixed_layout.h>
#include <cxxime/mixed_view.h>
#include <cxxime/ui_channel.h>

// Issue #69: the expanded panel the window draws with the client's snapshot of session
// `snapshot_session`, candidate revision `snapshot_revision`, page offset `page_offset`. `latest`
// is the server's newest view for `latest_session`, `shown` the one drawn now. The server sends a
// view before the client's snapshot of the same key comes (its candidate revision tells): till
// then `shown` stays, rather than a frame of the old candidates in the closed bar (#81). An open
// view only over its own page; else closed, keeping the button's room.
cxxime::ExpandedCandidateView expanded_view_for_snapshot(
    std::uint64_t latest_session, const cxxime::ExpandedCandidateView& latest,
    std::uint64_t shown_session, const cxxime::ExpandedCandidateView& shown,
    std::uint64_t snapshot_session, std::uint64_t snapshot_revision, int page_offset);

// Issue #69, learning mode: translations that arrived (source text, encoded gloss) for the
// cells of `view`'s highlighted row that have none yet (the other rows show none). True when one
// was filled (the window draws it again).
bool fill_expanded_glosses(cxxime::ExpandedCandidateView& view,
                           const std::vector<std::pair<std::string, std::string>>& glosses);

// Translations that arrived for the candidates of one page (machine_translator.h): of session `session`, candidate
// revision `revision`.
struct LateGlosses {
    std::uint32_t session = 0;
    std::uint64_t revision = 0;
    std::vector<std::pair<std::string, std::string>> glosses;  // source text, encoded gloss
};
// They go to the candidates of `snapshot` that have none yet, if it shows that page. True when one was filled.
bool fill_late_glosses(cxxime::UiPresentationSnapshot& snapshot, const LateGlosses& late);

// 混输: the line drawn with the client's snapshot of candidate revision `snapshot_revision`. `latest` is the session's
// newest view (closed: none), `shown` the one the window draws now for this session. As above: a view comes before its
// snapshot, and until then `shown` stays.
cxxime::MixedView mixed_view_for_snapshot(const cxxime::MixedView& latest, const cxxime::MixedView& shown,
                                          std::uint64_t snapshot_revision);

// The words of the line's hint row in the UI table `json_text` (the text of a ui.<language>.json); English for what it
// lacks.
cxxime::MixedTexts mixed_texts_from(const std::string& json_text);

class UiPresentationController {
public:
    using CommandHandler = std::function<void(cxxime::UiEndpointId, const cxxime::UiCommand&)>;

    UiPresentationController();
    ~UiPresentationController();

    UiPresentationController(const UiPresentationController&) = delete;
    UiPresentationController& operator=(const UiPresentationController&) = delete;

    bool start(const std::shared_ptr<const cxxime::Config>& config, CommandHandler command_handler);
    void stop();

    void present(cxxime::UiEndpointId endpoint, const cxxime::UiPresentationSnapshot* snapshot,
                 std::uint64_t candidate_placement_cycle,
                 std::uint64_t router_revision);
    void update_config(const std::shared_ptr<const cxxime::Config>& config);
    // Offline translations (machine_translator.h): fill_late_glosses for the latest page and the expanded
    // panel's highlighted row. They may come before the client's snapshot of their page, and wait for it.
    void add_glosses(LateGlosses late);
    // A command for the client whose latest presentation is session `session_id`'s (the
    // generations it carries are that presentation's); false when it is another's.
    bool make_command(std::uint32_t session_id, cxxime::UiCommandType type,
                      cxxime::UiEndpointId* endpoint, cxxime::UiCommand* command) const;
    // Issue #69: session `session_id`'s expanded panel (Engine::expanded_candidate_view), drawn
    // with that session's next or current presentation. The same revision again changes nothing.
    void set_expanded_view(std::uint32_t session_id, const cxxime::ExpandedCandidateView& view);
    // 混输: session `session_id`'s line, drawn with the client's snapshot of the same candidate revision.
    void set_mixed_view(std::uint32_t session_id, const cxxime::MixedView& view);
    // The words of the line's hint row in the UI language of now, for a client that draws it itself. Any thread.
    cxxime::MixedTexts mixed_texts() const;
    std::uint32_t visible_candidate_count(
        std::uint32_t session_id, const cxxime::CandidateUiContext& context) const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

#endif // CXXIME_SERVER_UI_PRESENTATION_CONTROLLER_H_
