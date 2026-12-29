# Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
"""Make the optional Intel NPU files beside zhiyi-server.exe, without changing laya/."""

import argparse
import hashlib
from importlib import metadata
import json
from pathlib import Path
import shutil
import tempfile

import onnx
from onnx import TensorProto, helper
import openvino as ov

# The cut points below are specific to this export, including its quantized weights.
FEATHER = "9a0cb12ffc61e00967f4add2563237c0d91cbebeb70d60743a5bccaeae9a6c3b"
OPENVINO = "2026.4.1"
# Keep in sync with npu_encoder.cpp. Small candidate pages, medium contexts and long compositions.
LENGTHS = (32, 96, 192)
PAST = 144
PAST_NAMES = ["past_enc_k", "past_enc_v"]
DOMAIN = "org.zhiyi"
RUNTIME = (
    "openvino.dll", "openvino_c.dll", "tbb12.dll", "openvino_ir_frontend.dll",
    "openvino_intel_npu_plugin.dll", "openvino_intel_npu_compiler_loader.dll",
    "openvino_intel_npu_compiler.dll", "openvino_intel_npu_vm_runtime.dll",
)


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def branch(graph, name):
    return next(a.g for a in graph.node[0].attribute if a.name == name)


def boundaries(compose):
    # Normalized embeddings, RoPE cos/sin and the two attention masks. Both branches
    # use the same eight layers, but build these five tensors differently.
    if compose:
        prefix = "x:/"
        names = ["norm/LayerNormalization", "Unsqueeze_5", "Unsqueeze_6", "Not_1", "Not_2"]
        outputs = ["x:/Add_35_output_0"]
    else:
        prefix = "c:/oh/one/part/"
        names = ["norm/LayerNormalization", "Unsqueeze_9", "Unsqueeze_10", "Not", "Not_1"]
        outputs = [prefix + "Add_37_output_0", "c:present_0", "c:present_1"]
    return [prefix + n + "_output_0" for n in names], outputs


def dependencies(graph, outputs, stop=()):
    """Walk a topologically sorted branch backwards, stopping at the given tensors."""
    wanted = set(outputs)
    nodes = []
    for node in reversed(graph.node):
        if wanted.intersection(node.output).difference(stop):
            nodes.append(node)
            wanted.difference_update(node.output)
            wanted.update(node.input)
    return nodes[::-1], wanted - {""}


def encoder(model, length):
    outer = branch(model.graph, "else_branch")
    choice = branch(outer, "else_branch")
    inputs, outputs = boundaries(False)
    inputs += PAST_NAMES
    nodes, names = dependencies(choice, outputs, inputs)
    weights = [t for t in outer.initializer if t.name in names]
    if names - {t.name for t in weights} != set(inputs):
        raise ValueError("unexpected encoder inputs")
    kv = [8, 1, 4, length, 64]
    shapes = [[1, length, 256]] + [[1, 1, length, 64]] * 2 + [[length, length + PAST]] * 2
    shapes += [[8, 1, 4, PAST, 64]] * 2
    args = [helper.make_tensor_value_info(name, TensorProto.BOOL if i in (3, 4) else TensorProto.FLOAT, shape)
            for i, (name, shape) in enumerate(zip(inputs, shapes))]
    results = [helper.make_tensor_value_info(name, TensorProto.FLOAT, shape)
               for name, shape in zip(outputs, [shapes[0], kv, kv])]
    graph = helper.make_graph(nodes, "FeatherEncoder", args, results, weights)
    return helper.make_model(graph, opset_imports=model.opset_import, ir_version=model.ir_version)


def host(model):
    # Drop the is_step branch. Decoder steps always run in the original CPU session.
    # Retain its is_step input so compose_encode can use the same feeds for both sessions.
    outer = branch(model.graph, "else_branch")
    captured = set()
    for compose in (False, True):
        g = branch(outer, "then_branch" if compose else "else_branch")
        inputs, outputs = boundaries(compose)
        nodes, names = dependencies(g, inputs + [o.name for o in g.output], outputs)
        captured.update(names)
        if compose:
            # The composition encoder has no past. Its present K/V are unused.
            g.initializer.append(helper.make_tensor("empty_past", TensorProto.FLOAT, [8, 1, 4, 0, 64], []))
            past = ["empty_past", "empty_past"]
            outputs += ["unused_k", "unused_v"]
        else:
            past = PAST_NAMES
        at = next(i for i, n in enumerate(nodes) if set(n.input).intersection(outputs))
        nodes.insert(at, helper.make_node("FeatherEncoder", inputs + past, outputs, domain=DOMAIN))
        del g.node[:]
        g.node.extend(nodes)

    captured.update(["is_compose", "is_step", *PAST_NAMES])
    args = [v for v in model.graph.input if v.name in captured]
    weights = [v for g in (model.graph, outer) for v in g.initializer if v.name in captured]
    node = outer.node[0]
    for i, value in enumerate(model.graph.output):
        node.output[i] = value.name
    graph = helper.make_graph([node], "zhiyi_feather_npu", args, model.graph.output, weights)
    return helper.make_model(graph, opset_imports=[*model.opset_import, helper.make_opsetid(DOMAIN, 1)],
                             ir_version=model.ir_version)


def build(source, dest, with_gpu):
    if sha256(source) != FEATHER:
        raise ValueError(f"{source} is not zhen-feather-1222. Check scripts/deps.lock.json.")
    if metadata.version("openvino") != OPENVINO:
        raise ValueError(f"install openvino=={OPENVINO} from scripts/npu/requirements.txt")
    model = onnx.load(source)
    core = ov.Core()
    files = ["host.onnx"]
    for length in LENGTHS:
        name = f"encoder-{length}"
        # Export IR, never a driver-specific compiled blob. OpenVINO compiles locally.
        net = core.read_model(encoder(model, length).SerializeToString())
        ov.save_model(net, dest / (name + ".xml"), compress_to_fp16=False)
        files.extend([name + ".xml", name + ".bin"])
    onnx.save(host(model), dest / "host.onnx")
    libs = Path(ov.__file__).parent / "libs"
    runtime = list(RUNTIME)
    if with_gpu:
        runtime += ["openvino_intel_gpu_plugin.dll", "cache.json"]
    for name in runtime:
        shutil.copy2(libs / name, dest / name)
    wheel = metadata.distribution("openvino")
    for member in wheel.files:
        if member.parts[1:2] == ("licenses",):
            target = dest.joinpath(*member.parts[1:])
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(wheel.locate_file(member), target)
    manifest = {"format": 1, "source": FEATHER, "files": {name: sha256(dest / name) for name in files}}
    (dest / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("server_dir", type=Path, help="Directory containing zhiyi-server.exe and laya/")
    parser.add_argument("--with-gpu", action="store_true", help="also copy the GPU plugin for benchmarking")
    args = parser.parse_args()
    folder = args.server_dir.resolve()
    source = folder / "laya" / "laya.feather.onnx"
    if not source.is_file():
        parser.error(f"missing {source}. Fetch the model and build the server first.")
    dest = folder / "npu"
    with tempfile.TemporaryDirectory(dir=folder) as tmp:
        build(source, Path(tmp), args.with_gpu)
        # Install the manifest last. A partially updated set must never mix two models.
        for path in sorted(Path(tmp).rglob("*"), key=lambda p: p.name == "manifest.json"):
            if path.is_file():
                target = dest / path.relative_to(tmp)
                target.parent.mkdir(parents=True, exist_ok=True)
                path.replace(target)
    print(f"Prepared {dest}")


if __name__ == "__main__":
    main()
