project(cxxime-server CXX)

# User model plugins (plugin_host.h): used by the server, and by Settings for the manifests and
# the consent (plugin_manifest.h).
add_library(cxxime-plugin-host STATIC
    src/plugin_host.cc
    src/plugin_manifest.cc
    src/plugin_process.cc
    src/plugin_ranking.cc
    src/plugin_text.cc
    src/plugin_translation.cc
    src/plugin_trouble.cc
    src/own_model.cc
    src/uni_scorer.cc
    src/steady_notes.cc
    src/next_words_scored.cc
)
target_include_directories(cxxime-plugin-host PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_include_directories(cxxime-plugin-host PRIVATE ${CXXIME_GENERATED_INCLUDE_DIR})
target_link_libraries(cxxime-plugin-host PUBLIC
    cxxime-engine
    cxxime-shared
    nlohmann_json
    bcrypt
)

add_executable(cxxime-server WIN32
    src/config_store.cc
    src/config_write_coordinator.cc
    src/continuation_worker.cc
    src/next_words_worker.cc
    src/candidate_preference_save_worker.cc
    src/diagnostic_log_maintenance_worker.cc
    src/correction_layout.cc
    src/correction_painter.cc
    src/correction_panel.cc
    src/correction_panel_text.cc
    src/correction_service.cc
    src/input_method_hotkey.cc
    src/ipc_response_builder.cc
    src/main.cc
    src/server_app.cc
    src/session_manager.cc
    src/mixed_session.cc
    src/mixed_session.h
    src/skin_loader.cc
    src/system_lifecycle_monitor.cc
    src/lexicon_control_handler.cc
    src/machine_translator.cc
    src/mcp_service.cc
    src/ui_candidate_page_conversion.cc
    src/ui_presentation_controller.cc
    src/ui_presentation_router.cc
    src/uni_queue.cc
    src/uni_queue.h
    src/memory_store.cc
    src/memory_worker.cc
    src/user_backup_service.cc
    src/voice_bar_text.cc
    src/voice_builtin.cc
    src/voice_overlay.cc
    src/voice_plugin_backend.cc
    src/voice_recorder.cc
    src/voice_service.cc
    src/word_list_service.cc
    src/phrase_service.cc
    src/aux_code_service.cc
)

target_include_directories(cxxime-server PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(cxxime-server PRIVATE
    cxxime-shared
    cxxime-engine
    cxxime-ipc
    cxxime-ui
    cxxime-ui-skin
    cxxime-plugin-host
    cxxime-settings-model
    shell32
    advapi32
    ole32
    uuid
    wtsapi32
    d2d1
    dwrite
    shcore
)
if(NOT CXXIME_PRODUCTION_BUILD)
    # --test-user-data <folder> (main.cc)
    target_compile_definitions(cxxime-server PRIVATE CXXIME_SERVER_TEST_OPTION)
endif()

# Laya: ONNX Runtime DLLs and (when present) the model next to the server executable.
if(LAYA_ORT_RUNTIME_FILES)
    add_custom_command(TARGET cxxime-server POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${LAYA_ORT_RUNTIME_FILES} $<TARGET_FILE_DIR:cxxime-server>
    )
endif()
set(LAYA_MODEL_SOURCE_DIR ${CMAKE_SOURCE_DIR}/models/laya CACHE PATH "Laya model directory (laya.int8g.onnx, tokenizer.json, rl_agent_config.json, unified_vocab.json)")
if(EXISTS ${LAYA_MODEL_SOURCE_DIR}/tokenizer.json)
    # Copied by a file-level rule (not POST_BUILD), so replacing the model updates the copy
    # without relinking the server.
    set(LAYA_MODEL_FILES tokenizer.json)
    # The unified model (choice + long-pinyin continuation) reads its units and characters
    # from unified_vocab.json; without it the server keeps to the word choice.
    if(EXISTS ${LAYA_MODEL_SOURCE_DIR}/unified_vocab.json)
        list(APPEND LAYA_MODEL_FILES unified_vocab.json)
    endif()
    # The one graph with the context's KV cache, run on the CPU instead of the whole graph
    # (engine/src/laya/reranker.h kOneGraphFiles); the next-word one graph comes with
    # next_rows.json (its rows' texts and each language's masks, engine/src/laya/next_words.h); a Lite
    # model's one graph (laya.one.w4.onnx) has its decoder beside it (laya.next.head / step.w4.onnx);
    # zhen-feather-1127 and later are one file (laya.feather.onnx). rl_agent_config.json: only the old Laya prompt format.
    foreach(file rl_agent_config.json laya.feather.onnx laya.one.next.slim.onnx laya.one.next.w8.onnx next_rows.json laya.one.w4.onnx
            laya.next.head.w4.onnx laya.next.step.w4.onnx laya.one.fused.int8g.onnx laya.one.int8g.onnx laya.int8g.onnx)
        if(EXISTS ${LAYA_MODEL_SOURCE_DIR}/${file})
            list(APPEND LAYA_MODEL_FILES ${file})
        endif()
    endforeach()
    set(LAYA_MODEL_OUTPUTS)
    foreach(file ${LAYA_MODEL_FILES})
        set(out ${CMAKE_CURRENT_BINARY_DIR}/laya/${file})
        add_custom_command(OUTPUT ${out}
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${LAYA_MODEL_SOURCE_DIR}/${file} ${out}
            DEPENDS ${LAYA_MODEL_SOURCE_DIR}/${file}
            COMMENT "Copying Laya model file ${file}")
        list(APPEND LAYA_MODEL_OUTPUTS ${out})
    endforeach()
    add_custom_target(laya-model ALL DEPENDS ${LAYA_MODEL_OUTPUTS})
    add_dependencies(cxxime-server laya-model)
else()
    message(STATUS "Laya model not found in ${LAYA_MODEL_SOURCE_DIR}; reranking stays off until it is installed")
endif()

set_target_properties(cxxime-server PROPERTIES OUTPUT_NAME "zhiyi-server")
cxxime_add_version_resource(
    cxxime-server
    "知意输入法 后台服务"
    "zhiyi-server.exe"
    VFT_APP
)

# Keep this tool next to the server so both use the same model and optional npu/ directory.
if(CXXIME_BUILD_TOOLS AND CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_executable(zhiyi-npu-bench EXCLUDE_FROM_ALL ${CMAKE_SOURCE_DIR}/scripts/npu/benchmark.cpp)
    target_include_directories(zhiyi-npu-bench PRIVATE ${CMAKE_SOURCE_DIR}/engine/src)
    target_link_libraries(zhiyi-npu-bench PRIVATE cxxime-engine)
    if(TARGET laya-model)
        add_dependencies(zhiyi-npu-bench laya-model)
        if(CMAKE_CONFIGURATION_TYPES)
            add_custom_command(TARGET zhiyi-npu-bench POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_directory
                    ${CMAKE_CURRENT_BINARY_DIR}/laya $<TARGET_FILE_DIR:zhiyi-npu-bench>/laya)
        endif()
    endif()
    if(LAYA_ORT_RUNTIME_FILES)
        add_custom_command(TARGET zhiyi-npu-bench POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${LAYA_ORT_RUNTIME_FILES} $<TARGET_FILE_DIR:zhiyi-npu-bench>)
    endif()
endif()
