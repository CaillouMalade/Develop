# SPDX-License-Identifier: GPL-3.0-or-later
"""Record MSYS2 inputs for review without granting redistribution approval."""

import gzip
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys

from develop import sha


def collect(app, prefix, out):
    out.mkdir()
    db = prefix.parent / "var/lib/pacman/local"
    cache = prefix.parent / "var/cache/pacman/pkg"
    paths = [p for p in app.rglob("*") if p.is_file()]
    wanted = {p.name.lower() for p in paths}
    owners = {}
    for directory in db.glob("mingw-w64-ucrt-x86_64-*"):
        with gzip.open(directory / "mtree", "rt", encoding="utf-8") as stream:
            for line in stream:
                leaf = Path(line.split(" ", 1)[0].replace(r"\040", " ")).name.lower()
                match = re.search(r"sha256digest=([a-f0-9]{64})", line)
                if match and leaf in wanted:
                    owners.setdefault((leaf, match[1]), set()).add(directory.name)

    records, files, imports = {}, {}, {}
    for path in sorted(paths):
        rel = path.relative_to(app).as_posix()
        digest = sha(path)
        packages = owners.get((path.name.lower(), digest), set())
        files[rel] = dict(sha256=digest, owners=sorted(packages))
        if path.suffix.lower() in (".exe", ".dll"):
            raw = subprocess.check_output([prefix / "bin/objdump.exe", "-p", path])
            imports[rel] = sorted(name.decode().lower() for name in re.findall(rb"DLL Name:\s+(\S+)", raw))
        for pkg in sorted(packages - records.keys()):
            directory = db / pkg
            meta = (directory / "desc").read_text(encoding="utf-8")
            fields = {b.splitlines()[0]: b.splitlines()[1:] for b in meta.strip().split("\n\n") if b}
            target = out / pkg
            target.mkdir()
            record = dict(version=fields["%VERSION%"][0], license=fields.get("%LICENSE%", []),
                          base=fields["%BASE%"][0], notices={}, compatible=None)
            records[pkg] = record
            for entry in (directory / "files").read_text(encoding="utf-8").splitlines():
                if entry.startswith("ucrt64/share/licenses/") and not entry.endswith("/"):
                    source = (prefix.parent / entry).resolve(strict=True)
                    dest = target / source.relative_to(prefix / "share/licenses")
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(source, dest)
                    record["notices"][entry] = sha(dest)
            archive = cache / (pkg + "-any.pkg.tar.zst")
            if archive.is_file():
                info = subprocess.check_output(["bsdtar", "-xOf", archive, ".BUILDINFO"])
                (target / "BUILDINFO").write_bytes(info)
                record["archiveSha256"] = sha(archive)
                recipe = re.search(rb"(?m)^pkgbuild_sha256sum = ([a-f0-9]{64})", info)
                if recipe:
                    record["pkgbuildSha256"] = recipe[1].decode()
    report = dict(approved=False, packages=records, files=files, imports=imports)
    (out / "windows-x64.audit.json").write_text(json.dumps(report, indent=2, sort_keys=True), encoding="utf-8")
    print(len(records), "packages,", len(imports), "PE files,", len(files), "files")


if __name__ == "__main__":
    collect(*(Path(arg).resolve() for arg in sys.argv[1:]))
