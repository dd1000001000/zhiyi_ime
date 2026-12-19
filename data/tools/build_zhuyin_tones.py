#!/usr/bin/env python3
"""Build the Zhuyin tone table, data/zhuyin-tones.bin (issue #62 Z2), from libchewing-data's tsi.csv.

Zhuyin may be typed with tones (ㄐㄧㄣ 1, ㄊㄧㄢ 1); the engine turns the syllables into toneless pinyin
for the Traditional pinyin dictionary and keeps only the candidates whose characters read with the
typed tone (dev/design/issue62/phase1/impl_zhuyin_jyutping.md §2.1). This table says, for each
character and toneless pinyin syllable, which tones the character has there: every reading of tsi.csv,
of single characters and of the characters in words (子 in 一下子 is neutral, 輕聲).

tsi.csv is in Taiwan forms; the Traditional dictionary keeps OpenCC's standard forms (裏, 着), so a
character is listed under both forms (its tsi.csv form and the standard one of the word it is in).

tsi.csv is pinned (CHEWING_COMMIT and SHA-256 in build_hant_pinyin_dictionary.py, the same download
folder). The table is a derived data file of tsi.csv, LGPL-2.1-or-later (THIRD_PARTY_NOTICES.txt).

File format (little-endian), read by the engine (Z4):
  header   8s magic "ZYTONES\\0", u32 version 1, u32 syllable_count, u32 syllable_bytes, u32 entry_count
  syllables  syllable_bytes bytes: the toneless pinyin syllables, NUL-terminated, sorted; id = position
  entries    entry_count x {u32 code point, u16 syllable id, u8 tones, u8 0}, sorted by code point
             then syllable id; tones: bit t-1 for tone t (1-4, 5 = neutral)

  python data/tools/build_zhuyin_tones.py          # -> data/zhuyin-tones.bin (sources in tools-cache/hant-sources)
  python data/tools/check_hant_dictionary.py       # also checks the table covers the dictionary
"""

from __future__ import annotations

import argparse
import os
import struct
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from build_hant_pinyin_dictionary import DEFAULT_SOURCES, HAN, fetch_sources, sha256_file  # noqa: E402
from dict_builder.opencc_tables import TaiwanNormalizer  # noqa: E402
from dict_builder.zhuyin_pinyin import to_pinyin_tone  # noqa: E402

DEFAULT_OUTPUT = ROOT / "data" / "zhuyin-tones.bin"
MAGIC = b"ZYTONES\0"
VERSION = 1
HEADER = struct.Struct("<8sIIII")
ENTRY = struct.Struct("<IHBB")


def read_tsi_tones(path, normalize=None) -> dict[tuple[str, str], int]:
    """{(character, toneless syllable): tone bits} of every reading in tsi.csv ("詞,頻率,ㄓㄨˋ ㄧㄣ").
    With `normalize` (Taiwan -> standard forms) each character is also listed in its standard form."""
    tones = defaultdict(int)
    with open(path, encoding="utf-8") as stream:
        for line in stream:
            if line.startswith("#"):
                continue
            fields = line.rstrip("\n").split(",")
            if len(fields) < 3 or not HAN.match(fields[0]):
                continue
            readings = [to_pinyin_tone(part) for part in fields[2].split()]
            if len(readings) != len(fields[0]) or None in readings:
                continue
            forms = [fields[0]]
            if normalize is not None:
                standard = normalize(fields[0])
                if len(standard) == len(fields[0]) and standard != fields[0]:
                    forms.append(standard)
            for text in forms:
                for character, (syllable, tone) in zip(text, readings):
                    tones[character, syllable] |= 1 << (tone - 1)
    return dict(tones)


def encode(tones: dict[tuple[str, str], int]) -> bytes:
    syllables = sorted({syllable for _, syllable in tones})
    ids = {syllable: i for i, syllable in enumerate(syllables)}
    if len(syllables) > 0xFFFF:
        raise ValueError("too many syllables for a u16 id")
    names = b"".join(s.encode("ascii") + b"\0" for s in syllables)
    entries = sorted((ord(character), ids[syllable], bits) for (character, syllable), bits in tones.items())
    body = b"".join(ENTRY.pack(code_point, syllable_id, bits, 0) for code_point, syllable_id, bits in entries)
    return HEADER.pack(MAGIC, VERSION, len(syllables), len(names), len(entries)) + names + body


def decode(data: bytes) -> dict[tuple[str, str], int]:
    """encode's bytes back as {(character, syllable): tone bits}; ValueError when malformed."""
    if len(data) < HEADER.size:
        raise ValueError("zhuyin-tones.bin: too short")
    magic, version, syllable_count, syllable_bytes, entry_count = HEADER.unpack_from(data)
    if magic != MAGIC or version != VERSION:
        raise ValueError("zhuyin-tones.bin: not a version 1 tone table")
    if len(data) != HEADER.size + syllable_bytes + entry_count * ENTRY.size:
        raise ValueError("zhuyin-tones.bin: size does not match its header")
    names = data[HEADER.size:HEADER.size + syllable_bytes].split(b"\0")
    if len(names) != syllable_count + 1 or names[-1] != b"":
        raise ValueError("zhuyin-tones.bin: syllable table does not match its count")
    syllables = [name.decode("ascii") for name in names[:-1]]
    tones = {}
    previous = None
    for i in range(entry_count):
        code_point, syllable_id, bits, reserved = ENTRY.unpack_from(data, HEADER.size + syllable_bytes + i * ENTRY.size)
        if syllable_id >= syllable_count or not 0 < bits < 32 or reserved:
            raise ValueError(f"zhuyin-tones.bin: bad entry {i}")
        if previous is not None and (code_point, syllable_id) <= previous:
            raise ValueError("zhuyin-tones.bin: entries not sorted")
        previous = (code_point, syllable_id)
        tones[chr(code_point), syllables[syllable_id]] = bits
    return tones


def build(sources: Path, output: Path) -> dict:
    tones = read_tsi_tones(sources / "tsi.csv", TaiwanNormalizer(sources))
    data = encode(tones)
    output.parent.mkdir(parents=True, exist_ok=True)
    tmp = str(output) + ".tmp"
    with open(tmp, "wb") as stream:
        stream.write(data)
    os.replace(tmp, output)
    return {"entries": len(tones), "characters": len({c for c, _ in tones}),
            "syllables": len({s for _, s in tones}), "bytes": len(data)}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--sources", type=Path, default=DEFAULT_SOURCES,
                        help="download folder of the pinned tsi.csv and OpenCC tables (build_hant_pinyin_dictionary.py)")
    parser.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    args = parser.parse_args()
    fetch_sources(args.sources)
    for key, value in build(args.sources, args.output).items():
        print(f"{key}: {value}")
    print(f"{args.output}: sha256 {sha256_file(args.output)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
