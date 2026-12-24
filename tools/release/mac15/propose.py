# SPDX-License-Identifier: GPL-3.0-or-later
"""Build a review-only lock and asset map. This command never grants approval."""
import json
from pathlib import Path
import sys
import zipfile

from sdk import CODEC, KIT, URL, asset, routes, sha, verify


def propose(source, pack, output):
    lock = json.loads((source / "macos-arm64.json").read_bytes())
    lock["evidenceBase"] = lock.pop("revision")
    with zipfile.ZipFile(pack) as archive:
        if archive.testzip() is not None:
            raise ValueError("invalid SDK ZIP")
        raw = archive.read("source/layout.json")
        layout = json.loads(raw)
    records = lock["components"]
    if KIT in records:
        raise ValueError("expected original input lock")
    records[KIT] = dict(version="15.0", origin="macOS 15 dependency rebuild from companion packs at " +
                        lock["evidenceBase"], license="Component-specific terms in companion archives and included notices",
                        files={}, patches=[], layoutSha256=sha(raw), sha256=sha(pack.read_bytes()))
    for name, info in layout["runtime"].items():
        key = Path(name).name if name == CODEC else name
        record, = [item for item in records.values() if key in item["files"]]
        if record["files"][key] != info["original"]:
            raise ValueError(f"unmatched original {name}")
        if name != CODEC:
            record["files"][key] = info["sha256"]
    lines = []
    for name, record in sorted(records.items()):
        filename = asset(name)
        path = pack if name == KIT else source / "packs" / (name + ".zip")
        record.update(url=URL + filename, size=path.stat().st_size, review="", compatible=False)
        verify(path, record)
        lines.append(f"{filename}\t{record['size']}\t{record['sha256']}\t{path}\n")
    routes(lock)
    output.mkdir()
    with (output / "macos-arm64.json").open("x") as f:
        json.dump(lock, f, sort_keys=True, indent=2)
        f.write("\n")
    with (output / "assets.tsv").open("x") as f:
        f.writelines(lines)


if __name__ == "__main__":
    propose(*map(Path, sys.argv[1:]))
