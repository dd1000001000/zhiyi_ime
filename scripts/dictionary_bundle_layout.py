# Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

# Shuangpin schemes (engine.shuangpin_scheme): one spelling table each, sharing pinyin.dict.bin.
SHUANGPIN_SCHEME_NAMES = (
    "microsoft",
    "xiaohe",
    "ziranma",
    "sogou",
    "abc",
    "shoudao",
)

SHUANGPIN_MANIFEST_FILES = tuple(
    (
        f"pinyin_spellings_{name}_shuangpin",
        f"pinyin.{name}-shuangpin.spellings.bin",
    )
    for name in SHUANGPIN_SCHEME_NAMES
)

MANIFEST_FILES = (
    ("pinyin_dict", "pinyin.dict.bin"),
    ("pinyin_idx", "pinyin.dict.idx"),
    ("pinyin_spellings", "pinyin.spellings.bin"),
    *SHUANGPIN_MANIFEST_FILES,
    ("pinyin_topn", "pinyin.topn.bin"),
    ("pinyin_reverse_index", "pinyin.reverse.idx"),
    ("wubi_dict", "wubi86.dict.bin"),
    ("wubi_prefix_index", "wubi86.dict.idx"),
    ("wubi_reverse_index", "wubi86.reverse.idx"),
)

REQUIRED_MANIFEST_ROLES = frozenset(role for role, _ in MANIFEST_FILES)

# The built-in Traditional shape tables (issue #76, S10; method ids table:<id>), built by
# data/tools/build_builtin_tables.py (prepare_dictionary_bundle.py prepare_table_dictionary) into
# tables/<id>.dict.bin, .dict.idx (prefix index v2) and .json (code keys, key names, options). Optional
# roles like the rest of the Traditional data: a table is offered only where its three roles are.
BUILTIN_TABLE_IDS = ("cangjie5", "cangjie3", "quick3", "array30")
BUILTIN_TABLE_MANIFEST_FILES = tuple(
    (f"table_{table_id}_{part}", f"tables/{table_id}.{suffix}")
    for table_id in BUILTIN_TABLE_IDS
    for part, suffix in (("dict", "dict.bin"), ("index", "dict.idx"), ("meta", "json"))
)

ZHUYIN_JYUTPING_MANIFEST_FILES = (
    # 注音 (Z2): the tone of each character's reading (data/zhuyin-tones.bin, copied as is;
    # data/tools/build_zhuyin_tones.py from libchewing-data's tsi.csv).
    ("zhuyin_tones", "zhuyin-tones.bin"),
    # 粵拼 (J1): its own dictionary (data/jyutping.dict.db.zip, data/tools/build_jyutping_dictionary.py)
    # with its own syllables and spellings (data/jyutping.schema.json), and the colloquial list.
    ("jyutping_dict", "jyutping.dict.bin"),
    ("jyutping_idx", "jyutping.dict.idx"),
    ("jyutping_topn", "jyutping.topn.bin"),
    ("jyutping_spellings", "jyutping.spellings.bin"),
    ("yue_colloquial", "yue_colloquial.txt"),
)

# The Traditional Chinese data (issue #62). In the installer since P19 (owner, plan A 2026-12-17: all
# Traditional data ships, nothing is downloaded), yet optional roles ("required": false) in the
# manifest: the runtime offers Traditional only where its files are (hant_ready), and the package
# checks require them instead (HANT_PACKAGE_ROLES). It shares the Simplified spelling and shuangpin
# tables (prepare_dictionary_bundle.py prepare_hant_pinyin_dictionary). The Traditional Wubi 86 table,
# 五笔 86（繁體）, is derived when packing (prepare_hant_wubi_dictionary).
OPTIONAL_MANIFEST_FILES = (
    ("pinyin_hant_dict", "pinyin-hant.dict.bin"),
    ("pinyin_hant_idx", "pinyin-hant.dict.idx"),
    ("pinyin_hant_topn", "pinyin-hant.topn.bin"),
    # The 台灣 / 香港 wording weights (data/pinyin-hant.regions.tsv, copied as is); not needed for
    # hant_ready: without it every variant uses the dictionary's own weights.
    ("pinyin_hant_regions", "pinyin-hant.regions.tsv"),
    ("wubi_hant_dict", "wubi86-hant.dict.bin"),
    ("wubi_hant_prefix_index", "wubi86-hant.dict.idx"),
    *BUILTIN_TABLE_MANIFEST_FILES,
    *ZHUYIN_JYUTPING_MANIFEST_FILES,
)
# Every Traditional role a release package carries (scripts/package_checks/preflight.py).
HANT_PACKAGE_ROLES = frozenset(role for role, _ in OPTIONAL_MANIFEST_FILES)
# The zh-Hant word n-gram (ngram-ml-1024, Apache-2.0; Taiwan forms): scripts/fetch_deps.py puts it in
# models/ngram as HANT_NGRAM_SOURCE, the installer in the program's ngram folder as HANT_NGRAM.
HANT_NGRAM_SOURCE = "zh-Hant-free.ngram"
HANT_NGRAM = "zh-Hant.ngram"
# The Cantonese word n-gram of jyutping (laya.ngram_yue), under one name in both.
YUE_NGRAM = "zh-yue.ngram"
PINYIN_SPELLING_FILES = tuple(
    filename for role, filename in MANIFEST_FILES if role.startswith("pinyin_spellings")
)
REQUIRED_BUNDLE_FILES = (
    "dictionary_manifest.json",
    *(filename for _, filename in MANIFEST_FILES),
    "default.json",
    "settings_presets.json",
    "punctuation.json",
    "symbols.json",
)
