// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_WUBI_TRANSLATOR_H_
#define CXXIME_WUBI_TRANSLATOR_H_

#include <string>
#include <vector>

#include <cxxime/translator.h>

namespace cxxime {

class WubiTranslator : public ITranslator {
public:
    void set_dict(Dict* dict);

    TranslationResult translate(const TranslationRequest& request) override;
    CandidatePage translate_page(const std::string& code, int page_index = 0,
                                 int page_size = 9, QueryTrace* trace = nullptr,
                                 const QueryBudget* budget = nullptr,
                                 QueryScratch* scratch = nullptr,
                                 int candidate_offset = -1);

    void clear_query_cache() override;
    void set_candidate_learning_enabled(bool enabled) override;
    // Issue #76, a table's "words": "chars": single characters only (no words).
    void set_single_characters_only(bool on);
    // Whether a code (or a longer code it begins) is in the table.
    bool has_code(const std::string& code);

private:
    void reset_query_snapshot();
    std::vector<Candidate> lookup_candidates(const std::string& code, int limit,
                                             QueryTrace* trace, const QueryBudget* budget,
                                             std::size_t* found = nullptr);

    Dict* dict_ = nullptr;
    std::string snapshot_code_;
    std::vector<Candidate> snapshot_candidates_;
    uint64_t snapshot_user_dict_version_ = 0;
    uint64_t snapshot_candidate_preference_version_ = 0;
    uint64_t snapshot_manual_candidate_order_version_ = 0;
    uint64_t snapshot_disabled_system_entry_version_ = 0;
    int snapshot_query_limit_ = 0;
    bool snapshot_exhausted_ = false;
    bool candidate_learning_enabled_ = false;
    bool single_characters_only_ = false;
};

} // namespace cxxime

#endif // CXXIME_WUBI_TRANSLATOR_H_
