// Zhiyi IME patch for llama.cpp (scripts/llama_server_pos). MIT License, as llama.cpp.

#pragma once

// Zhiyi IME: scoring given texts (POST /score) with its 0.5B and 1.7B models.
// They write only 65,536 of the vocabulary's ids, and most LoRAs of the 0.5B were trained with
// just the first 49,152 of them ("shared"; all of them for the 1.7B). The list is stored in the model's GGUF as metadata
// (zhiyi.output_tokens, zhiyi.shared_token_count); a file without it runs as it always did.

#include "common.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

struct server_score {
    // one decode holds at most this many candidates (each takes a spare sequence of the context) ...
    static constexpr int32_t N_SPARE     = 32;
    // ... and this many positions whose logits are read (0.6 MB each). A candidate has one for every
    // token, the end token included, so this is also the longest candidate. The first token's is the end of the
    // prompt, so a one-token candidate scored without its end takes neither a position nor a sequence
    static constexpr int32_t N_POSITIONS = 128;
    static constexpr size_t  N_CANDIDATES = 256; // in one request

    std::vector<llama_token>      shared;     // the ids every LoRA was trained with
    std::vector<llama_logit_bias> not_shared; // the other ids the model can write, each with -inf

    // false when the file has no list
    bool load(const std::string & gguf_path);
    // the bytes of the shared ids; false when the list does not belong to this vocabulary
    bool init(const llama_vocab * vocab);
    bool loaded() const { return !shared.empty(); }

    // Replaces each token that is not shared by shared ones: the longest that matches its bytes, again and
    // again, as the training data was made. false when a token has no bytes to match (a special token).
    bool split_shared(llama_tokens & tokens) const;

    // ln(sum(exp(logit))) over the shared ids
    double log_sum(const float * logits) const;

private:
    const llama_vocab * vocab = nullptr;
    std::vector<bool>   is_shared; // [n_vocab]
    std::unordered_map<std::string, llama_token> by_bytes;
    size_t longest = 0;
};

// The prefix tree of the candidates first .. end - 1, without their last tokens (nothing is read after those):
// what several candidates start with is computed once.
struct server_score_tree {
    struct node {
        llama_token token;
        int32_t     parent;          // -1 = the prompt
        int32_t     depth;           // 1 = right after the prompt
        std::vector<int32_t> cands;  // the candidates that pass through it
    };
    std::vector<node> nodes; // a node comes after its parent
    size_t end;
    std::vector<int32_t> seqs; // the spare sequence of each candidate first .. end - 1; -1 = no node, needs none

    // takes candidates while the limits of one decode allow it, and at least one
    server_score_tree(const std::vector<llama_tokens> & cands, size_t first);
};
