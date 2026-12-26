# SPDX-License-Identifier: GPL-3.0-or-later
"""Make an installed Develop app relocatable and verify the extracted archive."""

import argparse
from collections import deque
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess

IDENTIFIER = "com.cailloumalade.develop"
SYSTEM = ("/System/Library/", "/usr/lib/")
MACH = {bytes.fromhex(value) for value in
        ("cffaedfe", "cefaedfe", "feedfacf", "feedface", "cafebabe", "bebafeca", "cafebabf", "bfbafeca")}
LOADS = {"LC_LOAD_DYLIB", "LC_LOAD_WEAK_DYLIB", "LC_REEXPORT_DYLIB",
         "LC_LOAD_UPWARD_DYLIB", "LC_LAZY_LOAD_DYLIB"}


def run(*args):
    return subprocess.check_output(args, text=True, stderr=subprocess.STDOUT).strip()


def binaries(app):
    for path in sorted(app.rglob("*")):
        if path.is_symlink():
            target = path.resolve(strict=True)
            if not target.is_relative_to(app) or os.path.isabs(os.readlink(path)):
                raise ValueError(f"non-portable link {path}")
        elif path.is_file():
            with path.open("rb") as file:
                if file.read(4) in MACH:
                    yield path


def commands(output):
    # Parse load commands instead of otool -L, which conflates the dylib's
    # own ID with the libraries it loads. Paths may contain spaces.
    loads, rpaths, identifier = [], [], None
    kind = None
    for line in output.splitlines():
        fields = line.strip().split(" ", 1)
        if len(fields) != 2:
            continue
        field, value = fields
        if field == "cmd":
            kind = value
        if field not in ("name", "path"):
            continue
        value = re.sub(r" \(offset \d+\)$", "", value)
        if kind in LOADS:
            loads.append(value)
        elif kind == "LC_RPATH":
            rpaths.append(value)
        elif kind == "LC_ID_DYLIB":
            identifier = value
    return loads, rpaths, identifier


def os_version(value):
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+){0,2}", value):
        raise ValueError(f"invalid macOS version {value!r}")
    parts = tuple(map(int, value.split(".")))
    return parts + (0,) * (3 - len(parts))


def inspect(path, minimum=None):
    output = run("otool", "-arch", "arm64", "-l", path)
    if minimum is not None:
        versions = re.findall(r"^\s*minos\s+(\S+)", output, re.MULTILINE)
        if len(versions) != 1 or os_version(versions[0]) > os_version(minimum):
            raise ValueError(f"{path} requires {versions}, bundle declares macOS {minimum}")
    return commands(output)


def expand(name, parent, executable):
    return Path(name.replace("@loader_path", str(parent)).replace("@executable_path", str(executable)))


def digest(path):
    with path.open("rb") as file:
        checksum = hashlib.sha256()
        for chunk in iter(lambda: file.read(1024 * 1024), b""):
            checksum.update(chunk)
        return checksum.digest()


