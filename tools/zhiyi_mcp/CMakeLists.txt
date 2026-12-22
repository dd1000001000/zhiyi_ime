# zhiyi-mcp: the MCP server an AI app starts to see and change the settings (docs/settings-mcp.md).
# It speaks MCP on standard input and output and passes the requests on to zhiyi-server. The
# installer copies it to the install base, a path that stays the same after an update.
project(cxxime_mcp CXX)

add_executable(zhiyi-mcp main.cc mcp_server.cc)
target_include_directories(zhiyi-mcp PRIVATE ${CXXIME_GENERATED_INCLUDE_DIR})
target_link_libraries(zhiyi-mcp PRIVATE cxxime-ipc nlohmann_json)
target_compile_options(zhiyi-mcp PRIVATE /utf-8)
if(NOT CXXIME_PRODUCTION_BUILD)
    # --pipe <full name>: another control pipe than the installed input method's, for tests.
    target_compile_definitions(zhiyi-mcp PRIVATE CXXIME_MCP_PIPE_OPTION)
endif()
cxxime_add_version_resource(
    zhiyi-mcp
    "知意输入法 设置 MCP"
    "zhiyi-mcp.exe"
    VFT_APP
)
