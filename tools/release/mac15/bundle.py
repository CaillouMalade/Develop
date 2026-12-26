# SPDX-License-Identifier: GPL-3.0-or-later
"""Assemble the pinned SDK and fresh project outputs. Seal only after evidence staging."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

from sdk import CODEC, metadata, safe, sha
from abi import audit, jpeg_audit

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import compliance
import develop

PLUGINS = "Contents/Resources/lib/darktable/plugins/"


def outputs(layout, lock):
    # The published SDK maps the plugins of the revision it was frozen from. Later ones are only in the lock.
    paths = dict(layout["project"])
    for name in lock["project"]:
        if name.startswith(PLUGINS) and name.endswith(".so"):
            paths.setdefault(name, name.removeprefix("Contents/Resources/"))
    return paths


def assemble(root, install, evidence, app, version, revision, number, key):
    layout = json.loads((root / "layout.json").read_bytes())
    project = outputs(layout, json.loads((evidence / "lock.json").read_bytes()))
    shutil.copytree(root / "resources", app)
    metadata(app, version, revision, number)
    inputs = {}
    paths = {}
    for name, row in layout["runtime"].items():
        src = safe(root / "runtime", name)
        expected = row["sha256"]
        if name == CODEC:
            src = evidence / "runtime" / Path(name).name
            expected = row["original"]
        if src.is_symlink() or sha(src.read_bytes()) != expected:
            raise ValueError(f"unverified input {name}")
        inputs[name] = expected
        paths[name] = src
    for name, rel in project.items():
        src = safe(install, rel)
        if name in paths or src.is_symlink() or not src.is_file():
            raise ValueError(name)
        inputs[name] = sha(src.read_bytes())
        paths[name] = src
    if key.encode() not in paths["Contents/Resources/lib/darktable/libdarktable.dylib"].read_bytes():
        raise ValueError("update public key missing")
    before = audit(paths)
    jpeg_audit({name: paths[name] for name in project})
    for name, src in paths.items():
        dest = safe(app, name)
        if dest.exists() or dest.is_symlink():
            raise ValueError(f"duplicate target {name}")
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(src, dest)
        dest.chmod(0o755)
        if name in layout["runtime"] and name != CODEC:
            continue
        row = before[name]
        flags = []
        for old, other in row["edges"].items():
            new = "@loader_path/" + os.path.relpath(app / other, dest.parent)
            if new != old:
                flags.extend(("-change", old, new))
        if row["id"]:
            flags.extend(("-id", "@rpath/" + dest.name))
        for path in dict.fromkeys(row["rpaths"]):
            flags.extend(("-delete_rpath", path))
        if flags:
            subprocess.run(["/usr/bin/install_name_tool", *flags, dest], check=True)
    after = audit({name: app / name for name in paths})
    for name, row in after.items():
        if row["rpaths"] or set(row["edges"].values()) != set(before[name]["edges"].values()):
            raise ValueError(name)
        for link, target in row["edges"].items():
            if link != "@loader_path/" + os.path.relpath(app / target, (app / name).parent):
                raise ValueError(link)
    (evidence / "originals.json").write_text(json.dumps(inputs, sort_keys=True))
    return sorted(paths)


def seal(app, paths):
    # Signing the main executable also seals the bundle. Do it only once, last.
    for name in paths:
        if name != "Contents/MacOS/darktable":
            subprocess.run(["/usr/bin/codesign", "--force", "--sign", "-", "--timestamp=none", app / name], check=True)
    subprocess.run(["/usr/bin/codesign", "--force", "--sign", "-", "--timestamp=none", app], check=True)
    subprocess.run(["/usr/bin/codesign", "--verify", "--deep", "--strict", app], check=True)


if __name__ == "__main__":
    root, install, app = map(Path, sys.argv[1:])
    evidence = Path(os.environ["DEVELOP_EVIDENCE"])
    key = os.environ["DEVELOP_UPDATE_PUBLIC_KEY_HEX"]
    version = develop.version(os.environ["RELEASE_TAG"], key)
    revision = os.environ["GITHUB_SHA"]
    paths = assemble(root, install, evidence, app, version, revision, os.environ["GITHUB_RUN_NUMBER"], key)
    compliance.stage(app, evidence, Path(os.environ["DEVELOP_BASE"]), revision)
    seal(app, paths)
