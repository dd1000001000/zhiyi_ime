# Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
"""Compare the native Feather paths. See docs/intel-npu.md for setup and methodology."""

import argparse
import json
import math
from pathlib import Path
import shutil
from statistics import mean, median
import subprocess
import tempfile


def run(exe, device, options, args):
    command = [exe, "--device", device, *options]
    if args.ngram:
        command += ["--ngram", args.ngram.resolve()]
    proc = subprocess.run(command, capture_output=True, encoding="utf-8", errors="replace", timeout=600)
    if proc.returncode:
        raise RuntimeError(f"{device} failed ({proc.returncode}): {proc.stderr[-2000:]}")
    # Some GPU drivers also write diagnostics to stdout.
    report = json.loads(proc.stdout.splitlines()[-1])
    print(device, f'{report["load_ms"]:.0f} ms load', report["note"], flush=True)
    return report


def compare(cpu, actual):
    def winner(row):
        if not row or not all(math.isfinite(x) and 0 <= x <= 1 for x in row) or abs(sum(row) - 1) > 1e-4:
            raise ValueError("invalid distribution")
        return row.index(max(row))

    result = {}
    for name in ("rank", "next", "compose"):
        a, b = cpu[name], actual[name]
        if name == "rank":
            errors = [abs(x - y) for u, v in zip(a, b, strict=True) for x, y in zip(u, v, strict=True)]
            result.update(mean_abs_error=mean(errors), max_abs_error=max(errors))
            a, b = list(map(winner, a)), list(map(winner, b))
        matches = sum(x == y for x, y in zip(a, b, strict=True))
        result[name] = {"top1_matches": matches, "total": len(a)}
    return result


def check_fallback(exe, reference, args):
    # Never rename or edit the user's real inference package.
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        for name in (exe.name, "onnxruntime.dll", "onnxruntime_providers_shared.dll", "DirectML.dll"):
            shutil.copy2(exe.parent / name, folder)
        model = (exe.parent / "laya").resolve()
        for case in ("missing", "stale", "incomplete"):
            if case == "stale":
                (folder / "npu").mkdir()
                (folder / "npu/manifest.json").write_text('{"format": 1, "source": "wrong"}', encoding="utf-8")
            if case == "incomplete":
                shutil.copy2(exe.parent / "npu/manifest.json", folder / "npu")
            report = run(folder / exe.name, "NPU", ["--expect-fallback", "--model-dir", model], args)
            if report["check"] != reference:
                raise RuntimeError(f"{case} package changed CPU output")


def summary(runs, devices):
    print("\nDevice          Workload       p50 ms    p95 ms      CPU %    CPU ms/call")
    for device in devices:
        samples = [r["timings"] for r in runs if r["device"] == device]
        for case in samples[0]:
            values = [median(s[case][key] for s in samples)
                      for key in ("p50_ms", "p95_ms", "cpu_percent", "cpu_ms_per_call")]
            print(f"{device:15} {case:13} {values[0]:7.2f} {values[1]:9.2f} {values[2]:10.2f} {values[3]:14.2f}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("server_dir", type=Path)
    parser.add_argument("--devices", nargs="+", default=["CPU", "NPU"],
                        help="CPU, CPU-original, NPU and/or GPU IDs from probe.py --with-gpu")
    parser.add_argument("--ngram", type=Path, help="e.g. models/ngram/zh.ngram for next words")
    parser.add_argument("--repeat", type=int, default=3, help="0 to check only")
    parser.add_argument("--iterations", type=int, default=320, help="per ranking case, /4 next, /8 composition")
    parser.add_argument("--paced", type=int, default=40, help="typing requests at 5 Hz, 0 to skip")
    parser.add_argument("--no-check", action="store_true", help="timings only")
    parser.add_argument("--output", type=Path, help="save raw measurements and verification scores as JSON")
    args = parser.parse_args()
    if args.repeat < 0 or (not args.repeat and args.no_check):
        parser.error("choose verification and/or a positive repeat count")
    exe = args.server_dir.resolve() / "zhiyi-npu-bench.exe"
    devices = list(dict.fromkeys(args.devices))
    report = {"runs": [], "checks": {}}

    def save():
        if args.output:
            args.output.write_text(json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    if not args.no_check:
        reference = run(exe, "CPU", ["--check"], args)["check"]
        for device in devices:
            if device == "CPU":
                continue
            check = run(exe, device, ["--check"], args)["check"]
            result = compare(reference, check)
            print(device, result)
            if result["mean_abs_error"] > 0.01 or any(
                result[k]["top1_matches"] < 0.9 * result[k]["total"] for k in ("rank", "next", "compose")
            ):
                raise RuntimeError(f"{device} produced substantially different results")
            report["checks"][device] = result
        if "NPU" in devices:
            check_fallback(exe, reference, args)
            report["fallback_verified"] = True
        save()
    for i in range(args.repeat):
        # Rotate the starting device. Run only one benchmark process at a time.
        offset = i % len(devices)
        for device in devices[offset:] + devices[:offset]:
            options = ["--iterations", str(args.iterations), "--paced", str(args.paced)]
            report["runs"].append(run(exe, device, options, args))
            save()
    if args.repeat:
        summary(report["runs"], devices)


if __name__ == "__main__":
    main()
