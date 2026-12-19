"""Jyutping spellings (issue #62 J1): what each typed string can be, from data/jyutping.schema.json.

The schema has the full pinyin schema's form (generate_pinyin_spellings.py): abbreviations (a
syllable typed as its initial: n, ng, gw, kw) and the seven 懶音 pairs as fuzzy groups, bits 1..64 in
the order the settings list them (n_l, ng_zero, gw_g, kw_k, ng_n, k_t, ng_m), so the engine turns each
pair on or off like a fuzzy pinyin pair. Two differences from full pinyin:
  - the 懶音 rules run before the abbreviations, so a lazy initial abbreviates too (l for nei) and a
    lazy syllable is not made from an abbreviation key ("m" lists 唔 and, lazily, 五 ng; not every ng-);
  - no letter units: 唔's syllable m is a syllable here, not a letter of a letter word.
The spellings table is written into the dictionary database, then built into jyutping.spellings.bin
by build_runtime_dictionary.py (dict_builder/pinyin_spellings.py, CXSPL v3) like the pinyin one.
"""

from __future__ import annotations

import sqlite3
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from generate_pinyin_spellings import Script, SpellingAlgebra, parse_rules_from_json  # noqa: E402

SCHEMA = Path(__file__).resolve().parents[2] / "jyutping.schema.json"
LAZY_PAIRS = ("n_l", "ng_zero", "gw_g", "kw_k", "ng_n", "k_t", "ng_m")


def build_script(syllabary, schema_path=SCHEMA) -> Script:
    rules = parse_rules_from_json(str(schema_path))
    lazy = [rule for rule in rules if hasattr(rule, "groups")]
    script = Script()
    for syllable in sorted(syllabary):
        script.add_syllable(syllable)
    SpellingAlgebra(lazy + [rule for rule in rules if not hasattr(rule, "groups")]).apply(script)
    return script


def write_spellings_table(db_path, schema_path=SCHEMA) -> int:
    """(Re)writes the spellings table of a Jyutping dictionary database from its syllables."""
    db = sqlite3.connect(db_path)
    try:
        syllabary = {s for (ids,) in db.execute("SELECT DISTINCT syllable_ids FROM dict") if ids
                     for s in ids.split(":") if s}
        script = build_script(syllabary, schema_path)
        db.execute("DROP TABLE IF EXISTS spellings")
        db.execute("CREATE TABLE spellings (input TEXT NOT NULL, syllable TEXT NOT NULL, type INTEGER NOT NULL, "
                   "credibility REAL NOT NULL, fuzzy_groups INTEGER NOT NULL DEFAULT 0)")
        rows = [(key, sp.syllable, sp.type, sp.credibility, sp.groups)
                for key, spellings in sorted(script.items()) for sp in spellings]
        db.executemany("INSERT INTO spellings (input, syllable, type, credibility, fuzzy_groups) "
                       "VALUES (?, ?, ?, ?, ?)", rows)
        db.commit()
    finally:
        db.close()
    return len(rows)
