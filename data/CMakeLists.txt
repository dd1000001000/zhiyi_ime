# Data generated at build time.
#
# aux_chars.v<N>.tsv, the shape codes of the aux codes (docs/aux-code.md): built from tracked files
# by data/tools/build_aux_data.py into <build>/auxcode/, for the tests and tools. --packs also writes
# the built-in aux-code scheme packs there (F8 §2.5: components / wubi / strokes .scheme.json,
# .chars.tsv, .LICENSE.txt), which scripts/package.py ships in the installer as data/auxcode/ (user
# decision 2026-12-08; the column file stays behind).
set(CXXIME_AUX_DATA_VERSION 1)
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    set(AUX_CHARS_FILE ${CMAKE_BINARY_DIR}/auxcode/aux_chars.v${CXXIME_AUX_DATA_VERSION}.tsv)
    add_custom_command(
        OUTPUT ${AUX_CHARS_FILE}
        BYPRODUCTS ${CMAKE_BINARY_DIR}/auxcode/components.scheme.json
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/build_aux_data.py
                --output ${AUX_CHARS_FILE}
                --report ${CMAKE_BINARY_DIR}/auxcode/aux_chars.report.json
                --packs ${CMAKE_BINARY_DIR}/auxcode
        DEPENDS
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/build_aux_data.py
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/build_uv_data.py
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/dict_builder/source_archive.py
            ${CMAKE_CURRENT_SOURCE_DIR}/tools/aux_component_overrides.tsv
            ${CMAKE_CURRENT_SOURCE_DIR}/uv_chars.tsv
            ${CMAKE_CURRENT_SOURCE_DIR}/wubi86.dict.db.zip
            ${CMAKE_CURRENT_SOURCE_DIR}/pinyin.dict.db.zip
        COMMENT "Building aux-code data aux_chars.v${CXXIME_AUX_DATA_VERSION}.tsv"
        VERBATIM
    )
    add_custom_target(aux-code-data ALL DEPENDS ${AUX_CHARS_FILE})
    # For the tests (test/CMakeLists.txt) and tools that load the real table.
    set(CXXIME_AUX_CHARS_FILE ${AUX_CHARS_FILE} CACHE INTERNAL "aux-code data built from data/")
else()
    message(STATUS "Python 3 not found: aux-code data (aux_chars.tsv) is not built")
    unset(CXXIME_AUX_CHARS_FILE CACHE)
endif()
