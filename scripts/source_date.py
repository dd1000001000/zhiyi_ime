# Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
"""The build's fixed time (https://reproducible-builds.org/specs/source-date-epoch/).

SOURCE_DATE_EPOCH when it is set (the release workflow sets it to the commit time), otherwise the
time of the checked-out commit, otherwise None (no git: a source copy without history).
"""

from __future__ import annotations

import datetime
import os
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def source_date_epoch() -> int | None:
    configured = os.environ.get("SOURCE_DATE_EPOCH", "").strip()
    if configured:
        if not configured.isdigit():
            raise RuntimeError(f"SOURCE_DATE_EPOCH must be a whole number of seconds, got {configured!r}")
        return int(configured)
    try:
        result = subprocess.run(["git", "-C", ROOT, "log", "-1", "--format=%ct"],
                                capture_output=True, text=True, check=True)
    except (OSError, subprocess.CalledProcessError):
        return None
    value = result.stdout.strip()
    return int(value) if value.isdigit() else None


def iso_utc(epoch: int) -> str:
    return datetime.datetime.fromtimestamp(epoch, datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
