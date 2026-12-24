# SPDX-License-Identifier: GPL-3.0-or-later
"""Validate the Mac SDK inside the common evidence gate, before extraction."""
import hashlib
import json
from pathlib import Path, PurePosixPath
import re
import unicodedata

KIT = "mac15-sdk"
CODEC = "Contents/Resources/lib/libheif.1.dylib"


def unique(pairs):
    result = dict(pairs)
    if len(result) != len(pairs):
        raise ValueError("duplicate SDK layout key")
    return result


def safe(path):
    if (not isinstance(path, str) or not path or path.startswith("/") or "\\" in path
            or ":" in path or any(p in ("", ".", "..") for p in path.split("/"))
            or any(ord(c) < 32 for c in path)):
        raise ValueError("unsafe SDK path")


def validate(bundle, lock):
    components = lock["components"]
    record = components[KIT]
    if lock.get("platform") != "macos-arm64" or record["files"]:
        raise ValueError("unexpected SDK platform or ownership")
    names = set()
    metadata = {"LICENSE", "NOTICE", "build.sh", "source/layout.json", "source/freeze.py",
                "source/index.theme", "resources/Contents/Info.plist", "resources/Contents/PkgInfo"}
    members = set()
    for entry in bundle.infolist():
        name = entry.filename
        safe(name)
        key = unicodedata.normalize("NFC", name).casefold()
        if (key in names or entry.is_dir() or entry.orig_filename != name
                or (entry.external_attr >> 16) & 0o170000 not in (0, 0o100000)):
            raise ValueError("ambiguous or special SDK member")
        names.add(key)
        if name.startswith("runtime/"):
            members.add(name[8:])
        elif name not in metadata:
            if (not name.startswith(("sdk/", "resources/Contents/Resources/"))
                    or key.endswith((".dll", ".exe", ".so", ".dylib", ".a", ".tbd"))
                    or re.search("x26[45]", key)):
                raise ValueError("unexpected SDK namespace or binary")
    paths = set(bundle.namelist())
    fallback = "resources/Contents/Resources/share/icons/hicolor/index.theme"
    if not metadata <= paths or fallback not in paths:
        raise ValueError("missing SDK metadata")
    theme = Path(__file__).with_name("index.theme").read_bytes()
    if bundle.read(fallback) != theme or bundle.read("source/index.theme") != theme:
        raise ValueError("unexpected SDK fallback theme")
    raw = bundle.read("source/layout.json")
    if hashlib.sha256(raw).hexdigest() != record.get("layoutSha256"):
        raise ValueError("SDK layout hash mismatch")
    layout = json.loads(raw, object_pairs_hook=unique)
    if (not isinstance(layout, dict) or set(layout) != {"runtime", "project", "links"}
            or not all(isinstance(v, dict) for v in layout.values())):
        raise ValueError("malformed SDK layout")
    runtime = layout["runtime"]
    project = layout["project"]
    if (len(runtime) != 347 or set(runtime) != members or CODEC not in runtime
            or len(project) != 179 or not set(project) <= set(lock["project"])
            or members.intersection(lock["project"])):
        raise ValueError("wrong SDK membership")
    owners = {}
    for component, item in components.items():
        for key, digest in item["files"].items():
            if not key.endswith((".so", ".dylib")):
                continue
            if component == "libheif":
                if key != PurePosixPath(CODEC).name:
                    raise ValueError("unexpected Mac codec")
                key = CODEC
            elif key == CODEC:
                raise ValueError("misclassified Mac codec")
            if key in owners:
                raise ValueError("duplicate SDK owner")
            owners[key] = digest
    if set(owners) != members:
        raise ValueError("SDK inventory mismatch")
    for path, target in project.items():
        safe(path)
        safe(target)
    for link, target in layout["links"].items():
        safe(link)
        safe(target)
        if target not in runtime or not link.endswith(".dylib") or "sdk/" + link in paths:
            raise ValueError("invalid SDK link")
    for path, row in runtime.items():
        safe(path)
        if (not re.fullmatch(r"Contents/Resources/lib/(?:[A-Za-z0-9_+.-]+/)*[A-Za-z0-9_+.-]+\.(?:so|dylib)", path)
                or re.search(r"x26[45]|kvazaar", path, re.I)
                or ("libheif" in path.lower() and path != CODEC)):
            raise ValueError("forbidden SDK runtime path")
        if (not isinstance(row, dict) or set(row) != {"sha256", "original"}
                or not all(isinstance(v, str) and re.fullmatch("[0-9a-f]{64}", v) for v in row.values())):
            raise ValueError("malformed SDK digest")
        # libheif is independently pinned before relocation in its codec pack.
        if owners[path] != row["original" if path == CODEC else "sha256"]:
            raise ValueError("unmatched SDK input")
        data = bundle.read("runtime/" + path)
        if data[:8] != bytes.fromhex("cffaedfe0c000001") or hashlib.sha256(data).hexdigest() != row["sha256"]:
            raise ValueError("SDK runtime architecture or hash mismatch")
