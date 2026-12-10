#!/usr/bin/env python3
"""Build aux_chars.v<N>.tsv, the shape codes of the aux codes (docs/aux-code.md).

One line a character of the pinyin dictionary: its component codes (first letters of the first
and the last part's readings; atomic characters: own reading + first stroke), its Wubi 86 full
codes and its first 8 strokes. Built only from tracked files, pinned by SHA-256 (INPUTS):

  data/uv_chars.tsv                    strokes, readings and splits (data/tools/build_uv_data.py)
  data/wubi86.dict.db.zip              Wubi 86 (rime-wubi86-jidian)
  data/pinyin.dict.db.zip              the character set, frequencies and common readings
  data/tools/aux_component_overrides.tsv  hand-made fixes

The build writes it into the build folder (data/CMakeLists.txt) for tests and tools; the column
file itself is not installed.

  python data/tools/build_aux_data.py --output build/auxcode/aux_chars.v1.tsv [--report r.json]
      [--packs build/auxcode]

--packs also splits it into the built-in scheme packs (F8 §2.5, flat names: components.scheme.json,
components.chars.tsv, components.LICENSE.txt, the same for wubi and strokes), which the installer
ships in data/auxcode (scripts/package.py, user decision 2026-12-08) and the IME reads
(AuxCodeTable::load_scheme).
"""

import argparse
import collections
import hashlib
import json
import os
from pathlib import Path
import re
import sqlite3
import sys
import tempfile

TOOLS = Path(__file__).resolve().parent
DATA = TOOLS.parent
sys.path.insert(0, str(TOOLS))
from build_uv_data import COMPONENT_NAMES, SOURCES, toneless  # noqa: E402
from dict_builder.source_archive import copy_database  # noqa: E402

# The data version (the N of aux_chars.v<N>.tsv and of the auxcode manifest) and the version of
# the rules below; raise DATA_VERSION whenever the output changes.
DATA_VERSION = 1
RULES_VERSION = 1

INPUTS = {
    "uv_chars.tsv": "9bf38bc85a28babaaa1052c121e16a21e090667091f556c8d797864f78d5290b",
    "wubi86.dict.db.zip": "6d5007f6f43f724e63b287b5cf6cfec8158b4969327af37f9a4d7d7132dca15c",
    "pinyin.dict.db.zip": "7ee978b1d839e9b26e08cce4af66d2b664c0df7706ca48288fa70aec0e204fc5",
    "aux_component_overrides.tsv": "b7499855db3c704a75260922d7e68a6354fc48e70a805201757b7e1b48067f0c",
}
DEFAULT_PATHS = {
    "uv_chars.tsv": DATA / "uv_chars.tsv",
    "wubi86.dict.db.zip": DATA / "wubi86.dict.db.zip",
    "pinyin.dict.db.zip": DATA / "pinyin.dict.db.zip",
    "aux_component_overrides.tsv": TOOLS / "aux_component_overrides.tsv",
}
WUBI_URL = "https://github.com/KyleBing/rime-wubi86-jidian"
PINYIN_DICTIONARY_URL = "https://github.com/iDvel/rime-ice"

# Names of parts that have no reading in uv_chars.tsv, for the aux codes only (U mode keeps
# COMPONENT_NAMES): the hooks and turns read as 乛 (zhé), 龹 is 卷字头.
AUX_COMPONENT_NAMES = {"㇆": "zhe", "㇉": "zhe", "𠃋": "zhe", "龹": "juan", "龴": "zhe"}

SCHEMES = ("components", "wubi", "strokes")
CODE_PATTERNS = {
    "components": re.compile(r"[a-z]{2}"),
    "wubi": re.compile(r"[a-y]{1,4}"),
    "strokes": re.compile(r"[hspnz]{1,8}"),
}
MAX_COMPONENT_CODES = 4
MAX_STROKES = 8
TOP = 3500
THRESHOLDS = {"components": 0.999, "wubi": 0.999, "strokes": 1.0}
PLACEHOLDER = "□"

UvEntry = collections.namedtuple("UvEntry", "strokes readings splits")