def relocate(app, prefix):
    contents = app / "Contents"
    lib = contents / "Resources/lib"
    executable = contents / "MacOS"
    work = deque((file, file) for file in binaries(app))
    origins = {}
    inputs = {}
    evidence = os.getenv("DEVELOP_EVIDENCE")
    notices = contents / "Resources/Notices"
    notices.mkdir()
    while work:
        path, original = work.popleft()
        if evidence:
            inputs[path.relative_to(app).as_posix()] = digest(path).hex()
        loads, rpaths, identifier = inspect(path)
        flags = []
        if identifier:
            flags.extend(("-id", "@rpath/" + path.name))
        for directory in dict.fromkeys(rpaths):
            flags.extend(("-delete_rpath", directory))
        for name in dict.fromkeys(loads):
            if name.startswith(SYSTEM):
                continue
            leaf = Path(name).name
            if evidence and "x265" in name.lower():
                raise ValueError(f"forbidden dependency {name}")
            if name.startswith("@rpath/"):
                tail = name[len("@rpath/"):]
                options = [expand(d, original.parent, executable) / tail for d in rpaths]
            else:
                options = [expand(name, original.parent, executable)]
            options.extend([original.parent / leaf, lib / "darktable" / leaf,
                            prefix / "lib" / leaf, lib / leaf])
            source = next((p for p in options if p.is_absolute() and p.is_file()), None)
            if source is None:
                raise RuntimeError(f"{original} cannot resolve {name} in {options}")
            resolved = source.resolve(strict=True)
            if resolved.is_relative_to(app):
                dest = resolved
            elif resolved.is_relative_to(prefix):
                if evidence and leaf.startswith("libheif."):
                    resolved = (Path(evidence) / "runtime" / leaf).resolve(strict=True)
                dest = lib / leaf
                if dest not in origins:
                    if dest.exists() and digest(dest) != digest(resolved):
                        raise ValueError(f"conflicting library {dest}")
                    if not dest.exists():
                        shutil.copyfile(resolved, dest)
                        dest.chmod(0o755)
                        work.append((dest, resolved))
                    origins[dest] = resolved
                    relative = resolved.relative_to(prefix) if resolved.is_relative_to(prefix) else None
                    if relative and relative.parts[0] == "Cellar" and len(relative.parts) >= 3:
                        formula = prefix.joinpath(*relative.parts[:3])
                        for pattern in ("LICENSE*", "COPYING*", "NOTICE*"):
                            for notice in formula.glob(pattern):
                                if notice.is_file():
                                    folder = notices / formula.parent.name
                                    folder.mkdir(exist_ok=True)
                                    shutil.copyfile(notice, folder / notice.name)
                elif origins[dest] != resolved and digest(origins[dest]) != digest(resolved):
                    raise ValueError(f"two different libraries named {leaf}")
            else:
                raise ValueError(f"unknown library origin {resolved}")
            target = "@loader_path/" + os.path.relpath(dest, start=path.parent)
            if name != target:
                flags.extend(("-change", name, target))
        if flags:
            path.chmod(path.stat().st_mode | 0o200)
            run("install_name_tool", *flags, path)
    if evidence:
        (Path(evidence) / "originals.json").write_text(json.dumps(inputs))
    print(f"Resolved {len(origins)} external libraries")


def prepare(app):
    if app.name != "Develop.app" or app.parent.name != "package":
        raise ValueError("only prepare the newly staged application")
    contents = app / "Contents"
    plist = contents / "Info.plist"
    with plist.open("rb") as file:
        info = plistlib.load(file)
    info.update(CFBundleIdentifier=IDENTIFIER, CFBundleName="Develop", CFBundleDisplayName="Develop",
                CFBundleVersion=os.environ["GITHUB_RUN_NUMBER"], CFBundleSignature="????",
                LSMinimumSystemVersion=os.environ["MACOSX_DEPLOYMENT_TARGET"],
                NSHighResolutionCapable=True, DevelopSourceRevision=os.environ["GITHUB_SHA"])
    if "DEVELOP_UPDATE_VERSION" in os.environ:
        info["CFBundleShortVersionString"] = os.environ["DEVELOP_UPDATE_VERSION"]
    with plist.open("wb") as file:
        plistlib.dump(info, file)
    icons = app.parent / "Develop.iconset"
    icons.mkdir()
    for size in (16, 32, 128, 256, 512):
        for scale in (1, 2):
            pixels = str(size * scale)
            suffix = "@2x" if scale == 2 else ""
            run("rsvg-convert", "-w", pixels, "-h", pixels, "-o",
                icons / f"icon_{size}x{size}{suffix}.png", "data/pixmaps/develop.svg")
    run("iconutil", "-c", "icns", icons, "-o", contents / "Resources/Icons.icns")
    relocate(app, Path(run("brew", "--prefix")).resolve())
    if "DEVELOP_EVIDENCE" in os.environ:
        run("python3", "tools/release/compliance.py", "stage", app, os.environ["DEVELOP_EVIDENCE"],
            os.environ["DEVELOP_BASE"], os.environ["GITHUB_SHA"])
    for path in binaries(app):
        run("codesign", "--force", "--sign", "-", "--timestamp=none", path)
    run("codesign", "--force", "--sign", "-", "--timestamp=none", app)


