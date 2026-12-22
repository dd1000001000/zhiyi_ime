"""Write a shape table (issue #76): <id>.dict.bin, <id>.dict.idx (prefix index v2) and <id>.json.

dev/design/issue62/phase1/impl_shape.md §2.2:
  - dict.bin: CXDIC v2 as runtime_dictionary.py writes it (the code in the syllable_ids field, as Wubi
    86), entries sorted by code, then weight (high first), then file order.
  - dict.idx: the Wubi prefix index with version 2. Same 48-byte header and magic; max_code_length
    1-6; the last header field (reserved in v1) is the offset of a 32-byte alphabet right after the
    header (up to 31 printable ASCII code keys, NUL padded), so the keys start at 80. A code packs as
    5 bits per key, the key's place in the alphabet + 1 (0 = no key), first key highest; keys sorted
    by that number. Every prefix of every code has a key; its postings are all the entries whose code
    starts with it: shorter codes first (short_code_first), then weight (high first), then the order
    in the source files.
  - <id>.json: the table's properties for the engine and the settings (alphabet, max_code_length,
    keynames, selkey, entries, options_from_file, encoder rules for 造词).
Version 3 (more than 31 code keys) is written for imported tables only, by the C++ compiler
(engine/src/wubi_prefix_index_format.h).

Entries come in file order as (code, text, weight); same code and text twice keep one entry with the
higher weight at the first place.
"""

from __future__ import annotations

import json
import os
import struct
from typing import Dict, Iterable, List, Sequence, Tuple

from .runtime_dictionary import ENTRY_FORMAT as DICT_ENTRY_FORMAT
from .runtime_dictionary import HEADER_FORMAT as DICT_HEADER_FORMAT
from .runtime_dictionary import HEADER_SIZE as DICT_HEADER_SIZE
from .runtime_dictionary import ENTRY_SIZE as DICT_ENTRY_SIZE
from .runtime_dictionary import MAGIC as DICT_MAGIC
from .runtime_dictionary import VERSION as DICT_VERSION
from .wubi_prefix_index import HEADER_FORMAT, HEADER_SIZE, KEY_FORMAT, KEY_SIZE, MAGIC

VERSION = 2
MAX_CODE_LENGTH = 6
ALPHABET_SIZE = 32  # up to 31 keys: packed value 0 means "no key"
MAX_TEXT_BYTES = 64
COMPILER_VERSION = 1

Entry = Tuple[str, str, int]  # (code, text, weight)


def check_alphabet(alphabet: str) -> None:
    if not 1 <= len(alphabet) < ALPHABET_SIZE or len(set(alphabet)) != len(alphabet):
        raise ValueError(f"alphabet must have 1-{ALPHABET_SIZE - 1} different keys: {alphabet!r}")
    if any(not ("!" <= key <= "~") for key in alphabet):
        raise ValueError(f"alphabet keys must be printable ASCII: {alphabet!r}")


def pack_code(code: str, alphabet: str) -> int:
    if not 1 <= len(code) <= MAX_CODE_LENGTH:
        raise ValueError(f"invalid code length: {code!r}")
    packed = 0
    for key in code:
        place = alphabet.find(key)
        if place < 0:
            raise ValueError(f"code key {key!r} is not in the alphabet: {code!r}")
        packed = (packed << 5) | (place + 1)
    return packed


def merge_duplicates(entries: Iterable[Entry]) -> List[Entry]:
    """One entry per (code, text): the first place, the highest weight."""
    merged: Dict[Tuple[str, str], int] = {}
    order: List[Tuple[str, str]] = []
    for code, text, weight in entries:
        key = (code, text)
        if key not in merged:
            merged[key] = weight
            order.append(key)
        elif weight > merged[key]:
            merged[key] = weight
    return [(code, text, merged[(code, text)]) for code, text in order]


def _write_dictionary(path: str, entries: Sequence[Entry], order: Sequence[int]) -> None:
    """CXDIC v2 (runtime_dictionary.py's layout): entries in `order`, strings interned."""
    string_data = bytearray()
    offsets: Dict[bytes, int] = {}

    def intern(value: str) -> Tuple[int, int]:
        encoded = value.encode("utf-8")
        if encoded not in offsets:
            offsets[encoded] = len(string_data)
            string_data.extend(encoded)
        return offsets[encoded], len(encoded)

    records = []
    for index in order:
        code, text, weight = entries[index]
        code_offset, code_length = intern(code)
        text_offset, text_length = intern(text)
        records.append((code_offset, text_offset, code_length, text_length, weight))

    entries_offset = DICT_HEADER_SIZE
    strings_offset = entries_offset + len(records) * DICT_ENTRY_SIZE
    with open(path + ".tmp", "wb") as output:
        output.write(struct.pack(DICT_HEADER_FORMAT, DICT_MAGIC, DICT_VERSION, len(records),
                                 len(string_data), entries_offset, strings_offset))
        for record in records:
            output.write(struct.pack(DICT_ENTRY_FORMAT, *record))
        output.write(string_data)
    os.replace(path + ".tmp", path)


