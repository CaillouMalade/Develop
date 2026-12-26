#!/usr/bin/env python3
"""Generate tiny ONNX test models for AI backend integration tests.

test-multiply          y = x * 2, static  [1, 3, 4, 4]
test-multiply-dynamic  y = x * 2, symbolic spatial dims [1, 3, H, W]
semantic/test-semantic  orange is a subject, light blue is sky
                       [1, 3, 64, 64] -> [1, 2, 64, 64]

The dynamic variant exists so the backend's ORT-allocated copy-back path
is reachable: it only runs when an output dimension is unresolved.

Usage: python3 generate_test_model.py [output_dir]
  Default output_dir: ./models
"""

import hashlib
import json
import os
import sys

import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper


def _build(out_dir, model_id, name, shape):
    os.makedirs(out_dir, exist_ok=True)

    X = helper.make_tensor_value_info("x", TensorProto.FLOAT, shape)
    Y = helper.make_tensor_value_info("y", TensorProto.FLOAT, shape)
    const_2 = numpy_helper.from_array(
        np.array([2.0], dtype=np.float32), name="const_2"
    )
    mul_node = helper.make_node("Mul", ["x", "const_2"], ["y"])
    graph = helper.make_graph(
        [mul_node], model_id.replace("-", "_"), [X], [Y], [const_2]
    )
    model = helper.make_model(
        graph, opset_imports=[helper.make_opsetid("", 13)]
    )
    # Force IR version 8 for compatibility with ONNX Runtime 1.x
    model.ir_version = 8
    onnx.checker.check_model(model)
    onnx.save(model, os.path.join(out_dir, "model.onnx"))

    config = {
        "id": model_id,
        "name": name,
        "description": "Test model: y = x * 2",
        "task": "test",
        "backend": "onnx",
        "num_inputs": 1,
    }
    with open(os.path.join(out_dir, "config.json"), "w") as f:
        json.dump(config, f, indent=2)
        f.write("\n")

    print(f"Generated {model_id} in {out_dir}")


def _build_semantic(out_dir):
    os.makedirs(out_dir, exist_ok=True)
    X = helper.make_tensor_value_info("x", TensorProto.FLOAT, [1, 3, 64, 64])
    Y = helper.make_tensor_value_info("y", TensorProto.FLOAT, [1, 2, 64, 64])
    # red over blue for one, blue over red for the other
    weights = np.array([[30, 0, -30], [-30, 0, 30]], dtype=np.float32)
    inits = [
        numpy_helper.from_array(weights.reshape(2, 3, 1, 1), name="weights"),
        numpy_helper.from_array(np.array([-14, -14], dtype=np.float32), name="bias"),
    ]
    nodes = [helper.make_node("Conv", ["x", "weights", "bias"], ["y"])]
    graph = helper.make_graph(nodes, "test_semantic", [X], [Y], inits)
    model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 13)])
    model.ir_version = 8
    onnx.checker.check_model(model)
    path = os.path.join(out_dir, "model.onnx")
    onnx.save(model, path)
    with open(path, "rb") as f:
        digest = hashlib.sha256(f.read()).hexdigest()
    config = {
        "id": "test-semantic",
        "name": "Test Semantic",
        "description": "Test model: orange is a subject, light blue is sky",
        "task": "semantic",
        "backend": "onnx",
        "version": "1.0",
        "num_inputs": 1,
        "attributes": {
            "targets": "subject,sky",
            "input_size": 64,
            "normalization": "none",
            "activation": "sigmoid",
            "output_index": 0,
            "sha256": digest,
        },
    }
    with open(os.path.join(out_dir, "config.json"), "w") as f:
        json.dump(config, f, indent=2)
        f.write("\n")
    print(f"Generated test-semantic in {out_dir}")


def _build_rawdenoise(out_dir):
    """A box blur of each color, as a network for packed Bayer data would be called."""
    os.makedirs(out_dir, exist_ok=True)
    X = helper.make_tensor_value_info("x", TensorProto.FLOAT, [1, 4, 128, 128])
    Y = helper.make_tensor_value_info("y", TensorProto.FLOAT, [1, 3, 256, 256])
    # R, G1, G2, B to four pixels for each of R, G and B
    weights = np.zeros((12, 4, 3, 3), dtype=np.float32)
    for out in range(12):
        planes = ((0,), (1, 2), (3,))[out // 4]
        weights[out, planes] = 1 / 9 / len(planes)
    inits = [numpy_helper.from_array(weights, name="weights")]
    nodes = [
        helper.make_node("Pad", ["x", "pads"], ["padded"], mode="edge"),
        helper.make_node("Conv", ["padded", "weights"], ["blurred"]),
        helper.make_node("DepthToSpace", ["blurred"], ["y"], blocksize=2, mode="CRD"),
    ]
    inits.append(numpy_helper.from_array(np.array([0, 0, 1, 1, 0, 0, 1, 1], dtype=np.int64), name="pads"))
    graph = helper.make_graph(nodes, "test_rawdenoise", [X], [Y], inits)
    model = helper.make_model(graph, opset_imports=[helper.make_opsetid("", 13)])
    model.ir_version = 8
    onnx.checker.check_model(model)
    onnx.save(model, os.path.join(out_dir, "model_bayer.onnx"))
    config = {
        "id": "test-rawdenoise",
        "name": "Test Raw Denoise",
        "description": "Test model: a blur of Bayer data",
        "task": "rawdenoise",
        "backend": "onnx",
        "version": "1.0",
        "attributes": {
            "input_sizes": [128],
            "model_bayer": {
                "input_kind": "bayer_v1",
                "bayer_orientation": "force_rggb",
                "edge_pad": "mirror_cropped",
                "wb_norm": "none",
                "output_scale": "match_gain",
            },
        },
    }
    with open(os.path.join(out_dir, "config.json"), "w") as f:
        json.dump(config, f, indent=2)
        f.write("\n")
    print(f"Generated test-rawdenoise in {out_dir}")


def main():
    base = sys.argv[1] if len(sys.argv) > 1 else "models"

    _build(os.path.join(base, "test-multiply"),
           "test-multiply", "Test Multiply", [1, 3, 4, 4])

    # "H" and "W" are dim_params, so ORT reports the output shape as
    # unresolved and dt_ai_run() takes its ORT-allocated copy-back path
    _build(os.path.join(base, "test-multiply-dynamic"),
           "test-multiply-dynamic", "Test Multiply Dynamic",
           [1, 3, "H", "W"])

    # apart from the others, whose number a test counts
    _build_semantic(os.path.join(base, "..", "semantic", "test-semantic"))
    _build_rawdenoise(os.path.join(base, "..", "rawdenoise", "test-rawdenoise"))


if __name__ == "__main__":
    main()
