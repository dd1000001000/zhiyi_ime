project(cxxime-settings CXX)

# The settings' rules without a window: values, checks and texts, used by the Settings window and by
# zhiyi-server (settings changed through zhiyi-mcp).
add_library(cxxime-settings-model STATIC
    aux_code_data.cc
    aux_code_data.h
    basic_view_model.cc
    basic_view_model.h
    dictionary_settings.cc
    dictionary_settings.h
    glossary_packs.cc
    glossary_packs.h
    i18n.cc
    i18n.h
    input_view_model.cc
    input_view_model.h
    installed_models.cc
    installed_models.h
    learning_settings.cc
    learning_settings.h
    lists_view_model.cc
    lists_view_model.h
    mcp_methods.cc
    mcp_methods.h
    models_settings.cc
    models_settings.h
    models_util.h
    punctuation_table.cc
    punctuation_table.h
    scheme_choices.cc
    scheme_choices.h
    scheme_manager.cc
    scheme_manager.h
    settings_catalog.cc
    settings_catalog.h
    settings_tables.cc
    settings_tables.h
    settings_view_model.cc
    settings_view_model.h
    switch_keys.cc
    switch_keys.h
)
target_include_directories(cxxime-settings-model PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(cxxime-settings-model PUBLIC
    cxxime-engine
    cxxime-ipc
    cxxime-plugin-host
    cxxime-shared
    miniz
    nlohmann_json
)

add_executable(cxxime-settings WIN32
    main.cc
    basic_services.cc
    basic_services.h
    settings_pages.h
    settings_service.cc
    settings_service.h
    system_look.cc
    system_look.h
    dev_hooks.cc
    dev_hooks.h
    web_api.cc
    web_api.h
    web_api_basic.cc
    web_api_data.cc
    web_api_data_pages.cc
    web_api_input.cc
    web_api_tables.cc
    web_api_profile.cc
    web_api_playground.cc
    web_api_uni.cc
    web_api_memory.cc
    tables_service.cc
    tables_service.h
    data_pages.h
    data_services.cc
    data_services.h
    dictionary_page.cc
    dictionary_page.h
    learning_page.cc
    learning_page.h
    web_api_lists.cc
    lists_service.cc
    lists_service.h
    web_api_models.cc
    web_api_own_voice.cc
    ${CMAKE_SOURCE_DIR}/server/src/voice_recorder.cc  # the voice sample
    models_install.cc
    models_install.h
    models_services.cc
    models_services.h
    web_api_pages.h
    web_bridge.cc
    web_bridge.h
    web_file_dialog.cc
    web_file_dialog.h
    web_host.cc
    web_host.h
    window_state.cc
    window_state.h
    data_move.cc
    data_move.h
    hotkey_check.cc
    hotkey_check.h
    key_text.cc
    key_text.h
    settings_theme.h
    settings.manifest
    settings.rc
)

set_source_files_properties(settings.rc PROPERTIES
    COMPILE_FLAGS "/i${CMAKE_SOURCE_DIR}"
    # The Ninja generator's resource compiler rule ignores the /i flag above; a source-level
    # include directory works with every generator. (Not added to the target: the repo root
    # contains a VERSION file that would shadow the C++ <version> header.)
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}
)

target_include_directories(cxxime-settings PRIVATE
    ${CXXIME_GENERATED_INCLUDE_DIR}
    ${CMAKE_SOURCE_DIR}/engine/include
    ${CMAKE_SOURCE_DIR}/resource
    ${CMAKE_SOURCE_DIR}/server/src
    ${CMAKE_SOURCE_DIR}/shared/include
    ${CMAKE_SOURCE_DIR}/third_party/nlohmann
)

target_link_libraries(cxxime-settings PRIVATE
    cxxime-settings-model
    cxxime-engine
    cxxime-ipc
    cxxime-plugin-host
    cxxime-shared
    cxxime-ui
    cxxime-update
    miniz
    comctl32.lib
    imm32.lib
)

# The WebView2 settings window (web_host.cc; user 2026-12-09). Microsoft's SDK (third_party/webview2,
# BSD-3) with its loader linked in statically, so no WebView2Loader.dll ships. Only the x64 loader is
# kept: the installer needs 64-bit Windows (scripts/nsis/setup.nsh, RunningX64), and the x86 build
# (build-package-x86) builds the 32-bit TSF / IMM modules only (target cxxime-platform-modules).
target_include_directories(cxxime-settings PRIVATE ${CMAKE_SOURCE_DIR}/third_party/webview2/include)
target_link_directories(cxxime-settings PRIVATE ${CMAKE_SOURCE_DIR}/third_party/webview2/x64)
target_link_libraries(cxxime-settings PRIVATE dwmapi.lib shcore.lib version.lib)
# A development build also finds the page in the source folder (web_host.cc web_folder()), so an
# edited page shows without building; installed builds use <exe folder>\settings-web only.
# It also has the test hooks of dev_hooks.h (the DevTools port for dev/settings_web/cdp.py, test
# mode); a production build has neither.
if(NOT CXXIME_PRODUCTION_BUILD)
    target_compile_definitions(cxxime-settings PRIVATE
        CXXIME_SETTINGS_WEB_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/web"
        CXXIME_SETTINGS_DEV_HOOKS=1)
endif()
# The page next to the program, as installed (scripts/package.py copies the same folder).
add_custom_command(TARGET cxxime-settings POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_SOURCE_DIR}/web
            $<TARGET_FILE_DIR:cxxime-settings>/settings-web
)

set_target_properties(cxxime-settings PROPERTIES OUTPUT_NAME "zhiyi-settings")
# The graphics card speed test (models_services.cc) loads the model: ONNX Runtime next to the
# executable, as in the installed folder.
if(LAYA_ORT_RUNTIME_FILES)
    add_custom_command(TARGET cxxime-settings POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${LAYA_ORT_RUNTIME_FILES} $<TARGET_FILE_DIR:cxxime-settings>
    )
endif()
cxxime_add_version_resource(
    cxxime-settings
    "知意输入法 设置"
    "zhiyi-settings.exe"
    VFT_APP
)
