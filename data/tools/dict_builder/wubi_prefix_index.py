#!/usr/bin/env python3
"""Build complete ranked prefix postings for a Wubi runtime dictionary.

The format (engine/src/wubi_prefix_index_format.h): a code packs as 5 bits per code key, a key's value
= its place in the alphabet + 1, first key highest. With the default alphabet (a-z) and longest code
(4) the index is version 1, byte for byte as before (wubi86.dict.idx). Any other alphabet or length
writes version 2: max_code_length 1-6, and the last header field (0 in v1) is the offset of a
32-byte alphabet right after the header (1-31 different printable ASCII keys, NUL padded).
"""

from __future__ import annotations

import json
import os
import struct
from typing import Dict, List, Optional, Set

from .runtime_dictionary import ENTRY_FORMAT as DICT_ENTRY_FORMAT
from .runtime_dictionary import ENTRY_SIZE as DICT_ENTRY_SIZE
from .runtime_dictionary import HEADER_FORMAT as DICT_HEADER_FORMAT
from .runtime_dictionary import HEADER_SIZE as DICT_HEADER_SIZE
from .runtime_dictionary import MAGIC as DICT_MAGIC
from .wubi_ranking import (
    RankingAudit,
    apply_ranking_overrides,
    audit_ranking_change,
    dictionary_fingerprint,
    frequency_fingerprint,
    load_general_frequencies,
    load_ranking_overrides,
    ranking_overrides_fingerprint,
    ranking_rules,
    ranking_fingerprint,
    rerank_visible_candidates,
    unique_source_ranking,
    validate_ranking_override_coverage,
)


MAGIC = b"CXWIDX\x01\x00"
VERSION = 1
MAX_CODE_LENGTH = 4
DEFAULT_ALPHABET = "abcdefghijklmnopqrstuvwxyz"
VERSION_2 = 2
MAX_CODE_LENGTH_V2 = 6
ALPHABET_SIZE = 32  # up to 31 keys: packed value 0 means "no key"
HEADER_FORMAT = "<8s10I"
HEADER_SIZE = struct.calcsize(HEADER_FORMAT)
KEY_FORMAT = "<III"
KEY_SIZE = struct.calcsize(KEY_FORMAT)


def check_alphabet(alphabet: str, max_code_length: int) -> None:
    if not 1 <= len(alphabet) < ALPHABET_SIZE or len(set(alphabet)) != len(alphabet):
        raise ValueError(f"alphabet must have 1-{ALPHABET_SIZE - 1} different keys: {alphabet!r}")
    if any(not ("!" <= key <= "~") for key in alphabet):
        raise ValueError(f"alphabet keys must be printable ASCII: {alphabet!r}")
    if not 1 <= max_code_length <= MAX_CODE_LENGTH_V2:
        raise ValueError(f"max_code_length must be 1-{MAX_CODE_LENGTH_V2}: {max_code_length}")


def pack_code(code: bytes, alphabet: str = DEFAULT_ALPHABET,
              max_code_length: int = MAX_CODE_LENGTH) -> int:
    if not code or len(code) > max_code_length:
        raise ValueError(f"invalid Wubi code length: {code!r}")

    packed = 0
    for character in code:
        place = alphabet.find(chr(character))
        if place < 0:
            raise ValueError(f"invalid Wubi code: {code!r}")
        packed = (packed << 5) | (place + 1)
    return packed


