cmake_minimum_required(VERSION 3.15)

set_property(
    DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION"
)
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" CXXIME_VERSION LIMIT_COUNT 1)
string(STRIP "${CXXIME_VERSION}" CXXIME_VERSION)
if(NOT CXXIME_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)(-[0-9A-Za-z.-]+)?$")
    message(FATAL_ERROR "VERSION must contain a valid semantic version")
endif()
set(CXXIME_VERSION_BASE "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}")

project(cxxime VERSION "${CXXIME_VERSION_BASE}" LANGUAGES C CXX)

set(CXXIME_VERSION_NUMERIC
    "${PROJECT_VERSION_MAJOR},${PROJECT_VERSION_MINOR},${PROJECT_VERSION_PATCH},0"
)
set(CXXIME_VERSION_NUMERIC_DOTTED
    "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${PROJECT_VERSION_PATCH}.0"
)
set(CXXIME_GENERATED_INCLUDE_DIR "${CMAKE_BINARY_DIR}/generated/include")
file(MAKE_DIRECTORY "${CXXIME_GENERATED_INCLUDE_DIR}/cxxime")
configure_file(
    "${CMAKE_SOURCE_DIR}/cmake/version.h.in"
    "${CXXIME_GENERATED_INCLUDE_DIR}/cxxime/version.h"
    @ONLY
)
include(cmake/CxximeVersion.cmake)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(WIN32)
    add_definitions(-DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -D_CRT_SECURE_NO_WARNINGS -DNOMINMAX)
    # Static link VC++ runtime — no vcredist dependency on target machines
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/utf-8)
endif()

# Reproducible Release binaries (RELEASING.md): /Brepro puts a hash of the contents where the PE
# headers would carry the build time, and /pathmap keeps the source and build folders out of the
# binaries (__FILE__), so a rebuild of the same commit with the same toolchain is byte-identical.
if(MSVC)
    file(TO_NATIVE_PATH "${CMAKE_SOURCE_DIR}" CXXIME_NATIVE_SOURCE_DIR)
    file(TO_NATIVE_PATH "${CMAKE_BINARY_DIR}" CXXIME_NATIVE_BINARY_DIR)
    add_compile_options(
        "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/Brepro>"
        # /pathmap only works together with /experimental:deterministic (which also warns about
        # __DATE__ / __TIME__; the sources use neither).
        "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/experimental:deterministic>"
        "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/pathmap:${CXXIME_NATIVE_BINARY_DIR}=build>"
        "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/pathmap:${CXXIME_NATIVE_SOURCE_DIR}=src>"
    )
    add_link_options("$<$<CONFIG:Release>:/Brepro>")
    string(APPEND CMAKE_STATIC_LINKER_FLAGS_RELEASE " /Brepro")
endif()

option(CXXIME_BUILD_TESTS "Build tests" ON)
option(CXXIME_BUILD_TOOLS "Build development tools" ON)
option(CXXIME_BUILD_HOST_PROBE "Build the IME host diagnostic probe" OFF)
option(CXXIME_ENABLE_HOST_DIAGNOSTICS "Compile host diagnostic instrumentation" OFF)
set(CXXIME_HOST_TAKEOVER_DIAGNOSTICS_DIR
    "${CMAKE_SOURCE_DIR}/diagnostics/host_takeover"
)

# Data directory resolution:
#   Production (default): CXXIME_PRODUCTION_BUILD=ON  → <exe_dir>/data/
#   Development:          CXXIME_PRODUCTION_BUILD=OFF → ${CMAKE_SOURCE_DIR}/data/
option(CXXIME_PRODUCTION_BUILD "Build for production install" ON)

if(NOT CXXIME_PRODUCTION_BUILD)
    add_compile_definitions(CXXIME_DATA_DIR="${CMAKE_SOURCE_DIR}/data/")
endif()