def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def check_inputs(paths, expected=INPUTS):
    for name, path in paths.items():
        actual = sha256_of(path)
        if actual != expected[name]:
            raise SystemExit(f"{path}: SHA-256 {actual}, expected {expected[name]} "
                             f"(update INPUTS in {Path(__file__).name} after reviewing the change)")


def dedupe(items):
    return list(dict.fromkeys(items))


def read_uv(path):
    """char -> UvEntry(stroke codes, toneless readings, splits) of uv_chars.tsv."""
    table = {}
    for line in Path(path).read_text(encoding="utf-8").split("\n"):
        if not line or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) < 6:
            raise ValueError(f"{path}: bad line {line!r}")
        table[fields[0]] = UvEntry(
            [s for s in fields[1].split(",") if s],
            [r for r in fields[3].split(",") if r],
            [split.split() for split in fields[5].split(";") if split.split()])
    return table


def read_wubi(path):
    """char -> Wubi codes, those that are a prefix of another code of the char left out."""
    found = collections.defaultdict(dict)
    with tempfile.TemporaryDirectory(prefix="aux_wubi_") as tmp:
        database = os.path.join(tmp, "wubi.dict.db")
        copy_database(str(path), database)
        connection = sqlite3.connect(database)
        try:
            for text, code, frequency in connection.execute(
                    "SELECT text, code, frequency FROM dict WHERE length(text) = 1"):
                if CODE_PATTERNS["wubi"].fullmatch(code):
                    found[text][code] = max(found[text].get(code, 0), frequency or 0)
        finally:
            connection.close()
    table = {}
    for char, codes in found.items():
        kept = [c for c in codes if not any(o != c and o.startswith(c) for o in codes)]
        table[char] = sorted(kept, key=lambda c: (-codes[c], c))
    return table


def read_dictionary(path, uv):
    """(char -> its common readings, most frequent first; char -> frequency) of the dictionary."""
    found = collections.defaultdict(dict)
    with tempfile.TemporaryDirectory(prefix="aux_pinyin_") as tmp:
        database = os.path.join(tmp, "pinyin.dict.db")
        copy_database(str(path), database)
        connection = sqlite3.connect(database)
        try:
            for text, code, frequency in connection.execute(
                    "SELECT text, code, frequency FROM dict WHERE length(text) = 1"):
                found[text][code] = max(found[text].get(code, 0), frequency or 0)
        finally:
            connection.close()
    readings, frequencies = {}, {}
    for char, codes in found.items():
        order = uv[char].readings if char in uv else []
        rank = lambda r: order.index(r) if r in order else len(order)
        readings[char] = sorted(codes, key=lambda r: (-codes[r], rank(r), r))
        frequencies[char] = max(codes.values())
    return readings, frequencies


def initials(readings):
    return dedupe(r[0] for r in readings if r and "a" <= r[0] <= "z")


def is_private_use(char):
    code = ord(char)
    return 0xE000 <= code <= 0xF8FF or code >= 0xF0000


def is_dropped(split):
    """A split with the placeholder □ or a private-use part says nothing reliable."""
    return any(part == PLACEHOLDER or any(is_private_use(c) for c in part) for part in split)


def is_single_stroke(part, uv):
    if len(part) == 1 and 0x31C0 <= ord(part) <= 0x31EF:
        return True
    strokes = uv[part].strokes if part in uv else []
    return bool(strokes) and all(len(s) == 1 for s in strokes)


def component_letters(part, uv):
    """First letters of all readings of a part: its U-mode name, its readings, the aux names,
    and when none of them exists, its first stroke."""
    names = [toneless(n) for n in COMPONENT_NAMES.get(part, "").split(",") if n]
    letters = initials(names + (uv[part].readings if part in uv else []))
    if not letters and part in AUX_COMPONENT_NAMES:
        letters = initials([AUX_COMPONENT_NAMES[part]])
    if not letters and part in uv:
        letters = dedupe(s[0] for s in uv[part].strokes if s)
    return letters


