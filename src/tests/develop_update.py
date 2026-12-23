# SPDX-License-Identifier: GPL-3.0-or-later
"""Run in MSYS2 UCRT64 with the path to the built develop-update.exe."""

import hashlib
import json
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import zipfile

src = Path(__file__).resolve().parents[1]
helper = Path(sys.argv[1]).resolve(strict=True)
name = "Develop-0.2.0-windows-x64.zip"


def compile_tests(base):
    wai = src / "external/whereami/src"
    flags = subprocess.check_output(["pkg-config", "--cflags", "--libs", "gtk+-3.0",
                                     "json-glib-1.0", "libarchive", "libcurl", "libcrypto"], text=True)
    subprocess.run(["gcc", "-I", src, "-I", wai, src / "tests/develop_update.c", wai / "whereami.c",
                    "-o", base / "test.exe", *flags.split(), "-lole32", "-luuid"], check=True)
    for code in (0, 1):
        subprocess.run(["gcc", "-x", "c", "-", "-o", base / f"new{code}.exe"], check=True,
                       input='#include <stdio.h>\nint main(void){fclose(fopen("launched","w"));'
                             f'return {code};}}', text=True)
    subprocess.run(["gcc", "-x", "c", "-", "-I", src, "-municode", "-mwindows", "-static",
                    "-lshell32", "-o", base / "rollback.exe"], check=True, text=True,
                   input='#include <windows.h>\n#define MessageBoxW(...) 0\n#include "win/develop-update.c"\n')


def case(base, test, installed=False):
    work = base / (test + (" installed" if installed else " portable"))
    root = work / "Develop"
    exe = "bin/darktable.exe" if installed else "bin/Develop.exe"
    files = {"bin/libdarktable.dll": b"fixture", "share/darktable/darktablerc": b"fixture",
             "bin/develop-update.exe": (base / "rollback.exe" if test == "rollback" else helper).read_bytes()}
    for path, data in files.items():
        (root / path).parent.mkdir(parents=True, exist_ok=True)
        (root / path).write_bytes(data)
    shutil.copy(base / "test.exe", root / exe)
    files["bin/Develop.exe"] = (base / ("new1.exe" if test == "rollback" else "new0.exe")).read_bytes()
    if test == "binary":
        files["bin/Develop.exe"] = b"invalid"
    if test == "missing":
        del files["bin/develop-update.exe"]
    if test == "layout":
        (root / "bin/develop-update.exe").rename(root / "bin/missing.exe")
    package = work / name
    with zipfile.ZipFile(package, "w", zipfile.ZIP_DEFLATED) as z:
        for path, data in files.items():
            z.writestr("Develop/" + path, data)
        if test == "link":
            link = zipfile.ZipInfo("Develop/link")
            link.create_system = 3
            link.external_attr = (stat.S_IFLNK | 0o777) << 16
            z.writestr(link, "../../outside")
        if test in paths:
            z.writestr(paths[test], b"malformed")
    size = package.stat().st_size
    sha = hashlib.sha256(package.read_bytes()).hexdigest()
    asset = dict(name=name, size=size, sha256=sha)
    mac = dict(name="Develop-0.2.0-macos-arm64.dmg", size=123, sha256="a"*64)
    doc = dict(schema=1, version="0.2.0", assets={"windows-x64": asset, "macos-arm64": mac})
    if test == "hash":
        asset["sha256"] = "0"*64
    if test in ("short", "long"):
        asset["size"] += 1 if test == "short" else -1
    if test == "offline":
        package.rename(work / "absent")
    invalid = {"schema": (doc, "schema", True), "downgrade": (doc, "version", "0.0.1"),
               "size": (asset, "size", 0), "float": (asset, "size", 1.5),
               "filename": (asset, "name", "../" + name), "uppercase": (mac, "sha256", "F"*64),
               "type": (asset, "sha256", 123), "extra": (doc, "url", "elsewhere")}
    if test in invalid:
        obj, key, value = invalid[test]
        obj[key] = value
    data = json.dumps(doc)
    if test == "duplicate":
        data = '{"schema":1,' + data[1:]
    (work / "manifest").write_text(data)
    mode = "invalid" if test in invalid or test == "duplicate" else test
    if test == "rollback":
        mode = "apply"
    subprocess.run([root / exe, mode], cwd=work, check=True, timeout=20)
    if mode == "apply":
        marker = root / ("restored" if test == "rollback" else "launched")
        for _ in range(150):
            if marker.exists():
                break
            time.sleep(.1)
        assert marker.exists(), test
        stage, = work.glob(".Develop-update-*")
        assert (stage / "previous" / exe).exists() == (test != "rollback")
        assert (root / exe).read_bytes() == ((base / "test.exe").read_bytes() if test == "rollback"
                                            else files["bin/Develop.exe"])
    else:
        assert not list(work.glob(".Develop-update-*"))
    assert not (work / "outside").exists()
    print("passed", work.name, flush=True)


def release_package(base, package):
    sys.path.insert(0, str(src.parent / "tools/release"))
    import develop

    work = base / "Signed package"
    root = work / "Develop"
    (root / "bin").mkdir(parents=True)
    (root / "share/darktable").mkdir(parents=True)
    (root / "bin/libdarktable.dll").write_bytes(b"fixture")
    (root / "share/darktable/darktablerc").write_bytes(b"fixture")
    shutil.copy(helper, root / "bin/develop-update.exe")
    shutil.copy(base / "test.exe", root / "bin/Develop.exe")
    assets = work / "assets"
    assets.mkdir()
    shutil.copyfile(package, assets / name)
    for suffix in ("macos-arm64.dmg", "windows-x64-setup.exe", "macos-arm64-inventory.json",
                   "windows-x64-inventory.json", "macos-arm64-source.tar.gz", "windows-x64-source.tar.gz"):
        (assets / ("Develop-0.2.0-" + suffix)).write_bytes(b"fixture")
    (work / "latest.json").write_bytes(develop.manifest(assets, "0.2.0"))
    (assets / name).rename(work / name)
    subprocess.run(["openssl", "genpkey", "-algorithm", "ED25519", "-out", "test.pem"], cwd=work, check=True)
    key = subprocess.check_output(["openssl", "pkey", "-in", "test.pem", "-pubout", "-outform", "DER"],
                                  cwd=work)[-32:].hex()
    subprocess.run(["openssl", "pkeyutl", "-sign", "-rawin", "-inkey", "test.pem", "-in", "latest.json",
                    "-out", "latest.json.sig"], cwd=work, check=True)
    subprocess.run([root / "bin/Develop.exe", key], cwd=work, check=True, timeout=300)
    assert not list(work.glob(".Develop-update-*"))
    print("passed signed release ZIP staging", flush=True)


paths = {"escape": "Develop/../../outside", "absolute": "/outside", "drive": "C:/outside",
         "ads": "Develop/file:stream", "device": "Develop/NUL.txt", "dot": "Develop/file.",
         "collision": "Develop/bin/DEVELOP.EXE", "other": "Other/bin/app.exe"}
with tempfile.TemporaryDirectory(prefix="Develop updates ") as directory:
    base = Path(directory)
    compile_tests(base)
    for test in ("stage", "schema", "type", "float", "duplicate", "size", "filename", "extra",
                 "uppercase", "downgrade", "hash", "short", "long", "offline", "cancel", "link",
                 "binary", "missing", "layout", *paths, "apply", "rollback"):
        case(base, test)
    case(base, "apply", installed=True)
    if len(sys.argv) == 3:
        release_package(base, Path(sys.argv[2]))
