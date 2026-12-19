# Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
#
# Issue #62 J1: the 粵拼 dictionary uses rime-cantonese (CC BY 4.0) without its jyut6ping3.maps*
# files, which are ODbL-1.0 (OpenStreetMap place names) and not ours to ship. The package must not
# carry them, nor anything else of theirs: a file named like them, the ODbL license text, or a
# dictionary source that names them.

from __future__ import annotations

import os
import re

from package_checks.common import add_error, rel

# jyut6ping3.maps.dict.yaml and its siblings (any *.maps.* / *.maps file), and rime-cantonese's ODbL text.
MAPS_NAME = re.compile(r"(^|\.)maps(\.|$)|odbl", re.IGNORECASE)
# Text files a dictionary build could have copied the maps' name into (the Rime import list).
SCANNED_SUFFIXES = (".yaml", ".json", ".txt", ".tsv")


def check_no_maps(errors: list[str], dist_dir: str) -> None:
    for folder, subfolders, names in os.walk(dist_dir):
        subfolders.sort()
        for name in sorted(names):
            path = os.path.join(folder, name)
            if MAPS_NAME.search(name):
                add_error(errors, f"rime-cantonese maps file (ODbL) must not be packaged: {rel(path, dist_dir)}")
            elif name.lower().endswith(SCANNED_SUFFIXES) and os.path.getsize(path) < (64 << 20):
                with open(path, "rb") as stream:
                    if b"jyut6ping3.maps" in stream.read():
                        add_error(errors, f"{rel(path, dist_dir)} names the rime-cantonese maps files (ODbL)")
