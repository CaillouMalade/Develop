# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate the evidence routing and unpack the neutral build inputs."""
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import sys
import zipfile

from freeze import KIT, MARK, UNUSED, sha

URL = "https://github.com/CaillouMalade/Develop/releases/download/develop-evidence-20261224/"
CODEC = "Contents/Resources/lib/libheif.1.dylib"


def asset(name):
    if not re.fullmatch(r"[a-zA-Z0-9_+.-]+", name) or name in (".", ".."):
        raise ValueError(name)
    return "macos-arm64-" + name.replace("+", "-plus-") + ".zip"


def routes(lock):
    used = set()
    for name, row in lock["components"].items():
        filename = asset(name)
        if (filename.lower() in used or row["url"] != URL + filename
                or not re.fullmatch("[a-f0-9]{64}", row["sha256"])):
            raise ValueError(f"untrusted or duplicate asset {name}")
        used.add(filename.lower())
    if not {KIT, "libheif", "mac-supplements"} <= lock["components"].keys():
        raise ValueError("incomplete Mac evidence")


def verify(path, row):
    with path.open("rb") as stream:
        if path.stat().st_size != row["size"] or hashlib.file_digest(stream, "sha256").hexdigest() != row["sha256"]:
            raise ValueError(f"wrong asset bytes for {path.name}")


def check_patches(folder, lock):
    """Match the actual shared rebuild inputs to the per-component declarations."""
    overlay = "shared/recipe/overlay/"
    recipes = {"onnx": "target15/build-onnx.sh", "imagemagick": "next/magick.py"}
    with zipfile.ZipFile(folder / "librsvg.zip") as shared:
        for component, script in recipes.items():
            body = shared.read(overlay + script)
            patches = lock["components"][component]["patches"]
            if not patches or len(patches) != len(set(patches)):
                raise ValueError(f"missing or duplicate patches for {component}")
            with zipfile.ZipFile(folder / (component + ".zip")) as pack:
                for path in patches:
                    leaf = Path(path).name
                    data = pack.read(path)
                    if (not data or data != shared.read(overlay + "declared/" + leaf)
                            or leaf.encode() not in body or sha(data).encode() not in body):
                        raise ValueError(f"patch mismatch for {component}/{leaf}")


def safe(root, rel):
    if not rel or Path(rel).is_absolute() or ".." in Path(rel).parts or "\\" in rel:
        raise ValueError(rel)
    path = root / rel
    if not path.resolve().is_relative_to(root.resolve()):
        raise ValueError(rel)
    return path


def unpack(pack, root, lock):
    verify(pack, lock["components"][KIT])
    root.mkdir(mode=0o700)
    with zipfile.ZipFile(pack) as z:
        layout = json.loads(z.read("source/layout.json"))
        if len(layout["runtime"]) != 347 or len(layout["project"]) != 179:
            raise ValueError("unexpected binary inventory")
        for entry in z.infolist():
            category, _, name = entry.filename.partition("/")
            if category not in ("runtime", "sdk", "resources") or category == "sdk" and UNUSED.fullmatch(name):
                continue
            dst = safe(root / category, name)
            data = z.read(entry)
            if category == "sdk":
                data = data.replace(MARK, os.fsencode(root / "sdk"))
            elif category == "runtime":
                if sha(data) != layout["runtime"][name]["sha256"]:
                    raise ValueError(name)
            dst.parent.mkdir(parents=True, exist_ok=True)
            with dst.open("xb") as f:
                f.write(data)
            if category == "runtime":
                dst.chmod(0o755)
        for link, name in layout["links"].items():
            dst = safe(root / "sdk", link)
            target = safe(root / "runtime", name)
            if name not in layout["runtime"] or not target.is_file():
                raise ValueError(link)
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.symlink_to(os.path.relpath(target, dst.parent))
        (root / "layout.json").write_bytes(z.read("source/layout.json"))


def metadata(app, version, revision, number):
    if not re.fullmatch("[a-f0-9]{40}", revision) or not re.fullmatch("[1-9][0-9]*", number):
        raise ValueError("invalid revision or build number")
    info = app / "Contents/Info.plist"
    props = plistlib.loads(info.read_bytes())
    props.update(CFBundleShortVersionString=version, CFBundleVersion=number, DevelopSourceRevision=revision)
    info.write_bytes(plistlib.dumps(props))
    (app / "Contents/share").symlink_to("Resources/share")


if __name__ == "__main__":
    action, path = sys.argv[1:]
    lock = json.loads(Path(path).read_bytes())
    routes(lock)
    for name, row in lock["components"].items():
        if row.get("compatible") is not True or not row.get("review", "").strip():
            raise ValueError(f"unreviewed Mac component {name}")
    if action == "unpack":
        folder = Path(path).parent
        for name, row in lock["components"].items():
            verify(folder / (name + ".zip"), row)
        check_patches(folder, lock)
        unpack(folder / (KIT + ".zip"), folder.parent / "mac15", lock)
    elif action != "check":
        raise ValueError(action)
