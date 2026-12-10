"""Downloads ONNX Runtime (DirectML build, Windows x64) into third_party/onnxruntime/.

  python scripts/fetch_onnxruntime.py

The same as `python scripts/fetch_deps.py --group runtime`: the URLs and SHA-256 are in
scripts/deps.lock.json (items "onnxruntime" and "directml").

The DirectML build also contains the CPU execution provider; the GPU is only used when
voice.device names a graphics card. The engine links onnxruntime.lib from there and the build
copies onnxruntime.dll and DirectML.dll next to zhiyi-server.exe.
  - ONNX Runtime: NuGet package Microsoft.ML.OnnxRuntime.DirectML (MIT). Its DirectML builds
    stop at 1.24.4.
  - DirectML.dll 1.15.4 (the version that ONNX Runtime 1.24.4 requires; Microsoft DirectML
    license, redistributable): taken from the onnxruntime-directml wheel on PyPI, which ships the
    same file and is much smaller than the Microsoft.AI.DirectML NuGet package.
See THIRD_PARTY_NOTICES.txt.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import fetch_deps  # noqa: E402


if __name__ == "__main__":
    sys.exit(fetch_deps.main(["--group", "runtime"] + sys.argv[1:]))
