# Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
"""Check the NPU, then compare the extracted Feather encoder with ONNX Runtime."""

import argparse
from collections import Counter
from pathlib import Path
import time

import numpy as np
import onnx
import onnxruntime as ort
import openvino as ov
from openvino import opset13 as ops

import prepare


def probe_device(core):
    print("NPU", core.get_property("NPU", "FULL_DEVICE_NAME"), core.get_property("NPU", "DEVICE_ARCHITECTURE"))
    rng = np.random.default_rng(0)
    x = rng.standard_normal((32, 128), dtype=np.float32)
    w = rng.standard_normal((128, 256), dtype=np.float32) / 16
    p = ops.parameter(x.shape, np.float32)
    model = ov.Model([ops.matmul(p, ops.constant(w), False, False)], [p])
    start = time.perf_counter()
    compiled = core.compile_model(model, "NPU")
    print("MatMul compiled in %.1f ms on" % (1000 * (time.perf_counter() - start)),
          compiled.get_property("EXECUTION_DEVICES"))
    result = compiled([x])[0]
    np.testing.assert_allclose(result, x @ w, rtol=0.01, atol=0.005)
    print("MatMul OK, max error", np.abs(result - x @ w).max())


def describe(graph, depth=0):
    indent = "  " * depth
    print(indent, graph.name, len(graph.node), "nodes;", len(graph.initializer), "initializers")
    print(indent, Counter((n.domain + "::" if n.domain else "") + n.op_type for n in graph.node))
    for n in graph.node:
        for a in n.attribute:
            if a.type == onnx.AttributeProto.GRAPH:
                print(indent, n.op_type, list(n.input), a.name)
                describe(a.g, depth + 1)


def inspect(core, path):
    graph = onnx.load(path).graph
    print("Inputs", [(v.name, onnx.helper.printable_type(v.type)) for v in graph.input])
    print("Outputs", [(v.name, onnx.helper.printable_type(v.type)) for v in graph.output])
    describe(graph)
    try:
        model = core.read_model(path)
        compiled = core.compile_model(model, "NPU")
        print("Original model compiled on", compiled.get_property("EXECUTION_DEVICES"))
    except RuntimeError as error:
        print("Direct import or compilation failed:", str(error)[:2000])


def probe_encoder(core, model, length, device):
    # Test the weights at the actual device shape. The native benchmark separately
    # exercises tokenization, non-padded lengths, cache reuse, search and CPU fallback.
    net = prepare.encoder(model, length)
    onnx.checker.check_model(net)
    data = net.SerializeToString()
    opts = ort.SessionOptions()
    opts.intra_op_num_threads = 4
    cpu = ort.InferenceSession(data, opts, providers=["CPUExecutionProvider"])
    start = time.perf_counter()
    compiled = core.compile_model(core.read_model(data), device)
    devices = compiled.get_property("EXECUTION_DEVICES")
    if isinstance(devices, str):
        devices = devices.split(",")
    print(f"{length} tokens, compiled in {1000 * (time.perf_counter() - start):.0f} ms on {devices}")
    if devices != [device] and not (device in ("GPU", "NPU") and devices == [device + ".0"]):
        raise RuntimeError(f"expected exclusive {device} execution")
    request = compiled.create_infer_request()
    rng = np.random.default_rng(17)
    past = prepare.PAST
    x = rng.standard_normal((1, length, 256), dtype=np.float32)
    angles = rng.random((1, 1, length, 64), dtype=np.float32)
    mask = np.zeros((length, past + length), dtype=bool)
    mask[:, :past - 12] = True
    distance = np.arange(length)[:, None] + past - np.arange(past + length)
    args = [x, np.cos(angles), np.sin(angles), mask, mask | (abs(distance) > 64)]
    args += [rng.standard_normal((8, 1, 4, past, 64), dtype=np.float32) for _ in range(2)]
    feeds = dict(zip((p.name for p in cpu.get_inputs()), args))
    ref = cpu.run(None, feeds)
    actual = request.infer(feeds)
    for i, expected in enumerate(ref):
        value = actual[i]
        cosine = np.sum(value * expected) / (np.linalg.norm(expected) * np.linalg.norm(value))
        print(f"  {cpu.get_outputs()[i].name} cosine = {cosine:.6f}")
        if not cosine > 0.995:
            raise RuntimeError("encoder mismatch")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", type=Path, nargs="?",
                        default=Path(__file__).resolve().parents[2] / "models/laya/laya.feather.onnx")
    parser.add_argument("--inspect", action="store_true", help="also try the unmodified model with its nested Ifs")
    parser.add_argument("--with-gpu", action="store_true", help="also check each OpenVINO GPU")
    args = parser.parse_args()
    core = ov.Core()
    available = core.available_devices
    print("OpenVINO", ov.__version__, "devices", available)
    devices = []
    if any(d.split(".")[0] == "NPU" for d in available):
        probe_device(core)
        devices.append("NPU")
    if args.with_gpu:
        devices.extend(d for d in available if d.split(".")[0] == "GPU")
    if not devices:
        parser.error("no requested accelerator found. Check the drivers or use --with-gpu to test a GPU.")
    if prepare.sha256(args.model) != prepare.FEATHER:
        parser.error("expected the zhen-feather-1222 model pinned in scripts/deps.lock.json")
    if args.inspect:
        inspect(core, args.model)
    model = onnx.load(args.model)
    for device in devices:
        print(device, core.get_property(device, "FULL_DEVICE_NAME"))
        for length in prepare.LENGTHS:
            probe_encoder(core, model, length, device)


if __name__ == "__main__":
    main()
