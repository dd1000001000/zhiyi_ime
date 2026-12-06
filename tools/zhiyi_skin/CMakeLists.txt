# zhiyi-skin: the command line tool for skin authors (docs/skins.md), installed next to
# zhiyi-server.exe. The commands are a library so that they can be tested.
project(cxxime_skin_tool CXX)

add_library(cxxime-skin-tool-lib STATIC EXCLUDE_FROM_ALL
    preview.cc
    skin_tool.cc
)
target_include_directories(cxxime-skin-tool-lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(cxxime-skin-tool-lib PUBLIC
    cxxime-ui-skin
    cxxime-ui
    cxxime-engine
    cxxime-ipc
    cxxime-shared
    gdi32
    user32
)

add_executable(cxxime-skin-tool main.cc)
target_link_libraries(cxxime-skin-tool PRIVATE cxxime-skin-tool-lib)
set_target_properties(cxxime-skin-tool PROPERTIES OUTPUT_NAME "zhiyi-skin")
cxxime_add_version_resource(
    cxxime-skin-tool
    "知意输入法 皮肤工具"
    "zhiyi-skin.exe"
    VFT_APP
)
