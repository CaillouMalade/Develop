# SPDX-License-Identifier: GPL-3.0-or-later
"""Prepare disposable release checkouts and validate the public asset set."""

import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tarfile
import tempfile

PLATFORMS = {"macos-arm64": "dmg", "windows-x64": "zip"}
MODULES = ("rawspeed", "whereami", "OpenCL", "libxcf")
CONFIG = Path("data/darktableconfig.xml.in")


def sha(path):
    with path.open("rb") as stream:
        digest = hashlib.sha256()
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
        return digest.hexdigest()


def version(tag, key):
    if not re.fullmatch(r"v(?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){2}", tag):
        raise ValueError("expected stable vX.Y.Z")
    if not re.fullmatch("[0-9a-fA-F]{64}", key) or not int(key, 16):
        raise ValueError("missing or invalid Ed25519 public key")
    return tag[1:]


def sanitize(data):
    for field in (b"id", b"secret"):
        pattern = (rb"(<name>plugins/imageio/storage/gphoto/" + field
                   + rb"</name>\s*<type>string</type>\s*<default>)[^<]*(</default>)")
        data, count = re.subn(pattern, rb"\1\2", data)
        if count != 1:
            raise ValueError("unexpected OAuth configuration")
    if b"googleusercontent.com" in data:
        raise ValueError("unexpected Google client")
    return data


def source(out, revision):
    def git(*args):
        return subprocess.check_output(["git", *args])

    if git("rev-parse", "HEAD").decode().strip() != revision:
        raise ValueError("wrong release checkout")
    if git("status", "--porcelain", "--untracked-files=no").decode().splitlines() not in ([], [" M " + CONFIG.as_posix()]):
        raise ValueError("expected only the OAuth redaction")
    if sanitize(CONFIG.read_bytes()) != CONFIG.read_bytes():
        raise ValueError("unsanitized source")
    with tarfile.open(out, "x:gz") as archive:
        for folder in [Path("."), *(Path("src/external") / mod for mod in MODULES)]:
            if folder != Path("."):
                expected = git("rev-parse", "HEAD:" + folder.as_posix())
                if git("-C", folder, "rev-parse", "HEAD") != expected:
                    raise ValueError(f"wrong gitlink {folder}")
            for entry in git("-C", folder, "ls-files", "-s", "-z").split(b"\0"):
                if not entry or entry.startswith(b"160000 "):
                    continue
                meta, name = entry.split(b"\t", 1)
                path = folder / name.decode()
                info = archive.gettarinfo(str(path), "Develop/" + path.as_posix())
                info.uid = info.gid = 0
                info.uname = info.gname = ""
                if meta.startswith(b"100755"):
                    info.mode = 0o755
                if info.isfile():
                    with path.open("rb") as stream:
                        archive.addfile(info, stream)
                else:
                    archive.addfile(info)


def handoff(folder, v, revision, lock):
    if not re.fullmatch("[a-f0-9]{40}", revision):
        raise ValueError("invalid revision")
    base = f"Develop-{v}-windows-x64"
    names = {base + suffix for suffix in (".zip", "-setup.exe", "-inventory.json", "-source.tar.gz")}
    if {path.name for path in folder.iterdir()} != names:
        raise ValueError("expected exactly four Windows assets")
    hashes = {}
    for name in sorted(names):
        path = folder / name
        if path.is_symlink() or not path.is_file() or not 0 < path.stat().st_size < 2**31:
            raise ValueError("invalid Windows asset")
        hashes[name] = sha(path)
    report = json.loads((folder / (base + "-inventory.json")).read_bytes())
    if (report.pop("revision") != revision or not report.pop("files")
            or report != lock or lock.get("approved") is not True):
        raise ValueError("wrong or unapproved Windows inventory")
    print(f"Build v{v} at `{revision}` on the approved Apple Silicon Mac through T3.")
    print("Keep the DMG, inventory and source archive for independent review with these Windows files.")
    print("\n```")
    for name, digest in hashes.items():
        print(f"{digest}  {name}")
    print("```")


def manifest(folder, v):
    assets = {}
    names = {f"Develop-{v}-windows-x64-setup.exe"}
    for platform, ext in PLATFORMS.items():
        base = f"Develop-{v}-{platform}"
        path = folder / f"{base}.{ext}"
        names.update((path.name, base + "-inventory.json", base + "-source.tar.gz"))
        assets[platform] = dict(name=path.name, size=path.stat().st_size, sha256=sha(path))
    if {p.name for p in folder.iterdir()} != names:
        raise ValueError("incomplete or unexpected release assets")
    for path in folder.iterdir():
        if path.is_symlink() or not path.is_file() or not 0 < path.stat().st_size < 2**31:
            raise ValueError(f"invalid release file {path}")
    return (json.dumps(dict(schema=1, version=v, assets=assets), separators=(",", ":")) + "\n").encode()


def verify(data, signature, key):
    if len(signature) != 64:
        raise ValueError("expected raw Ed25519 signature")
    with tempfile.TemporaryDirectory() as tmp:
        pub, msg, sig = (Path(tmp) / name for name in ("pub", "msg", "sig"))
        pub.write_bytes(bytes.fromhex("302a300506032b6570032100" + key))
        msg.write_bytes(data)
        sig.write_bytes(signature)
        subprocess.run(["openssl", "pkeyutl", "-verify", "-pubin", "-keyform", "DER",
                        "-inkey", pub, "-rawin", "-in", msg, "-sigfile", sig], check=True)


if __name__ == "__main__":
    command, *args = sys.argv[1:]
    key = os.environ["DEVELOP_UPDATE_PUBLIC_KEY_HEX"]
    v = version(os.environ["RELEASE_TAG"], key)
    if os.getenv("GITHUB_ACTIONS") == "true" and key != Path(__file__).with_name(
            "update-public-key.hex").read_text().strip():
        raise ValueError("build key differs from pinned public key")
    if command == "version":
        print(v)
    elif command == "handoff":
        handoff(Path(args[0]), v, os.environ["GITHUB_SHA"],
                json.loads(Path(__file__).with_name("windows-x64.json").read_bytes()))
    elif command == "newer":
        for tag in Path(args[0]).read_text().splitlines():
            if re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+", tag):
                if tuple(map(int, tag[1:].split("."))) >= tuple(map(int, v.split("."))):
                    raise ValueError("release would roll back or duplicate a stable version")
    elif command == "prepare":
        if os.environ.get("GITHUB_ACTIONS") != "true" or Path.cwd() != Path(os.environ["GITHUB_WORKSPACE"]).resolve():
            raise ValueError("prepare only in a disposable Actions checkout")
        CONFIG.write_bytes(sanitize(CONFIG.read_bytes()))
        source(Path(args[0]), os.environ["GITHUB_SHA"])
    elif command == "cache":
        cache = Path(args[0]).read_text().splitlines()
        for name, value in (("DEVELOP_UPDATE_VERSION", v), ("DEVELOP_UPDATE_PUBLIC_KEY_HEX", key)):
            if f"{name}:STRING={value}" not in cache or f"{name}:UNINITIALIZED={value}" in cache:
                raise ValueError(f"missing CMake integration for {name}")
    elif command in ("manifest", "verify"):
        folder = Path(args[0])
        data = manifest(folder, v)
        if command == "verify":
            verify(data, Path("latest.json.sig").read_bytes(), key)
        Path("latest.json").write_bytes(data)
        Path("SHA256SUMS").write_text("".join(f"{sha(p)}  {p.name}\n" for p in sorted(folder.iterdir())))
    else:
        raise ValueError(command)
