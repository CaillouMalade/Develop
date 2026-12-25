#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Package a model that finds a subject or the sky, for preferences > AI > import from file.

darktable neither ships nor selects any of these. Download the file yourself from
the page printed below, after reading its terms, and pass it here. Nothing is
downloaded, and a file other than the one that was evaluated is refused."""

import argparse
import hashlib
import json
from pathlib import Path
import sys
import zipfile

MODELS = {
    "semantic-birefnet-lite": dict(
        name="mask birefnet lite",
        description="finds the subject",
        source="https://huggingface.co/onnx-community/BiRefNet_lite-ONNX"
               "/blob/de15b22ba131738a16dff04aab8bdf8dc32e3ac1/onnx/model.onnx",
        license="MIT on the model card. The terms of the training photos are not stated",
        targets="subject", input_size=1024, normalization="imagenet", activation="sigmoid",
        sha256="5600024376f572a557870a5eb0afb1e5961636bef4e1e22132025467d0f03333"),
    "semantic-isnet": dict(
        name="mask is-net",
        description="finds the subject",
        source="https://huggingface.co/BritishWerewolf/IS-Net"
               "/tree/9783722d9f964c0286a411e7e8e6fede947d5a53",
        license="Apache-2.0 on this card, AGPL on another copy of it",
        targets="subject", input_size=1024, normalization="half", activation="none",
        sha256="60920e99c45464f2ba57bee2ad08c919a52bbf852739e96947fbb4358c0d964a"),
    "semantic-skyseg": dict(
        name="mask skyseg",
        description="finds the sky",
        source="https://huggingface.co/JianyuanWang/skyseg"
               "/tree/3ba8c6df1d9ba9ff26f637c7ba9568ac11a9aa7f",
        license="MIT on the model card. The training photos are not disclosed",
        targets="sky", input_size=320, normalization="imagenet", activation="none",
        sha256="ab9c34c64c3d821220a2886a4a06da4642ffa14d5b30e8d5339056a089aa1d39"),
}


def config(model_id):
    m = MODELS[model_id]
    return {
        "id": model_id, "name": m["name"], "description": m["description"],
        "task": "semantic", "backend": "onnx", "version": "1.0", "num_inputs": 1,
        "attributes": dict({k: m[k] for k in ("targets", "input_size", "normalization", "activation", "sha256")},
                           output_index=0),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
                                     epilog="\n".join(f"{k}\n  {m['source']}\n  {m['license']}"
                                                      for k, m in MODELS.items()))
    parser.add_argument("model", choices=MODELS)
    parser.add_argument("onnx", type=Path, help="the downloaded file")
    parser.add_argument("output", type=Path, nargs="?", help="default: <model>.dtmodel here")
    args = parser.parse_args()
    with args.onnx.open("rb") as f:
        digest = hashlib.file_digest(f, "sha256").hexdigest()
    if digest != MODELS[args.model]["sha256"]:
        sys.exit(f"{args.onnx} is not the file that was evaluated: its SHA-256 is {digest}")
    output = args.output or Path(args.model + ".dtmodel")
    with zipfile.ZipFile(output, "x", zipfile.ZIP_DEFLATED, compresslevel=1) as package:
        package.writestr(f"{args.model}/config.json", json.dumps(config(args.model), indent=2) + "\n")
        package.write(args.onnx, f"{args.model}/model.onnx")
    print(f"{output}: {MODELS[args.model]['license']}")


if __name__ == "__main__":
    main()