add_subdirectory(third_party/sqlite3)
add_subdirectory(third_party/nlohmann)
add_subdirectory(third_party/darts-clone)
add_subdirectory(third_party/miniz)
add_subdirectory(shared)
add_subdirectory(engine)
add_subdirectory(ipc)
add_subdirectory(legacy_ime)
add_subdirectory(resource)
add_subdirectory(tsf)
add_subdirectory(server)
add_subdirectory(ui)
add_subdirectory(installer)
add_subdirectory(update)
add_subdirectory(data)

# Development tools, tests and the host probe are not in the public repository; they are built
# when a local copy is present.
if(CXXIME_BUILD_HOST_PROBE AND EXISTS "${CMAKE_SOURCE_DIR}/diagnostics/host_takeover/probe/CMakeLists.txt")
    add_subdirectory(diagnostics/host_takeover/probe)
endif()

add_custom_target(cxxime-platform-modules
    DEPENDS cxxime-ime cxxime-tsf
)
if(TARGET cxxime-ime-host-probe)
    add_dependencies(cxxime-platform-modules cxxime-ime-host-probe)
endif()

if(CXXIME_BUILD_TESTS)
    enable_testing()
endif()

# The release dictionary pipeline always needs topn_builder. Benchmark tools
# remain conditional inside this subdirectory.
add_subdirectory(tools/topn_index)

# zhiyi-skin, the skin authors' tool, installed with the input method.
add_subdirectory(tools/zhiyi_skin)

# zhiyi-scheme, the scheme authors' tool (F8), installed with the input method; it also compiles
# the dictionary bundle's shuangpin tables and the test fixtures from the scheme packs.
add_subdirectory(tools/zhiyi_scheme)

if(CXXIME_BUILD_TESTS AND EXISTS "${CMAKE_SOURCE_DIR}/test/CMakeLists.txt")
    add_subdirectory(test)
endif()

if(CXXIME_BUILD_TOOLS)
    foreach(tool dict_query laya_smoke sqlite_query ipc_test candidate_window_tool
                 tsf_position_tool query_bench tray_icon_tool punct_test update_tool voice_smoke)
        if(EXISTS "${CMAKE_SOURCE_DIR}/tools/${tool}/CMakeLists.txt")
            add_subdirectory(tools/${tool})
        endif()
    endforeach()
endif()

add_subdirectory(settings)

# 通用形码最小版的验收程序（真实引擎按键）；只在使用者显式构建该目标时生成。
if(EXISTS "${CMAKE_SOURCE_DIR}/tools/shape_smoke/main.cpp")
    add_executable(cxxime-shape-smoke tools/shape_smoke/main.cpp)
    target_link_libraries(cxxime-shape-smoke PRIVATE cxxime-engine cxxime-shared)
    if(LAYA_ORT_RUNTIME_FILES)
        add_custom_command(TARGET cxxime-shape-smoke POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different ${LAYA_ORT_RUNTIME_FILES} $<TARGET_FILE_DIR:cxxime-shape-smoke>)
    endif()
endif()

# 使用真实后台进程与公开 IPC 客户端的集成验收（仍需自行启动后台与设置形码配置）。
if(EXISTS "${CMAKE_SOURCE_DIR}/tools/shape_ipc_smoke/main.cpp")
    add_executable(cxxime-shape-ipc-smoke tools/shape_ipc_smoke/main.cpp)
    target_link_libraries(cxxime-shape-ipc-smoke PRIVATE cxxime-ipc cxxime-shared)
endif()

# 竖直候选框翻到光标上方时，第一候选必须在离光标最近的一端；此回归只使用隐藏窗口。
if(EXISTS "${CMAKE_SOURCE_DIR}/tools/candidate_direction_smoke/main.cpp")
    add_executable(cxxime-candidate-direction-smoke tools/candidate_direction_smoke/main.cpp)
    target_link_libraries(cxxime-candidate-direction-smoke PRIVATE cxxime-ui cxxime-engine)
endif()
