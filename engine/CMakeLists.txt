project(cxxime-engine CXX)

add_library(cxxime-engine STATIC
    src/composition_state.cc
    src/word_gap.cc
    src/commit_learning.cc
    src/composition_presentation.cc
    src/context.cc
    src/pinyin_segment_paths.cc
    src/pinyin_segmentor.cc
    src/pinyin_resource.cc
    src/pinyin_scheme.cc
    src/pinyin_user_code.cc
    src/dict.cc
    src/dict_user_data.cc
    src/dict_span_query.cc
    src/mapped_file.cc
    src/dict_wubi_query.cc
    src/extension_lexicon.cc
    src/listed_words.cc
    src/import_text.cc
    src/mixed_word_list.cc
    src/word_list_read.cc
    src/word_list_resolve.cc
    src/table_source.cc
    src/table_compiler.cc
    src/table_files.cc
    src/table_word_code.cc
    src/table_words.cc
    src/user_data_file.cc
    src/profile_stats.cc  # issue #78
    src/memory_finder.cc  # 记忆 of 高级模型
    src/memory_rules.cc
    src/memory_words.cc
    src/disabled_system_lexicon.cc
    src/user_lexicon.cc
    src/user_lexicon_state.cc
    src/user_lexicon_query.cc
    src/user_data_merge.cc
    src/candidate_preference.cc
    src/manual_candidate_order.cc
    src/wubi_prefix_index.cc
    src/spellings_index.cc
    src/fuzzy_pinyin.cc
    src/typo_suppressions.cc
    src/syllabifier.cc
    src/reading_match.cc
    src/pinyin_composer.cc
    src/pinyin_path_filter.cc
    src/composition_aux.cc
    src/slot_aux.cc
    src/direct_aux.cc
    src/pinyin_partial_candidates.cc
    src/pinyin_translator.cc
    src/pinyin_aux.cc
    src/shuangpin_bridge.cc
    src/shuangpin_source.cc
    src/pinyin_typo.cc
    src/page_key.cc
    src/pinyin_processor.cc
    src/wubi_translator.cc
    src/wubi_processor.cc
    src/wubi_edit.cc
    src/wubi_input_policy.cc
    src/table_keys.cc
    src/table_reverse.cc
    src/config.cc
    src/input_methods.cc
    # 混输 (mixed_input.h)
    src/mixed_keys.cc
    src/mixed_align.cc
    src/mixed_fuzzy.cc
    src/told_words.cc
    src/word_counts.cc
    src/mixed_input.cc
    src/expanded_panel.cc  # issue #69
    src/key_segments.cc
    src/engine_mixed.cc
    src/word_editing.cc
    src/config_skin.cc
    src/glossary.cc
    src/candidate_placement.cc
    src/method_traits.cc
    src/table_choice.cc
    src/zhuyin_layout.cc  # issue #62 Z1 (data line)
    src/zhuyin_input.cc
    src/zhuyin_processor.cc
    src/yue_colloquial.cc  # issue #62 J2
    src/custom_phrases.cc
    src/phrase_template.cc
    src/word_followers.cc
    src/script_convert.cc
    src/hant_forms.cc
    src/aux_code.cc
    src/scheme_package.cc
    src/scheme_chars.cc
    src/aux_table_import.cc  # issue #91: plain aux-code tables as scheme packs
    src/shuangpin_compiler.cc
    src/shuangpin_pack.cc
    src/plugin_rank.cc
    src/word_scores.cc
    src/engine_choice.cc
    src/plugin_sentences.cc
    src/model_provider.cc
    src/context_budget.cc
    src/steady_text.cc
    src/u_mode.cc
    src/uv_mode_processor.cc
    src/v_mode.cc
    src/engine.cc
    src/engine_diagnostics.cc
    src/candidate_tiers.cc
    src/later_pages.cc
    src/engine_runtime.cc
    src/ascii_composer.cc
    src/short_code_cache.cc
    src/output_composer.cc
    src/punctuation.cc
    src/auto_pair.cc
    src/symbol_processor.cc
    src/symbol_table.cc
)