def char_readings(char, uv, common):
    """(reading, common) of a character: the dictionary's readings first (most frequent first),
    then the other readings of pinyin-data."""
    listed = list(common.get(char, []))
    rare = [r for r in (uv[char].readings if char in uv else []) if r not in listed]
    return [(r, True) for r in listed] + [(r, False) for r in rare]


def split_kind(char, uv):
    """("atomic", single_strokes) and the valid splits' (first letters, last letters)."""
    entry = uv.get(char)
    splits = entry.splits if entry else []
    single_strokes = False
    valid = []
    for split in splits:
        if is_dropped(split):
            continue
        if len(split) < 2:
            continue
        if all(is_single_stroke(part, uv) for part in split):
            single_strokes = True
            continue
        first, last = component_letters(split[0], uv), component_letters(split[-1], uv)
        if first and last:
            valid.append((first, last))
    atomic = single_strokes or not valid
    return atomic, single_strokes, valid


def component_codes(char, uv, common):
    """At most 4 two-letter codes: atomic codes of the common readings first, then the codes of
    the valid splits (first part x last part), then atomic codes of the rare readings."""
    atomic, _, valid = split_kind(char, uv)
    strokes = dedupe(s[0] for s in (uv[char].strokes if char in uv else []) if s)
    codes_common, codes_rare = [], []
    if atomic:
        for reading, is_common in char_readings(char, uv, common):
            if not reading or not "a" <= reading[0] <= "z":
                continue
            for stroke in strokes:
                (codes_common if is_common else codes_rare).append(reading[0] + stroke)
    codes_parts = [a + b for first, last in valid for a in first for b in last]
    return dedupe(codes_common + codes_parts + codes_rare)[:MAX_COMPONENT_CODES]


def stroke_codes(char, uv):
    return dedupe(s[:MAX_STROKES] for s in (uv[char].strokes if char in uv else []) if s)


def read_overrides(path):
    """[(char, scheme, add, code)] of an overrides file; ValueError on a bad line."""
    fixes = []
    text = Path(path).read_text(encoding="utf-8-sig")
    for number, line in enumerate(text.split("\n"), 1):
        line = line.rstrip("\r")
        if not line.strip() or line.startswith("#"):
            continue
        fields = line.split("\t")
        if len(fields) != 3 or len(fields[0]) != 1 or fields[1] not in SCHEMES or not fields[2]:
            raise ValueError(f"{path}:{number}: expected char<TAB>scheme<TAB>codes: {line!r}")
        for item in fields[2].split(","):
            add = not item.startswith("-")
            code = item[1:] if item[:1] in "+-" and item else item
            if not CODE_PATTERNS[fields[1]].fullmatch(code):
                raise ValueError(f"{path}:{number}: bad {fields[1]} code {item!r}")
            fixes.append((fields[0], fields[1], add, code))
    return fixes


def apply_overrides(table, fixes):
    for char, scheme, add, code in fixes:
        codes = table.setdefault(char, [[], [], []])[SCHEMES.index(scheme)]
        if add and code not in codes:
            codes.append(code)
        elif not add and code in codes:
            codes.remove(code)


def uniqueness(table, readings, top, scheme, length):
    """Share of the top characters' (char, reading) pairs that a code prefix of `length` letters
    tells apart from every other top character of the same reading."""
    index = SCHEMES.index(scheme)
    groups = collections.defaultdict(list)
    for char in top:
        for reading in readings.get(char, []):
            groups[reading].append(char)
    pairs = unique = 0
    for chars in groups.values():
        for char in chars:
            pairs += 1
            others = [code for other in chars if other != char
                      for code in table.get(other, [[], [], []])[index]]
            keys = {code[:length] for code in table.get(char, [[], [], []])[index]}
            if any(not any(o.startswith(key) for o in others) for key in keys):
                unique += 1
    return round(unique / pairs, 4) if pairs else 0.0