def _read_dictionary(path: str):
    with open(path, "rb") as source:
        data = source.read()
    if len(data) < DICT_HEADER_SIZE:
        raise ValueError("Wubi dictionary is too small")

    magic, version, entry_count, string_size, entries_offset, strings_offset = (
        struct.unpack_from(DICT_HEADER_FORMAT, data, 0)
    )
    entries_size = entry_count * DICT_ENTRY_SIZE
    if (
        magic != DICT_MAGIC
        or version != 2
        or entries_offset != DICT_HEADER_SIZE
        or strings_offset != entries_offset + entries_size
        or strings_offset + string_size != len(data)
    ):
        raise ValueError("Wubi dictionary has an unsupported layout")

    entries = []
    for entry_index in range(entry_count):
        entry_offset = entries_offset + entry_index * DICT_ENTRY_SIZE
        code_offset, text_offset, code_length, text_length, frequency = struct.unpack_from(
            DICT_ENTRY_FORMAT, data, entry_offset
        )
        if (
            code_offset > string_size
            or code_length > string_size - code_offset
            or text_offset > string_size
            or text_length > string_size - text_offset
        ):
            raise ValueError(f"Wubi dictionary entry {entry_index} exceeds string data")

        code = data[strings_offset + code_offset:strings_offset + code_offset + code_length]
        text = data[strings_offset + text_offset:strings_offset + text_offset + text_length]
        entries.append((code, text, frequency))
    return entries


def _load_baseline(path: Optional[str]) -> Optional[dict]:
    if path is None:
        return None
    with open(path, "r", encoding="utf-8") as source:
        baseline = json.load(source)
    if baseline.get("schema") != 3:
        raise ValueError(f"unsupported Wubi ranking baseline: {path}")
    return baseline


def _validate_baseline(
    baseline: Optional[dict],
    entries,
    general_frequencies,
    source_records,
    ranked_records,
    audit: RankingAudit,
    overrides,
) -> None:
    if baseline is None:
        return
    if baseline.get("rules") != ranking_rules():
        raise ValueError(
            "Wubi ranking baseline rule mismatch: "
            f"expected {baseline.get('rules')}, got {ranking_rules()}"
        )
    expected = baseline["fingerprints"]
    actual = {
        "dictionary": dictionary_fingerprint(entries),
        "general_frequency": frequency_fingerprint(general_frequencies),
        "ranking_overrides": ranking_overrides_fingerprint(overrides),
        "source_ranking": ranking_fingerprint(source_records),
        "ranked": ranking_fingerprint(ranked_records),
    }
    for name, value in actual.items():
        if expected.get(name) != value:
            raise ValueError(
                "Wubi ranking baseline mismatch for "
                f"{name}: expected {expected.get(name)}, got {value}"
            )
    expected_audit = baseline["audit"]
    actual_audit = {
        name: getattr(audit, name)
        for name in expected_audit
    }
    if actual_audit != expected_audit:
        raise ValueError(
            "Wubi ranking baseline audit mismatch: "
            f"expected {expected_audit}, got {actual_audit}"
        )