target_include_directories(cxxime-engine PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(cxxime-engine PUBLIC
    cxxime-shared
    nlohmann_json
    bcrypt  # scheme_chars.cc: SHA-256 of built-in aux packs (F8)
)

# ---- Laya context reranking (ONNX Runtime: CPU, or a graphics card through DirectML) ----
# onnxruntime.dll is delay-loaded: executables that link the engine but never load a model
# (tests, tools, settings) start without it. LayaRerank only calls into ONNX Runtime after
# checking that the model files exist and the DLL can be loaded.
# The x86 build only produces the in-process modules for 32-bit applications (the server is
# 64-bit), so it gets a no-op LayaRerank and no ONNX Runtime.
target_sources(cxxime-engine PRIVATE src/english_lexicon.cc src/english_candidates.cc src/english_learning.cc
    src/english_sentence_lane.cc
    src/experience_log.cc src/gpu_adapters.cc src/vulkan_gpus.cc)
# 改错; in the x86 build too: the text service looks for the sentence. normaliz: NormalizeString.
target_sources(cxxime-engine PRIVATE src/text_correction.cc)
target_link_libraries(cxxime-engine PUBLIC normaliz)
target_include_directories(cxxime-engine PRIVATE ${CXXIME_GENERATED_INCLUDE_DIR})
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    set(LAYA_ORT_DIR ${CMAKE_SOURCE_DIR}/third_party/onnxruntime CACHE PATH "ONNX Runtime (onnxruntime-win-x64) root")
    if(NOT EXISTS ${LAYA_ORT_DIR}/include/onnxruntime_cxx_api.h)
        message(FATAL_ERROR "ONNX Runtime not found in ${LAYA_ORT_DIR}; run python scripts/fetch_onnxruntime.py")
    endif()
    target_sources(cxxime-engine PRIVATE
        src/laya_rerank.cc
        src/laya/text_util.cpp
        src/laya/tokenizer.cpp
        src/laya/slots.cpp
        src/laya/model_sentences.cpp
        src/laya/ngram.cpp
        src/laya/next_words.cpp
        src/next_words_page.cc
        src/laya/reranker.cpp
        src/laya/reranker_compose.cpp
        src/laya/decoder_composer.cpp
        src/machine_translation.cc
        src/llama_process.cc
        src/uni_model.cc
        src/voice_recognizer.cc
        src/qwen_asr.cc
        src/voice_files.cc
        src/own_voice.cc
        # The candidate search (lattice/lattice.h); with the n-gram, so 64-bit only.
        src/lattice/syllables.cc
        src/lattice/word_index.cc
        src/lattice/keyboard.cc
        src/lattice/spelling_table.cc
        src/lattice/spelling_rules.cc
        src/lattice/zhuyin_spellings.cc
        src/lattice/word_chart.cc
        src/lattice/sentence_search.cc
        src/lattice/readings.cc
        src/lattice/page_order.cc
        src/lattice/lattice.cc
        # ... and the candidate pages made from it.
        src/lattice_source.cc
        src/lattice_page.cc
        src/engine_lattice.cc
        src/engine_lattice_models.cc
        src/engine_lattice_zhuyin.cc
    )
    target_include_directories(cxxime-engine PRIVATE src)
    # Offline translation (machine_translation.h) and 高级模型 (uni_model.h; normaliz: its text as NFC):
    # llama-server.exe over HTTP on 127.0.0.1.
    target_link_libraries(cxxime-engine PUBLIC winhttp ws2_32 bcrypt normaliz)
    target_include_directories(cxxime-engine PRIVATE ${LAYA_ORT_DIR}/include)
    target_link_libraries(cxxime-engine PUBLIC ${LAYA_ORT_DIR}/lib/onnxruntime.lib delayimp)
    target_link_options(cxxime-engine INTERFACE /DELAYLOAD:onnxruntime.dll)
    set(LAYA_ORT_RUNTIME_FILES
        ${LAYA_ORT_DIR}/lib/onnxruntime.dll
        ${LAYA_ORT_DIR}/lib/onnxruntime_providers_shared.dll
        ${LAYA_ORT_DIR}/lib/DirectML.dll
        CACHE INTERNAL "ONNX Runtime DLLs shipped next to cxxime-server.exe")
else()
    target_sources(cxxime-engine PRIVATE src/laya_rerank_stub.cc src/engine_lattice_stub.cc)
    set(LAYA_ORT_RUNTIME_FILES "" CACHE INTERNAL "ONNX Runtime DLLs shipped next to cxxime-server.exe")
endif()