def build(paths, expected=INPUTS):
    """(file text, report) from the inputs; SystemExit when an input's SHA-256 differs."""
    check_inputs(paths, expected)
    uv = read_uv(paths["uv_chars.tsv"])
    wubi = read_wubi(paths["wubi86.dict.db.zip"])
    readings, frequencies = read_dictionary(paths["pinyin.dict.db.zip"], uv)

    table = {}
    for char in readings:
        table[char] = [component_codes(char, uv, readings), list(wubi.get(char, [])),
                       stroke_codes(char, uv)]
    apply_overrides(table, read_overrides(paths["aux_component_overrides.tsv"]))
    for char, (components, _, _) in table.items():
        if len(components) > MAX_COMPONENT_CODES:
            raise ValueError(f"{char}: more than {MAX_COMPONENT_CODES} component codes")

    lines = [
        f"# Zhiyi aux-code data (docs/aux-code.md), generated by data/tools/build_aux_data.py: "
        f"version={DATA_VERSION} rules={RULES_VERSION}",
        "# char<TAB>components<TAB>wubi<TAB>strokes",
        "# Splits: 漢語拆字字典 by 開放詞典網 (CC BY 3.0), " + SOURCES["chaizi-jt.txt"][0],
        "# Readings: pinyin-data (MIT), " + SOURCES["pinyin.txt"][0],
        "# Strokes: rime-stroke (LGPL-3.0), " + SOURCES["stroke.dict.yaml"][0],
        "# Wubi 86: rime-wubi86-jidian (Apache-2.0), " + WUBI_URL,
        "# Characters, frequencies and common readings: rime-ice (GPL-3.0), " + PINYIN_DICTIONARY_URL,
    ]
    lines += [f"# Input {name} sha256={expected[name]}" for name in INPUTS]
    rows = 0
    for char in sorted(table, key=ord):
        if not any(table[char]):
            continue
        lines.append("\t".join([char] + [",".join(codes) for codes in table[char]]))
        rows += 1
    text = "\n".join(lines) + "\n"

    top = sorted(frequencies, key=lambda c: (-frequencies[c], ord(c)))[:TOP]
    total = sum(frequencies[c] for c in top) or 1
    coverage, missing = {}, {}
    for index, scheme in enumerate(SCHEMES):
        missing[scheme] = [c for c in top if not table.get(c, [[], [], []])[index]]
        lost = sum(frequencies[c] for c in missing[scheme])
        coverage[scheme] = round(1 - lost / total, 6)
    report = {
        "version": DATA_VERSION,
        "rules": RULES_VERSION,
        "rows": rows,
        "bytes": len(text.encode("utf-8")),
        "top3500": {
            "weighted_coverage": coverage,
            "missing": missing,
            "atomic_by_single_strokes": [c for c in top if split_kind(c, uv)[1]],
        },
        "uniqueness": {
            "components": {str(n): uniqueness(table, readings, top, "components", n) for n in (1, 2)},
            "wubi": {str(n): uniqueness(table, readings, top, "wubi", n) for n in (1, 2, 3, 4)},
            "strokes": {str(n): uniqueness(table, readings, top, "strokes", n) for n in (2, 3, 4)},
        },
    }
    return text, report


# ---- The built-in scheme packs (F8 §2.5): one per column, flat names ----

SCHEMA_URL = ("https://raw.githubusercontent.com/dd1000001000/zhiyi_ime/main/"
              "data/schemes/spec/scheme.v1.json-schema.json")