def build(
    dict_path: str,
    output_path: str,
    ranking_source_path: str,
    baseline_path: Optional[str] = None,
    overrides_path: Optional[str] = None,
    audit_report_only: bool = False,
    alphabet: str = DEFAULT_ALPHABET,
    max_code_length: int = MAX_CODE_LENGTH,
) -> int:
    """Build complete ranked postings for every reachable dictionary prefix.

    audit_report_only prints the ranking audit's findings instead of failing: for a table with no
    reviewed source order (the derived Traditional table, data/tools/build_hant_wubi.py).
    alphabet / max_code_length: the code keys and the longest code; the defaults write version 1
    (Wubi 86), anything else version 2. Codes outside them are skipped as unreachable."""
    check_alphabet(alphabet, max_code_length)
    version = (VERSION if (alphabet, max_code_length) == (DEFAULT_ALPHABET, MAX_CODE_LENGTH)
               else VERSION_2)

    def pack(code: bytes) -> int:
        return pack_code(code, alphabet, max_code_length)

    entries = _read_dictionary(dict_path)
    general_frequencies = load_general_frequencies(
        ranking_source_path, {text for _, text, _ in entries}
    )
    baseline = _load_baseline(baseline_path)
    overrides = load_ranking_overrides(overrides_path)
    prefixes: Dict[bytes, List[int]] = {}
    skipped_codes = 0
    for entry_index, (code, _, _) in enumerate(entries):
        try:
            pack(code)
        except ValueError:
            skipped_codes += 1
            continue
        for prefix_length in range(1, len(code) + 1):
            prefixes.setdefault(code[:prefix_length], []).append(entry_index)

    key_records = []
    postings = []
    source_records = []
    ranked_records = []
    audit = RankingAudit()
    applied_override_prefixes: Set[bytes] = set()
    for prefix in sorted(prefixes, key=pack):
        source_ranking = unique_source_ranking(
            prefixes[prefix], entries, len(prefix)
        )
        ranked_without_overrides = rerank_visible_candidates(
            source_ranking, entries, len(prefix), general_frequencies
        )
        ranked, ranking_override_applied = apply_ranking_overrides(
            prefix, ranked_without_overrides, entries, overrides
        )
        if ranking_override_applied:
            applied_override_prefixes.add(prefix)
        audit_ranking_change(
            source_ranking,
            ranked,
            entries,
            len(prefix),
            general_frequencies,
            audit,
            ranking_override_applied,
        )
        source_records.append((prefix, source_ranking))
        ranked_records.append((prefix, ranked))

        key_records.append((pack(prefix), len(postings), len(ranked)))
        postings.extend(ranked)

    validate_ranking_override_coverage(overrides, applied_override_prefixes)
    try:
        audit.validate()
    except ValueError as error:
        if not audit_report_only:
            raise
        print(f"  {error} (reported only)")
    _validate_baseline(
        baseline,
        entries,
        general_frequencies,
        source_records,
        ranked_records,
        audit,
        overrides,
    )

    alphabet_offset = HEADER_SIZE if version == VERSION_2 else 0
    keys_offset = HEADER_SIZE + (ALPHABET_SIZE if version == VERSION_2 else 0)
    postings_offset = keys_offset + len(key_records) * KEY_SIZE
    file_size = postings_offset + len(postings) * 4
    header = struct.pack(
        HEADER_FORMAT,
        MAGIC,
        version,
        HEADER_SIZE,
        file_size,
        len(entries),
        len(key_records),
        len(postings),
        keys_offset,
        postings_offset,
        max_code_length,
        alphabet_offset,
    )

    temporary_path = output_path + ".tmp"
    with open(temporary_path, "wb") as output:
        output.write(header)
        if version == VERSION_2:
            output.write(alphabet.encode("ascii").ljust(ALPHABET_SIZE, b"\0"))
        for record in key_records:
            output.write(struct.pack(KEY_FORMAT, *record))
        if postings:
            output.write(struct.pack(f"<{len(postings)}I", *postings))
    os.replace(temporary_path, output_path)

    size_mb = os.path.getsize(output_path) / (1024 * 1024)
    print(
        f"  wubi dict.idx: {len(key_records)} prefixes, {len(postings)} postings, "
        f"{size_mb:.1f} MB, skipped {skipped_codes} unreachable codes"
    )
    print(
        "  ranking audit: "
        f"prefixes={audit.prefix_count}, "
        f"short changes={audit.short_prefix_changes}, "
        f"short symbol repairs={audit.short_symbol_repairs}, "
        f"visible set changes={audit.visible_set_changes}, "
        f"unsafe top changes={audit.unsafe_top_changes}, "
        f"three-code top changes={audit.three_code_top_changes}/"
        f"{audit.three_code_prefixes}, "
        f"four-code top changes={audit.four_code_top_changes}/"
        f"{audit.four_code_prefixes}, "
        f"safe four-code promotions={audit.safe_four_code_promotions}, "
        f"symbol order repairs={audit.symbol_order_repairs}, "
        f"symbol top promotions={audit.symbol_top_promotions}, "
        f"ranking override changes={audit.ranking_override_changes}, "
        "ranking override visible set changes="
        f"{audit.ranking_override_visible_set_changes}, "
        f"unknown exact demotions={audit.unknown_exact_demotions}, "
        f"visible order changes={audit.visible_order_changes}, "
        f"position moves={audit.visible_position_moves}, "
        f"internal frequency regressions={audit.internal_frequency_regressions}"
    )
    return len(postings)
