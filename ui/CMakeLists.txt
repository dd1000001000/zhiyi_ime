project(cxxime-ui CXX)

add_library(cxxime-ui STATIC
    src/candidate_glass.cc
    src/candidate_window.cc
    src/d2d_renderer.cc
    src/expanded_layout.cc
    src/gdi_renderer.cc
    src/layout.cc
    src/mixed_layout.cc
    src/popups/correction_layout.cc
    src/popups/correction_popup.cc
    src/popups/indicator_menu.cc
    src/popups/language_notice.cc
    src/popups/popup_canvas.cc
    src/popups/popup_window.cc
    src/popups/popups.cc
    src/popups/voice_popup.cc
    src/skin_painter.cc
    src/theme.cc
    src/window_position.cc
)

target_include_directories(cxxime-ui PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/engine/include
)

target_link_libraries(cxxime-ui PUBLIC
    cxxime-shared
    d2d1
    dwmapi
    dwrite
    msimg32
)

# Skin images: decoding, drawing and the offscreen preview. Also in the TSF modules, which load into
# every process: the image codecs must stay a COM object (CoCreateInstance), so that only a program
# whose candidate window they draw loads them. No function of windowscodecs.dll may be called directly.
add_library(cxxime-ui-skin STATIC EXCLUDE_FROM_ALL
    skin/src/skin_images.cc
    skin/src/skin_layers.cc
    skin/src/skin_painter_impl.cc
    skin/src/skin_placement.cc
    skin/src/skin_render.cc
)

target_include_directories(cxxime-ui-skin PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/skin/include
)

target_link_libraries(cxxime-ui-skin PUBLIC
    cxxime-ui
    cxxime-engine
    cxxime-shared
    d2d1
    ole32
    windowscodecs
)
