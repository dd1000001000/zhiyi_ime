# zhiyi-scheme: the command line tool for input-scheme packs (F8, docs/schemes.md), installed next
# to zhiyi-server.exe: validate a pack, compile a shuangpin pack to the table the IME builds in
# memory (the dictionary bundle's pinyin.<x>-shuangpin.spellings.bin and the test fixtures).
project(cxxime_scheme_tool CXX)

add_executable(cxxime-scheme-tool main.cc)
target_link_libraries(cxxime-scheme-tool PRIVATE cxxime-engine cxxime-shared)
target_compile_options(cxxime-scheme-tool PRIVATE /utf-8)
set_target_properties(cxxime-scheme-tool PROPERTIES OUTPUT_NAME "zhiyi-scheme")
cxxime_add_version_resource(
    cxxime-scheme-tool
    "知意输入法 方案工具"
    "zhiyi-scheme.exe"
    VFT_APP
)