def verify(app):
    contents = app / "Contents"
    resources = contents / "Resources"
    with (contents / "Info.plist").open("rb") as file:
        info = plistlib.load(file)
    if (info["CFBundleIdentifier"] != IDENTIFIER or info["DevelopSourceRevision"] != os.environ["GITHUB_SHA"]
            or info["CFBundleExecutable"] != "darktable"):
        raise ValueError("the bundle identity does not match this build")
    if os.environ.get("DEVELOP_UPDATE_PUBLIC_KEY_HEX"):
        if (not os.environ.get("DEVELOP_UPDATE_VERSION")
                or info.get("CFBundleShortVersionString") != os.environ["DEVELOP_UPDATE_VERSION"]
                or not os.access(contents / "MacOS/develop-update", os.X_OK)):
            raise ValueError("update-enabled bundle requires its matching version and restart helper")
    for name in ("darktable", "darktable-cli", "darktable-cltest"):
        if not os.access(contents / "MacOS" / name, os.X_OK):
            raise RuntimeError(f"missing executable {name}")
    for name in ("LICENSE", "AUTHORS", "Icons.icns", "lib/darktable/libdarktable.dylib",
                 "share/darktable/themes/develop.css", "share/darktable/themes/chunk-studio.css",
                 "share/darktable/themes/darktable.css", "share/darktable/themes/chunk-fonts.css",
                 "share/darktable/pixmaps/develop.svg", "share/darktable/pixmaps/develop-wordmark.svg",
                 "share/darktable/ai_models.json", "share/darktable/ort_gpu.json",
                 "share/darktable/darktablerc", "etc/gtk-3.0/gtk.immodules", "etc/gtk-3.0/loaders.cache"):
        path = resources / name
        if not path.is_file() or not path.stat().st_size:
            raise ValueError(f"missing resource {name}")
    for name in ("albums", "workflow", "cursors", "modulegroups", "snapshots", "export"):
        if not list((resources / "lib/darktable/plugins/lighttable").glob(f"*{name}.*")):
            raise ValueError(f"missing module {name}")
    for name in ("developcolor", "developcurve", "developdetail", "developlayer", "developlevels",
                 "developenhance"):
        if not any(p.is_file() and p.stat().st_size
                   for p in (resources / "lib/darktable/plugins").glob(f"*{name}.*")):
            raise ValueError(f"missing processing module {name}")

    run("codesign", "--verify", "--deep", "--strict", "--verbose=2", app)
    if "Signature=adhoc" not in run("codesign", "-d", "--verbose=4", app):
        raise ValueError("expected an ad-hoc signature")
    binaries_found = set(binaries(app))
    if contents / "MacOS/darktable" not in binaries_found:
        raise ValueError("main executable missing from Mach-O set")
    for path in binaries_found:
        run("lipo", path, "-verify_arch", "arm64")
        run("codesign", "--verify", "--strict", path)
        loads, rpaths, identifier = inspect(path, info["LSMinimumSystemVersion"])
        if rpaths or (identifier and not identifier.startswith("@rpath/")):
            raise ValueError(f"unexpected install name or search path in {path}")
        for name in loads:
            if name.startswith(SYSTEM):
                continue
            if not name.startswith("@loader_path/"):
                raise ValueError(f"non-relocatable load in {path}: {name}")
            dest = expand(name, path.parent, contents / "MacOS").resolve(strict=True)
            if dest not in binaries_found:
                raise ValueError(f"unbundled load in {path}: {name}")
    print(f"Verified {len(binaries_found)} arm64 Mach-O files, dependencies and ad-hoc signatures")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("app", type=Path)
    parser.add_argument("--prepare", action="store_true")
    args = parser.parse_args()
    if os.getenv("GITHUB_ACTIONS") == "true" and not os.getenv("DEVELOP_EVIDENCE"):
        parser.error("release dependency evidence is required in GitHub Actions")
    app = args.app.resolve(strict=True)
    try:
        if args.prepare:
            prepare(app)
        else:
            verify(app)
    except subprocess.CalledProcessError as error:
        print(error.stdout)
        raise


if __name__ == "__main__":
    main()