# column, id, max_code_len, alphabet, manifest fields, the header labels of its sources
PACKS = [
    (1, "components", 2, "abcdefghijklmnopqrstuvwxyz", {
        "name": "部件首字母（同搜狗拆字辅助码）",
        "name_en": "Initials of the parts (as Sogou's split-character codes)",
        "short_name": "部件首字母", "short_name_en": "Parts",
        "license": "GPL-3.0-only AND CC-BY-3.0 AND MIT AND LGPL-3.0-only",
        "description": "首部件和末部件读音的首字母；独体字用读音首字母加第一笔。"
                       "数据来自漢語拆字字典（CC BY 3.0）和 pinyin-data（MIT）。",
        "description_en": "The initials of the readings of the first and the last part; a "
                          "single-part character takes its reading's initial and its first stroke.",
        "suggested_match": "last",
        "example": {"zh": "张 = gc（弓 + 长）", "en": "张 = gc (弓 + 长)"},
    }, ("Splits", "Readings", "Strokes", "Characters")),
    (2, "wubi", 4, "abcdefghijklmnopqrstuvwxy", {
        "name": "五笔 86（可只打前两码）",
        "name_en": "Wubi 86 (the first two keys are enough)",
        "short_name": "五笔", "short_name_en": "Wubi",
        "license": "GPL-3.0-only AND Apache-2.0",
        "description": "五笔 86 全码，打前几码也能命中。数据来自 rime-wubi86-jidian（Apache-2.0）。",
        "description_en": "Wubi 86 full codes; the first keys of a code match too.",
        "example": {"zh": "张 = xt（xtay）", "en": "张 = xt (xtay)"},
    }, ("Wubi 86", "Characters")),
    (3, "strokes", 8, "hspnz", {
        "name": "笔画（hspnz）",
        "name_en": "Strokes (hspnz)",
        "short_name": "笔画", "short_name_en": "Strokes",
        "license": "GPL-3.0-only AND LGPL-3.0-only",
        "description": "前 8 笔：h 横 s 竖 p 撇 n 点 z 折。数据来自 rime-stroke（LGPL-3.0）。",
        "description_en": "The first 8 strokes: h horizontal, s vertical, p left-falling, n dot, z turning.",
        "example": {"zh": "张 = zhz（折 横 折）", "en": "张 = zhz (turning, horizontal, turning)"},
    }, ("Strokes", "Characters")),
]


def split_packs(text, version):
    """{file name: bytes} of the built-in packs (<id>.scheme.json, <id>.chars.tsv, <id>.LICENSE.txt)
    from the text of aux_chars.v<version>.tsv. ValueError for a code the scheme cannot have."""
    lines = text.split("\n")
    sources = {}
    for line in lines:
        if not line.startswith("#"):
            continue
        body = line[1:].strip()
        if ":" in body and not body.startswith(("Zhiyi", "char")):
            sources.setdefault(body.split(":", 1)[0].split(",")[0], []).append(body)
    rows = [line.split("\t") for line in lines if line and not line.startswith("#")]
    files = {}
    for column, scheme_id, max_len, alphabet, fields, labels in PACKS:
        out_rows = []
        for row in rows:
            codes = row[column] if column < len(row) else ""
            if not codes:
                continue
            for code in codes.split(","):
                if not code or len(code) > max_len or not set(code) <= set(alphabet):
                    raise ValueError(f"{scheme_id}: {row[0]}: code {code!r} is not 1-{max_len} of {alphabet}")
            out_rows.append(f"{row[0]}\t{codes}")
        header = [f"# 知意辅码方案 {scheme_id}，数据第 {version} 版，由 data/tools/build_aux_data.py --packs "
                  f"从 aux_chars.v{version}.tsv 拆出。", "# 字<TAB>码1,码2"]
        header += ["# " + body for label in labels for body in sources.get(label, [])]
        data = ("\n".join(header + out_rows) + "\n").encode("utf-8")
        manifest = {
            "$schema": SCHEMA_URL,
            "schema_version": 1,
            "kind": "aux_code",
            "id": scheme_id,
            "name": fields["name"],
            "name_en": fields["name_en"],
            "short_name": fields["short_name"],
            "short_name_en": fields["short_name_en"],
            "version": str(version),
            "author": "知意输入法",
            "license": fields["license"],
            "source_url": "https://github.com/dd1000001000/zhiyi_ime",
            "description": fields["description"],
            "description_en": fields["description_en"],
            "aux_code": {
                "alphabet": alphabet,
                "max_code_len": max_len,
                "data": "chars.tsv",
                "data_sha256": hashlib.sha256(data).hexdigest(),
                "match": "prefix",
            },
        }
        for key in ("suggested_match", "example"):
            if key in fields:
                manifest["aux_code"][key] = fields[key]
        notice = [f"知意辅码方案 {scheme_id}（{fields['name']}）的数据来源和许可证",
                  f"Sources and licenses of the Zhiyi aux-code scheme {scheme_id}", "",
                  f"SPDX: {fields['license']}", ""]
        notice += [body for label in labels for body in sources.get(label, [])]
        notice += ["", "The scheme manifest and the generator (data/tools/build_aux_data.py) are part of "
                   "Zhiyi IME, GPL-3.0-only. Full license texts: THIRD_PARTY_NOTICES.txt."]
        files[f"{scheme_id}.scheme.json"] = (json.dumps(manifest, ensure_ascii=False, indent=2) + "\n").encode("utf-8")
        files[f"{scheme_id}.chars.tsv"] = data
        files[f"{scheme_id}.LICENSE.txt"] = ("\n".join(notice) + "\n").encode("utf-8")
    return files


