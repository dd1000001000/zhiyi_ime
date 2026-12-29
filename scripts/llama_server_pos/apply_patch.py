"""Zhiyi IME patch for llama.cpp b11480: llama-server returns the parts of speech of the text being
translated ("pos": true in a /completion request, the head in the model's GGUF; see server-pos.h)
and scores given texts (POST /score, for a model with a list of its output tokens; see server-score.h).
A request can do without the guessing ahead of --spec-type ("guess": false).
Copies server-pos.h/.cpp and server-score.h/.cpp into tools/server and edits seven server files and
src/llama-context.cpp; run once on a clean checkout, every anchor must match exactly once.

    python apply_patch.py <llama.cpp folder>
"""
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def edit(path, pairs):
    s = open(path, encoding='utf-8').read()
    for a, b in pairs:
        assert s.count(a) == 1, (path, a[:70], s.count(a))
        s = s.replace(a, b)
    open(path, 'w', encoding='utf-8', newline='').write(s)


os.chdir(sys.argv[1])
for name in ('server-pos.h', 'server-pos.cpp', 'server-score.h', 'server-score.cpp'):
    shutil.copyfile(os.path.join(HERE, name), os.path.join('tools', 'server', name))


edit('tools/server/CMakeLists.txt', [
    ("    server-context.cpp\n    server-context.h\n",
     "    server-context.cpp\n    server-context.h\n    server-pos.cpp\n    server-pos.h\n"
     "    server-score.cpp\n    server-score.h\n"),
])

edit('tools/server/server-task.h', [
    ("    bool return_progress = false;\n",
     "    bool return_progress = false;\n"
     "    bool pos             = false; // Zhiyi: the part-of-speech tag of the prompt's text (server-pos.h)\n"
     "    bool shared_tokens   = false; // Zhiyi: only the ids every LoRA was trained with (server-score.h)\n"
     "    bool guess           = true;  // Zhiyi: false = token by token also when the server guesses ahead (--spec-type)\n"),
    ("    std::vector<std::string>  response_fields;\n",
     "    std::vector<std::string>  response_fields;\n\n"
     "    // Zhiyi: the likeliest part-of-speech tags with their probabilities, most likely first;\n"
     "    // empty when none was asked or the model has no head\n"
     "    std::vector<std::pair<std::string, float>> pos;\n"),
    ("    SERVER_TASK_TYPE_SET_LORA,\n",
     "    SERVER_TASK_TYPE_SET_LORA,\n    SERVER_TASK_TYPE_SCORE,\n"),
    ("    std::map<int, float> set_lora; // mapping adapter ID -> scale\n",
     "    std::map<int, float> set_lora; // mapping adapter ID -> scale\n\n"
     "    // Zhiyi: used by SERVER_TASK_TYPE_SCORE, with id_slot, tokens (the prompt) and params.lora\n"
     "    std::vector<llama_tokens> score_cands; // each with its end token if that is scored, never empty\n"),
    ("struct server_task_result_get_lora : server_task_result {\n",
     """// Zhiyi: ln P(candidate | prompt), in the order of the request
struct server_task_result_score : server_task_result {
    std::vector<double> scores;
    int32_t n_read = 0; // prompt tokens that were not in the cache
    double  t_ms   = 0.0;

    virtual json to_json() override {
        return json { { "scores", scores }, { "n_read", n_read }, { "ms", t_ms } };
    }
};

struct server_task_result_get_lora : server_task_result {
"""),
])

edit('tools/server/server-context.h', [
    ("    server_http_context::handler_t post_lora_adapters;\n",
     "    server_http_context::handler_t post_lora_adapters;\n"
     "    server_http_context::handler_t post_score; // Zhiyi: see server-score.h\n"),
])

edit('tools/server/server.cpp', [
    ("        routes.post_lora_adapters          = models_routes->proxy_post;\n",
     "        routes.post_lora_adapters          = models_routes->proxy_post;\n"
     "        routes.post_score                  = models_routes->proxy_post;\n"),
    ('    ctx_http.post("/lora-adapters",            ex_wrapper(routes.post_lora_adapters));\n',
     '    ctx_http.post("/lora-adapters",            ex_wrapper(routes.post_lora_adapters));\n'
     '    ctx_http.post("/score",                    ex_wrapper(routes.post_score)); // Zhiyi\n'),
])

