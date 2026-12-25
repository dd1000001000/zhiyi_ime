// Zhiyi IME patch for llama.cpp (scripts/llama_server_pos). MIT License, as llama.cpp.

#include "server-score.h"

#include "gguf.h"

#include <algorithm>
#include <cmath>

bool server_score::load(const std::string & gguf_path) {
    *this = {};
    gguf_init_params params = { /* no_alloc = */ true, /* ctx = */ nullptr };
    gguf_context * ctx = gguf_init_from_file(gguf_path.c_str(), params);
    if (!ctx) {
        return false;
    }
    const int64_t ids_id   = gguf_find_key(ctx, "zhiyi.output_tokens");
    const int64_t count_id = gguf_find_key(ctx, "zhiyi.shared_token_count");
    if (ids_id >= 0 && count_id >= 0 &&
        gguf_get_kv_type(ctx, ids_id) == GGUF_TYPE_ARRAY && gguf_get_arr_type(ctx, ids_id) == GGUF_TYPE_INT32 &&
        gguf_get_kv_type(ctx, count_id) == GGUF_TYPE_UINT32) {
        const size_t    n        = gguf_get_arr_n(ctx, ids_id);
        const size_t    n_shared = gguf_get_val_u32(ctx, count_id);
        const int32_t * ids      = static_cast<const int32_t *>(gguf_get_arr_data(ctx, ids_id));
        if (n_shared <= n) {
            shared.assign(ids, ids + n_shared);
            for (size_t i = n_shared; i < n; ++i) {
                not_shared.push_back({ ids[i], -INFINITY });
            }
        }
    }
    gguf_free(ctx);
    return loaded();
}

bool server_score::init(const llama_vocab * vocab) {
    this->vocab = vocab;
    const int32_t n_vocab = llama_vocab_n_tokens(vocab);
    is_shared.assign(n_vocab, false);
    for (const llama_token id : shared) {
        if (id < 0 || id >= n_vocab) {
            return false;
        }
        is_shared[id] = true;
        const std::string bytes = common_token_to_piece(vocab, id, /* special = */ false);
        if (!bytes.empty()) {
            by_bytes[bytes] = id;
            longest = std::max(longest, bytes.size());
        }
    }
    const llama_token eos = llama_vocab_eos(vocab);
    return eos >= 0 && eos < n_vocab && is_shared[eos];  // every candidate ends with it
}

bool server_score::split_shared(llama_tokens & tokens) const {
    llama_tokens out;
    for (const llama_token id : tokens) {
        if (is_shared[id]) {
            out.push_back(id);
            continue;
        }
        const std::string bytes = common_token_to_piece(vocab, id, /* special = */ false);
        if (bytes.empty()) {
            return false;
        }
        for (size_t at = 0; at < bytes.size();) {
            size_t n = std::min(longest, bytes.size() - at);
            auto it = by_bytes.find(bytes.substr(at, n));
            while (it == by_bytes.end() && --n > 0) {
                it = by_bytes.find(bytes.substr(at, n));
            }
            if (it == by_bytes.end()) {
                return false;
            }
            out.push_back(it->second);
            at += n;
        }
    }
    tokens = std::move(out);
    return true;
}

double server_score::log_sum(const float * logits) const {
    float top = -INFINITY;
    for (const llama_token id : shared) {
        top = std::max(top, logits[id]);
    }
    double sum = 0.0;
    for (const llama_token id : shared) {
        const float below = logits[id] - top;
        if (below > -24.0f) {  // 49,152 ids below that add less than 2e-6
            sum += std::exp(static_cast<double>(below));
        }
    }
    return top + std::log(sum);
}

server_score_tree::server_score_tree(const std::vector<llama_tokens> & cands, size_t first) : end(first) {
    // one position is the end of the prompt
    const size_t max_nodes = server_score::N_POSITIONS - 1;
    int32_t n_seqs = 0;
    for (; end < cands.size(); ++end) {
        const llama_tokens & c = cands[end];
        const size_t depth = c.size() - 1;  // without the last token
        if (depth == 0) {
            seqs.push_back(-1);
            continue;
        }
        if (n_seqs == server_score::N_SPARE) {
            break;
        }
        // the part that is in the tree already; a node comes after its parent, so one pass finds it
        std::vector<int32_t> path;
        int32_t parent = -1;
        for (size_t i = 0; i < nodes.size() && path.size() < depth; ++i) {
            if (nodes[i].parent == parent && nodes[i].token == c[path.size()]) {
                parent = static_cast<int32_t>(i);
                path.push_back(parent);
            }
        }
        if (end > first && nodes.size() + depth - path.size() > max_nodes) {
            break;
        }
        seqs.push_back(n_seqs++);
        const int32_t cand = static_cast<int32_t>(end);
        for (const int32_t i : path) {
            nodes[i].cands.push_back(cand);
        }
        for (size_t d = path.size(); d < depth; ++d) {
            nodes.push_back({ c[d], parent, static_cast<int32_t>(d) + 1, { cand } });
            parent = static_cast<int32_t>(nodes.size()) - 1;
        }
    }
}