def write_packs(text, version, folder):
    """Writes split_packs() into `folder` (each file replaced whole); the names written."""
    folder = Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    files = split_packs(text, version)
    for name, data in files.items():
        temporary = folder / (name + ".tmp")
        temporary.write_bytes(data)
        os.replace(temporary, folder / name)
    return sorted(files)


def output_name(version=DATA_VERSION):
    return f"aux_chars.v{version}.tsv"


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--output", required=True, help=f"the output file, named {output_name()}")
    parser.add_argument("--report", help="write the coverage and uniqueness report (JSON) here")
    parser.add_argument("--uv", help="uv_chars.tsv (default: data/uv_chars.tsv)")
    parser.add_argument("--wubi", help="wubi86.dict.db.zip (default: data/)")
    parser.add_argument("--pinyin", help="pinyin.dict.db.zip (default: data/)")
    parser.add_argument("--overrides", help="aux_component_overrides.tsv (default: data/tools/)")
    parser.add_argument("--packs", help="also write the built-in scheme packs (F8: <id>.scheme.json, "
                        "<id>.chars.tsv, <id>.LICENSE.txt) into this folder")
    args = parser.parse_args()
    # The review lists hold rare characters a GBK console cannot print.
    sys.stdout.reconfigure(encoding="utf-8", errors="backslashreplace")

    output = Path(args.output)
    if output.name != output_name():
        raise SystemExit(f"{output}: the output must be named {output_name()} (DATA_VERSION)")
    paths = dict(DEFAULT_PATHS)
    for name, value in (("uv_chars.tsv", args.uv), ("wubi86.dict.db.zip", args.wubi),
                        ("pinyin.dict.db.zip", args.pinyin),
                        ("aux_component_overrides.tsv", args.overrides)):
        if value:
            paths[name] = Path(value)
    text, report = build(paths)

    top = report["top3500"]
    print(f"{output.name}: {report['rows']} characters, {report['bytes']} bytes")
    for scheme in SCHEMES:
        listed = "".join(top["missing"][scheme])
        print(f"  top {TOP} {scheme}: weighted coverage {top['weighted_coverage'][scheme]:.4%}, "
              f"{len(top['missing'][scheme])} without a code{': ' + listed if listed else ''}")
    print(f"  top {TOP} atomic by single-stroke splits ({len(top['atomic_by_single_strokes'])}, "
          f"review): {''.join(top['atomic_by_single_strokes'])}")
    for scheme, values in report["uniqueness"].items():
        print(f"  unique within a syllable, {scheme}: " +
              ", ".join(f"{n} letters {v:.1%}" for n, v in values.items()))
    failed = [s for s in SCHEMES if top["weighted_coverage"][s] < THRESHOLDS[s]]
    if failed:
        raise SystemExit(f"coverage below the threshold: {', '.join(failed)}")

    output.parent.mkdir(parents=True, exist_ok=True)
    temporary = output.with_name(output.name + ".tmp")
    temporary.write_bytes(text.encode("utf-8"))
    os.replace(temporary, output)
    if args.packs:
        for name in write_packs(text, DATA_VERSION, args.packs):
            print(f"  pack file {name}")
    if args.report:
        Path(args.report).write_text(json.dumps(report, ensure_ascii=False, indent=1) + "\n",
                                     encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