edit('tools/server/server-schema.cpp', [
    ("""    add((new field_bool("return_progress", params.return_progress))""",
     """    add((new field_bool("pos", params.pos))
        ->set_desc("Zhiyi: return the part-of-speech tag of the prompt's text (needs a model with a part-of-speech head)"));

    add((new field_bool("shared_tokens", params.shared_tokens))
        ->set_desc("Zhiyi: never write a token id that not every LoRA was trained with (needs a model with a list of its output tokens)"));

    add((new field_bool("guess", params.guess))
        ->set_desc("Zhiyi: false = write token by token also when the server guesses ahead (--spec-type): guessed tokens have no probabilities"));

    add((new field_bool("return_progress", params.return_progress))"""),
])

edit('tools/server/server-task.cpp', [
    ("""    if (!stream && !probs_output.empty()) {
        res["completion_probabilities"] = completion_token_output::probs_vector_to_json(probs_output, post_sampling_probs);
    }
    return response_fields.empty() ? res : json_get_nested_values(response_fields, res);
}

json server_task_result_cmpl_final::usage_json_oaicompat() {""",
     """    if (!stream && !probs_output.empty()) {
        res["completion_probabilities"] = completion_token_output::probs_vector_to_json(probs_output, post_sampling_probs);
    }
    if (!pos.empty()) {
        res["pos"]      = pos.front().first;
        res["pos_prob"] = pos.front().second;
        json tags = json::array();
        for (const auto & [tag, prob] : pos) {
            tags.push_back({ { "tag", tag }, { "prob", prob } });
        }
        res["pos_top"] = tags;
    }
    return response_fields.empty() ? res : json_get_nested_values(response_fields, res);
}

json server_task_result_cmpl_final::usage_json_oaicompat() {"""),
])