def _write_index(path: str, entries: Sequence[Entry], order: Sequence[int], alphabet: str,
                 max_code_length: int, short_code_first: bool) -> Tuple[int, int]:
    dict_place = {entry_index: place for place, entry_index in enumerate(order)}
    prefixes: Dict[str, List[int]] = {}
    for entry_index, (code, _, _) in enumerate(entries):
        for length in range(1, len(code) + 1):
            prefixes.setdefault(code[:length], []).append(entry_index)

    def rank(entry_index: int):
        code, _, weight = entries[entry_index]
        return (len(code) if short_code_first else 0, -weight, entry_index)

    keys = []
    postings: List[int] = []
    for prefix in sorted(prefixes, key=lambda prefix: pack_code(prefix, alphabet)):
        ranked = sorted(prefixes[prefix], key=rank)
        keys.append((pack_code(prefix, alphabet), len(postings), len(ranked)))
        postings.extend(dict_place[entry_index] for entry_index in ranked)

    alphabet_offset = HEADER_SIZE
    keys_offset = alphabet_offset + ALPHABET_SIZE
    postings_offset = keys_offset + len(keys) * KEY_SIZE
    file_size = postings_offset + len(postings) * 4
    header = struct.pack(HEADER_FORMAT, MAGIC, VERSION, HEADER_SIZE, file_size, len(entries), len(keys),
                         len(postings), keys_offset, postings_offset, max_code_length, alphabet_offset)
    with open(path + ".tmp", "wb") as output:
        output.write(header)
        output.write(alphabet.encode("ascii").ljust(ALPHABET_SIZE, b"\0"))
        for key in keys:
            output.write(struct.pack(KEY_FORMAT, *key))
        if postings:
            output.write(struct.pack(f"<{len(postings)}I", *postings))
    os.replace(path + ".tmp", path)
    return len(keys), len(postings)


def write_table(
    output_prefix: str,
    entries: Iterable[Entry],
    alphabet: str,
    meta: dict,
    short_code_first: bool = True,
) -> dict:
    """Write <prefix>.dict.bin, <prefix>.dict.idx and <prefix>.json (last, when the other two are
    complete). meta: the table's own fields (id, name, lang, format, keynames, selkey,
    options_from_file, encoder, source_sha256, ...); entries, alphabet, max_code_length and
    compiler_version are filled in here. Returns the metadata written."""
    check_alphabet(alphabet)
    entries = merge_duplicates(entries)
    if not entries:
        raise ValueError("the table has no entries")
    for code, text, _ in entries:
        pack_code(code, alphabet)
        if not text or len(text.encode("utf-8")) > MAX_TEXT_BYTES:
            raise ValueError(f"bad text for code {code!r}: {text!r}")
    max_code_length = max(len(code) for code, _, _ in entries)
    order = sorted(range(len(entries)),
                   key=lambda i: (entries[i][0].encode("ascii"), -entries[i][2], i))

    _write_dictionary(output_prefix + ".dict.bin", entries, order)
    key_count, posting_count = _write_index(output_prefix + ".dict.idx", entries, order, alphabet,
                                            max_code_length, short_code_first)
    written = dict(meta)
    written.update({
        "alphabet": alphabet,
        "max_code_length": max_code_length,
        "entries": len(entries),
        "short_code_first": short_code_first,
        "compiler_version": COMPILER_VERSION,
    })
    with open(output_prefix + ".json.tmp", "w", encoding="utf-8", newline="\n") as output:
        json.dump(written, output, ensure_ascii=False, indent=2, sort_keys=True)
        output.write("\n")
    os.replace(output_prefix + ".json.tmp", output_prefix + ".json")
    print(f"  {os.path.basename(output_prefix)}: {len(entries)} entries, {key_count} prefixes, "
          f"{posting_count} postings, longest code {max_code_length}")
    return written


def read_index(path: str) -> Tuple[dict, str, List[Tuple[int, int, int]], List[int]]:
    """(header fields, alphabet, keys, postings) of a v2 index (tests and checks)."""
    with open(path, "rb") as source:
        data = source.read()
    names = ("magic", "version", "header_size", "file_size", "dict_entry_count", "key_count",
             "posting_count", "keys_offset", "postings_offset", "max_code_length", "alphabet_offset")
    header = dict(zip(names, struct.unpack_from(HEADER_FORMAT, data, 0)))
    if header["magic"] != MAGIC or header["version"] != VERSION or header["file_size"] != len(data):
        raise ValueError(f"{path}: not a v2 prefix index")
    start = header["alphabet_offset"]
    alphabet = data[start:start + ALPHABET_SIZE].rstrip(b"\0").decode("ascii")
    keys = [struct.unpack_from(KEY_FORMAT, data, header["keys_offset"] + i * KEY_SIZE)
            for i in range(header["key_count"])]
    postings = list(struct.unpack_from(f"<{header['posting_count']}I", data, header["postings_offset"]))
    return header, alphabet, keys, postings


def read_dictionary(path: str) -> List[Tuple[str, str, int]]:
    """(code, text, weight) of a CXDIC v2 file in file order (tests and checks)."""
    with open(path, "rb") as source:
        data = source.read()
    _, _, count, _, entries_offset, strings_offset = struct.unpack_from(DICT_HEADER_FORMAT, data, 0)
    rows = []
    for i in range(count):
        code_offset, text_offset, code_length, text_length, weight = struct.unpack_from(
            DICT_ENTRY_FORMAT, data, entries_offset + i * DICT_ENTRY_SIZE)
        code = data[strings_offset + code_offset:strings_offset + code_offset + code_length]
        text = data[strings_offset + text_offset:strings_offset + text_offset + text_length]
        rows.append((code.decode("ascii"), text.decode("utf-8"), weight))
    return rows


def lookup(prefix_path: str, prefix: str) -> List[Tuple[str, str, int]]:
    """The ranked entries of one prefix, as the engine reads them (tests and checks)."""
    _, alphabet, keys, postings = read_index(prefix_path + ".dict.idx")
    rows = read_dictionary(prefix_path + ".dict.bin")
    wanted = pack_code(prefix, alphabet)
    for packed, offset, count in keys:
        if packed == wanted:
            return [rows[i] for i in postings[offset:offset + count]]
    return []