edit('tools/server/server-context.cpp', [
    ('#include "server-decision.h"\n',
     '#include "server-decision.h"\n#include "server-pos.h"\n#include "server-score.h"\n'),
    # read by the HTTP threads too, like the decision context
    ("    server_decision_context decision;\n",
     "    server_decision_context decision;\n\n"
     "    server_score score; // Zhiyi: the ids the model can write, if its file lists them; fixed once loaded\n"),
    # slot fields and their reset
    ("    std::string stopping_word;\n",
     "    std::string stopping_word;\n\n"
     "    // Zhiyi: the part-of-speech tags of the prompt's text, most likely first (server-pos.h)\n"
     "    std::vector<std::pair<std::string, float>> pos;\n\n"
     "    // Zhiyi: the lowest probability among the tokens of a character that is not complete yet\n"
     "    float prob_held = 1.0f;\n"),
    ('        stopping_word  = "";\n',
     '        stopping_word  = "";\n        pos.clear();\n        prob_held      = 1.0f;\n'),
    # server members
    ("    common_params params_base;\n",
     "    common_params params_base;\n\n"
     "    server_pos_head    pos_head;     // Zhiyi: the model's part-of-speech head, if it has one\n"
     "    server_pos_capture pos_capture;\n"),
    # "guess"
    ("""        if (!can_speculate()) {
            return 0;
""",
     """        if (!can_speculate() || !task->params.guess) { // Zhiyi: "guess"
            return 0;
"""),
    # load the head before the context is made
    ("""        llama_init = common_init_from_params(params_base);

        model_tgt = llama_init->model();""",
     """        // Zhiyi: with a part-of-speech head in the model file, the hidden states of a sequence's
        // last prompt token are read while the prompt is decoded (eval callback). The callback sees
        // ubatch rows: one ubatch in the batch's own order (a unified KV cache splits simply) keeps
        // them the batch positions.
        if (pos_head.load(params_base.model.path)) {
            params_base.kv_unified        = true;
            params_base.n_ubatch          = params_base.n_batch;
            pos_capture.head              = &pos_head;
            params_base.cb_eval           = server_pos_capture::eval_cb;
            params_base.cb_eval_user_data = &pos_capture;
            SRV_INF("part-of-speech head: %zu layers, %zu tags\\n", pos_head.layers.size(), pos_head.tags.size());
        }
        // Zhiyi: a model with a list of its output tokens (it has no part-of-speech head) can score texts:
        // the candidates of a page need sequences of their own, which share the prompt's cells in a unified
        // KV cache, and room for their logits
        else if (score.load(params_base.model.path)) {
            params_base.kv_unified    = true;
            params_base.n_batch       = std::max(params_base.n_batch, 2 * server_score::N_POSITIONS);
            params_base.n_outputs_max = std::max(params_base.n_outputs_max, server_score::N_POSITIONS);
        }

        const int32_t n_slots = params_base.n_parallel;
        if (score.loaded()) {
            params_base.n_parallel += server_score::N_SPARE;
        }
        llama_init = common_init_from_params(params_base);
        params_base.n_parallel = n_slots;

        model_tgt = llama_init->model();"""),
    ("        vocab = llama_model_get_vocab(model_tgt);\n\n        try {\n",
     """        vocab = llama_model_get_vocab(model_tgt);

        if (score.loaded()) {
            if (!score.init(vocab)) {
                SRV_ERR("%s", "zhiyi.output_tokens does not belong to this model's vocabulary\\n");
                return false;
            }
            SRV_INF("output tokens: %zu shared, %zu more\\n", score.shared.size(), score.not_shared.size());
        }

        try {
"""),
    # "shared_tokens"
    ("""        // initialize samplers
        if (task.need_sampling()) {
""",
     """        // Zhiyi: the ids this LoRA was not trained with; the list is far too long to send with each request
        auto & logit_bias = task.params.sampling.logit_bias;
        const size_t n_logit_bias = logit_bias.size();
        if (task.params.shared_tokens) {
            logit_bias.insert(logit_bias.end(), score.not_shared.begin(), score.not_shared.end());
        }

        // initialize samplers
        if (task.need_sampling()) {
"""),
    # the sampler has its own copy; the final answer repeats the parameters, and the list would be 460 KB of it
    ("""                send_error(task, err_msg, ERROR_TYPE_INVALID_REQUEST);
                return false;
            }

            const bool need_pre_sample_logits =""",
     """                send_error(task, err_msg, ERROR_TYPE_INVALID_REQUEST);
                return false;
            }
            logit_bias.resize(n_logit_bias); // Zhiyi: not in the answer's "generation_settings"

            const bool need_pre_sample_logits ="""),
    # "n_probs": 1
    ("""            std::vector<llama_token_data> cur = get_token_probabilities(ctx_tgt, idx, n_probs_request);
""",
     """            // Zhiyi: the likeliest token and the written one need no sorted copy of the whole vocabulary
            // (about 2 ms a token)
            if (n_probs_request == 1 && !llama_get_sampled_logits_ith(ctx_tgt, idx)) {
                const float * logits = llama_get_logits_ith(ctx_tgt, idx);
                const float * end    = logits + llama_vocab_n_tokens(vocab);
                const float * top    = std::max_element(logits, end);
                double sum = 0.0;
                for (const float * l = logits; l != end; ++l) {
                    if (*l - *top > -24.0f) { // all the others together add less than 1e-5
                        sum += std::exp(static_cast<double>(*l - *top));
                    }
                }
                const llama_token id = static_cast<llama_token>(top - logits);
                result.prob = static_cast<float>(std::exp(static_cast<double>(logits[result.tok] - *top)) / sum);
                result.probs.push_back({ id, common_token_to_piece(ctx_tgt, id, special), static_cast<float>(1.0 / sum) });
                return;
            }

            std::vector<llama_token_data> cur = get_token_probabilities(ctx_tgt, idx, n_probs_request);
"""),
    # a character made of several tokens
    ("""        // search stop word and delete it
        if (!incomplete) {
""",
     """        // Zhiyi: a character made of several tokens is reported once, with its last token: its probability is
        // then that of the least likely of them
        slot.prob_held = std::min(slot.prob_held, result.prob);
        if (!incomplete) {
            result.prob    = slot.prob_held;
            slot.prob_held = 1.0f;
        }

        // search stop word and delete it
        if (!incomplete) {
"""),
    # POST /score
    ("""                    params_base.lora_adapters = new_loras;
                    auto res = std::make_unique<server_task_result_apply_lora>();
                    res->id = task.id;
                    queue_results.send(std::move(res));
                } break;
        }

        return true;
    }
""",
     """                    params_base.lora_adapters = new_loras;
                    auto res = std::make_unique<server_task_result_apply_lora>();
                    res->id = task.id;
                    queue_results.send(std::move(res));
                } break;
            case SERVER_TASK_TYPE_SCORE:
                {
                    server_slot * slot = get_slot_by_id(task.id_slot);
                    if (slot->is_processing()) {
                        SRV_DBG("requested slot is unavailable, defer task, id_task = %d\\n", task.id);
                        queue_tasks.defer(std::move(task));
                        break;
                    }
                    score_page(*slot, task);
                    // only a release takes a waiting task out of the queue, and a score releases nothing
                    queue_tasks.pop_deferred_task(slot->id);
                } break;
        }

        return true;
    }

    // Zhiyi: answers a SERVER_TASK_TYPE_SCORE. The slot is idle and stays so: everything is done here, between
    // two decodes of the other slots. Its prompt is left in the cache, as after a completion.
    void score_page(server_slot & slot, const server_task & task) {
        const int64_t t_start = ggml_time_us();

        const auto loras = task.params.lora.empty() ? params_base.lora_adapters : construct_lora_list(task.params.lora);
        if (!are_lora_equal(loras, slot.lora)) {
            slot.prompt_clear();
            slot.lora = loras;
        }
        common_set_adapter_lora(ctx_tgt, slot.lora);
        llama_set_embeddings(ctx_tgt, false);

        auto res = std::make_unique<server_task_result_score>();
        int ret = 0;
        std::string error = "decode failed";
        try {
            // 1 = the KV cache is full: empty the idle slots one by one, this one first
            while ((ret = score_decode(slot, task, *res)) != 0) {
                slot.prompt_clear();
                if (ret != 1 || !try_clear_idle_slots()) {
                    break;
                }
                score_clear_spare();
            }
        } catch (const std::exception & e) {
            slot.prompt_clear();
            ret   = -1;
            error = e.what();
        }
        score_clear_spare();
        slot.t_last_used = ggml_time_us();

        if (ret != 0) {
            send_error(task, "score: " + error, ERROR_TYPE_SERVER);
            return;
        }
        res->id   = task.id;
        res->t_ms = (ggml_time_us() - t_start) / 1000.0;
        queue_results.send(std::move(res));
    }

    void score_clear_spare() {
        for (int32_t i = 0; i < server_score::N_SPARE; ++i) {
            slots[0].mem.seq_rm(params_base.n_parallel + i, -1, -1);
        }
    }

    // Reads the rest of the prompt and the candidates; the result of llama_process(). The first batch holds the
    // end of the prompt and as many candidates as fit, usually all of them.
    int score_decode(server_slot & slot, const server_task & task, server_task_result_score & res) {
        const auto  & cands   = task.score_cands;
        const int32_t n       = task.n_tokens();
        const int32_t n_batch = llama_n_batch(ctx_tgt);

        // the last token is always read again, for its logits
        int32_t n_past = std::min<int32_t>(slot.prompt.tokens.get_common_prefix(task.tokens), n - 1);
        slot.mem.seq_rm(slot.id, n_past, -1);
        slot.prompt.tokens.keep_first(n_past);

        res.n_read = n - n_past;
        res.scores.assign(cands.size(), 0.0);

        common_batch page(ctx_tgt);
        auto add_prompt = [&](int32_t end, const std::vector<llama_seq_id> & seqs) {
            for (int32_t i = n_past; i < end; ++i) {
                page.add(task.tokens[i], i, seqs, /* output = */ i == n - 1);
            }
        };
        auto decode_page = [&](int32_t end) {
            const int ret = llama_process(ctx_tgt, LLAMA_PROCESS_TYPE_DECODE, page.get());
            for (; ret == 0 && n_past < end; ++n_past) {
                slot.prompt.tokens.push_back(task.tokens[n_past]);
            }
            return ret;
        };

        // the start of a prompt that does not fit in one batch with the candidates
        while (n - n_past > n_batch - server_score::N_POSITIONS) {
            const int32_t end = std::min(n_past + n_batch, n - 1);
            page.clear();
            add_prompt(end, { slot.id });
            if (const int ret = decode_page(end)) {
                return ret;
            }
        }

        for (size_t first = 0; first < cands.size();) {
            const server_score_tree tree(cands, first);
            const llama_seq_id spare = params_base.n_parallel;

            score_clear_spare();
            std::vector<llama_seq_id> all { slot.id };
            for (const int32_t seq : tree.seqs) {
                if (seq < 0) {
                    continue;
                }
                all.push_back(spare + seq);
                if (n_past > 0) {
                    slot.mem.seq_cp(slot.id, all.back(), 0, n_past);
                }
            }

            page.clear();
            const bool with_prompt = n_past < n;
            add_prompt(n, all);
            const int32_t i_tree = page.size();
            for (const auto & node : tree.nodes) {
                std::vector<llama_seq_id> seqs;
                for (const int32_t c : node.cands) {
                    seqs.push_back(spare + tree.seqs[c - first]);
                }
                page.add(node.token, n + node.depth - 1, seqs, /* output = */ true);
            }
            if (page.size() == 0) { // the prompt is read, and only one-token candidates are left
                break;
            }
            if (const int ret = decode_page(n)) {
                return ret;
            }

            // the end of the prompt is read once and gives the first token of every candidate, of later batches too
            if (with_prompt) {
                const float * logits = llama_get_logits_ith(ctx_tgt, i_tree - 1);
                const double  sum    = score.log_sum(logits);
                for (size_t c = 0; c < cands.size(); ++c) {
                    res.scores[c] += logits[cands[c][0]] - sum;
                }
            }
            for (size_t i = 0; i < tree.nodes.size(); ++i) {
                const float * logits = llama_get_logits_ith(ctx_tgt, i_tree + (int32_t) i);
                const double  sum    = score.log_sum(logits);
                for (const int32_t c : tree.nodes[i].cands) {
                    res.scores[c] += logits[cands[c][tree.nodes[i].depth]] - sum;
                }
            }
            first = tree.end;
        }
        return 0;
    }
"""),
    ("""        GGML_ASSERT(dynamic_cast<server_task_result_apply_lora*>(result.get()) != nullptr);
        res->ok(result->to_json());
        return res;
    };
""",
     """        GGML_ASSERT(dynamic_cast<server_task_result_apply_lora*>(result.get()) != nullptr);
        res->ok(result->to_json());
        return res;
    };

    // Zhiyi: { "prompt", "candidates": [...], "id_slot", "lora": [{ "id", "scale" }] } -> ln P(candidate and the end
    // token | prompt) of each candidate, over the shared ids; null for one that is empty, too long or cannot be written,
    // so that it does not cost the others their scores. A text may also be an array of token ids. "end": false leaves
    // the end token out: how likely the text is to come next, whatever follows it.
    this->post_score = [this](const server_http_req & req) {
        auto res = create_response();
        const server_score & score = ctx_server.score;
        if (!score.loaded()) {
            res->error(format_error_response("This model has no list of its output tokens (zhiyi.output_tokens)", ERROR_TYPE_NOT_SUPPORTED));
            return res;
        }

        // everything is checked here, before a slot is touched; ex_wrapper() answers 400 to an invalid_argument
        auto check = [](bool ok, const char * what) {
            if (!ok) {
                throw std::invalid_argument(what);
            }
        };
        auto read_text = [&](const json & text, bool is_prompt) {
            check(text.is_string() || json_is_array_of_numbers(text), "a text must be a string or an array of token ids");
            const llama_tokens tokens = text.is_string()
                ? common_tokenize(ctx_server.vocab, text.get<std::string>(), /* add_special = */ is_prompt, /* parse_special = */ is_prompt)
                : text.get<llama_tokens>();
            for (const llama_token id : tokens) {
                check(id >= 0 && id < llama_vocab_n_tokens(ctx_server.vocab), "token id outside the vocabulary");
            }
            return tokens;
        };

        const json body = json::parse(req.body);
        server_task task(SERVER_TASK_TYPE_SCORE);

        task.id_slot = json_value(body, "id_slot", 0);
        check(task.id_slot >= 0 && task.id_slot < params.n_parallel, "\\"id_slot\\" is not a slot of this server");

        if (body.contains("lora")) {
            check(body.at("lora").is_array(), "\\"lora\\" must be an array");
            task.params.lora = parse_lora_request(body.at("lora"));
            for (const auto & [id, scale] : task.params.lora) {
                check(id >= 0 && id < (int) params.lora_adapters.size(), "\\"lora\\" names an adapter that is not loaded");
            }
        }

        const llama_tokens prompt = read_text(body.at("prompt"), true);
        check(!prompt.empty(), "\\"prompt\\" is empty");

        const json & cands = body.at("candidates");
        check(cands.is_array() && !cands.empty(), "\\"candidates\\" must be an array with at least one text");
        check(cands.size() <= server_score::N_CANDIDATES, "too many candidates");
        const bool with_end = json_value(body, "end", true);
        size_t longest = 1;
        std::vector<bool> has_score;
        for (const auto & text : cands) {
            llama_tokens cand = read_text(text, false);
            has_score.push_back(!cand.empty() && score.split_shared(cand) && cand.size() < (size_t) server_score::N_POSITIONS);
            if (has_score.back()) {
                if (with_end) {
                    cand.push_back(llama_vocab_eos(ctx_server.vocab));
                }
                longest = std::max(longest, cand.size());
                task.score_cands.push_back(std::move(cand));
            }
        }
        check(prompt.size() + longest <= (size_t) meta->slot_n_ctx, "the prompt and a candidate do not fit in the context");
        auto answer = [&](const server_task_result_score & scored) {
            json out = json::array();
            size_t next = 0;
            for (const bool has : has_score) {
                out.push_back(has ? json(scored.scores.at(next++)) : json());
            }
            res->ok(json { { "scores", out }, { "n_read", scored.n_read }, { "ms", scored.t_ms } });
        };
        if (task.score_cands.empty()) {
            answer({});
            return res;
        }
        task.tokens = server_tokens(prompt, false);

        auto & rd = res->rd;
        task.id = rd.get_new_id();
        rd.post_task(std::move(task));

        auto result = rd.next(req.should_stop);
        if (!result) {
            // connection was closed
            GGML_ASSERT(req.should_stop());
            return res;
        }

        if (result->is_error()) {
            res->error(result->to_json());
            return res;
        }

        const auto * scored = dynamic_cast<server_task_result_score*>(result.get());
        GGML_ASSERT(scored != nullptr);
        answer(*scored);
        return res;
    };
"""),
    # capture around each decode
    ("""                batch.render(off, n_tokens);
                bool ok = decode(n_batch, off);""",
     """                batch.render(off, n_tokens);

                // Zhiyi: the slots asking for a part-of-speech tag whose prompt ends in this view
                std::vector<server_slot *> pos_slots;
                if (pos_head.loaded()) {
                    std::vector<int32_t> rows;
                    for (auto & slot : slots) {
                        if (slot.state == SLOT_STATE_DONE_PROMPT && slot.task && slot.task->params.pos &&
                            slot.i_batch >= off && slot.i_batch < off + n_tokens) {
                            rows.push_back(slot.i_batch - off);
                            pos_slots.push_back(&slot);
                        }
                    }
                    pos_capture.begin(std::move(rows));
                }

                bool ok = decode(n_batch, off);

                if (ok && pos_capture.complete()) {
                    const size_t n_states = pos_head.layers.size() * pos_head.n_embd;
                    for (size_t i = 0; i < pos_slots.size(); ++i) {
                        pos_slots[i]->pos = pos_head.apply(pos_capture.states.data() + i * n_states);
                    }
                }
                if (pos_head.loaded()) {
                    pos_capture.begin({});
                }"""),
    # final response
    ("""        res->stop                  = slot.stop;
        res->post_sampling_probs   = slot.task->params.post_sampling_probs;

        res->verbose           = slot.task->params.verbose;
        res->stream            = slot.task->params.stream;
        res->include_usage     = slot.task->params.include_usage;""",
     """        res->stop                  = slot.stop;
        res->post_sampling_probs   = slot.task->params.post_sampling_probs;
        res->pos                   = slot.pos;

        res->verbose           = slot.task->params.verbose;
        res->stream            = slot.task->params.stream;
        res->include_usage     = slot.task->params.include_usage;"""),
    # "shared_prefix" (Zhiyi IME 1.6.5): several prompts in one /completion request share their
    # common start, computed once (the grouping b11480 has for /decision)
    ("""            tasks.push_back(std::move(task));
        }

        rd.post_tasks(std::move(tasks));
    } catch (const std::exception & e) {
        res->error(format_error_response(e.what(), ERROR_TYPE_INVALID_REQUEST));
        return res;
    }

    bool stream = json_value(data, "stream", false);""",
     """            tasks.push_back(std::move(task));
        }

        // Zhiyi: "shared_prefix": true with several prompts - their common token prefix (an IME page: the
        // instruction and the context before its candidates) is computed once and copied to the others,
        // which compute only their own tokens (the decision endpoint's grouping)
        if (json_value(data, "shared_prefix", false) && tasks.size() > 1 &&
                std::none_of(tasks.begin(), tasks.end(), [](const server_task & t) { return t.is_parent(); })) {
            tasks = server_decision_group_tasks(std::move(tasks), params.n_parallel);
        }

        rd.post_tasks(std::move(tasks));
    } catch (const std::exception & e) {
        res->error(format_error_response(e.what(), ERROR_TYPE_INVALID_REQUEST));
        return res;
    }

    bool stream = json_value(data, "stream", false);"""),
])
# the word choice, the next words and the conversion take turns, each with its own LoRA; making the buffers again at
# every change costs 25 to 50 ms on a graphics card, more than the score itself
edit('src/llama-context.cpp', [
    ("""void llama_context::set_adapters_lora(llama_adapter_lora ** adapters, size_t n_adapters, float * scales) {
""",
     """// Zhiyi: true when b gives the same graph as a, with other data: one adapter each (the order of several could differ),
// with tensors of the same names, shapes and types. No adapter of the context may have been freed.
static bool adapters_lora_same_graph(const llama_adapter_loras & a, const llama_adapter_loras & b) {
    if (a.size() != 1 || b.size() != 1) {
        return false;
    }
    const auto same = [](const ggml_tensor * x, const ggml_tensor * y) {
        return x->type == y->type && ggml_are_same_shape(x, y);
    };
    const auto & weights_a = a.begin()->first->ab_map;
    const auto & weights_b = b.begin()->first->ab_map;
    for (const auto & [name, w] : weights_a) {
        const auto it = weights_b.find(name);
        if (it == weights_b.end() || !same(w.a, it->second.a) || !same(w.b, it->second.b)) {
            return false;
        }
    }
    return weights_a.size() == weights_b.size();
}

void llama_context::set_adapters_lora(llama_adapter_lora ** adapters, size_t n_adapters, float * scales) {
"""),
    ("""    loras.reset(new llama_adapter_loras());

    for (size_t i = 0; i < n_adapters; i ++) {
        if (scales[i] != 0.0f) {
            loras->insert({adapters[i], scales[i]});
        }
    }

    sched_need_reserve = true;
}
""",
     """    const llama_adapter_loras_ptr before = std::move(loras);
    loras.reset(new llama_adapter_loras());

    for (size_t i = 0; i < n_adapters; i ++) {
        if (scales[i] != 0.0f) {
            loras->insert({adapters[i], scales[i]});
        }
    }

    // Zhiyi: the compute buffers fit as they are; only the last graphs, made with the old tensors and scale, must go
    if (sched && adapters_lora_same_graph(*before, *loras)) {
        synchronize();
        for (auto & res : gf_res_prev) {
            res.reset();
        }
        gf_res_prev_active = nullptr;
        return;
    }

    sched_need_reserve = true;
}
"""),
])
# the list of output tokens comes with an output.bias that forbids the other ids; llama.cpp reads it for Qwen2, not for Qwen3
edit('src/models/qwen3.cpp', [
    ("""    // if output is NULL, init from the input tok embed
""",
     """    output_b    = create_tensor(tn(LLM_TENSOR_OUTPUT,      "bias"),   {n_vocab}, TENSOR_NOT_REQUIRED); // Zhiyi
    // if output is NULL, init from the input tok embed
"""),
    ("""    cur = build_lora_mm(model.output, cur, model.output_s);
""",
     """    cur = build_lora_mm(model.output, cur, model.output_s);

    // Zhiyi: as qwen2.cpp
    if (model.output_b != nullptr) {
        cur = ggml_add(ctx0, cur, model.output_b);
    }
"""),
])
print('patched', sys.argv[1])
