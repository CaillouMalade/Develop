# SPDX-License-Identifier: GPL-3.0-or-later
"""Package a UCRT64 install, check dependencies and smoke-test the extracted copy."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[2]
EXCLUDE = {"bin/darktable-rs-identify.exe", "share/darktable/tools/purge_nonexistent_images.bat"}
CA_SOURCE = "share/curl/curl-ca-bundle.crt"
CA_DEFAULT = "etc/ssl/certs/ca-bundle.crt"
# Part of every supported Windows. Do not look in System32 instead: build hosts
# also have the Visual C++ runtime and other optional software there.
WINDOWS_DLLS = frozenset(name + ".dll" for name in """
    advapi32 bcrypt bcryptprimitives comctl32 comdlg32 crypt32 d3d12 dbghelp directml dnsapi dwmapi
    dwrite dxgi gdi32 gdiplus hid imm32 iphlpapi kernel32 mscms msimg32 msvcrt ncrypt ntdll ole32
    oleaut32 opengl32 prntvpt psapi rpcrt4 secur32 setupapi shell32 shlwapi user32 userenv usp10
    version winmm wldap32 ws2_32 xmllite""".split()) | {"winspool.drv"}
# The GPL does not allow shipping Microsoft's runtime with the application, see
# https://www.gnu.org/licenses/gpl-faq.html#WindowsRuntimeAndGPL
VC_RUNTIME = re.compile(r"(?:atl|concrt|mfcm?|msvc[pr]|vcamp|vccorlib|vcomp|vcruntime)[0-9]\w*\.dll")
# loaded when AI is first used, so only this may need the Visual C++ runtime
ON_DEMAND = re.compile(r"onnxruntime\w*\.dll")
REQUIRED = (
    CA_SOURCE, CA_DEFAULT,
    "bin/Develop.exe", "bin/darktable-cli.exe", "bin/libdarktable.dll",
    "share/darktable/ai_models.json", "share/darktable/ort_gpu.json",
    "bin/onnxruntime.dll", "share/darktable/darktablerc", "share/darktable/pixmaps/develop.svg",
    "share/darktable/pixmaps/develop-wordmark.svg", "share/darktable/themes/chunk-studio.css",
    "share/darktable/themes/darktable.css", "share/darktable/themes/chunk-fonts.css",
    "share/darktable/themes/develop.css", "share/glib-2.0/schemas/gschemas.compiled",
    "lib/darktable/plugins/lighttable/libalbums.dll", "lib/darktable/plugins/lighttable/libworkflow.dll",
    "lib/darktable/plugins/lighttable/libcursors.dll", "lib/darktable/plugins/lighttable/libsnapshots.dll",
    "lib/darktable/plugins/lighttable/libmodulegroups.dll", "lib/darktable/plugins/lighttable/libexport.dll",
    "lib/darktable/plugins/libdevelopcolor.dll", "lib/darktable/plugins/libdevelopcurve.dll",
    "lib/darktable/plugins/libdevelopdetail.dll", "lib/darktable/plugins/libdeveloplayer.dll",
    "lib/darktable/plugins/libdeveloplevels.dll", "lib/darktable/plugins/libdevelopenhance.dll",
    "lib/darktable/views/libdarkroom.dll", "lib/darktable/views/liblighttable.dll",
    "lib/darktable/plugins/imageio/storage/libdisk.dll", "AUTHORS", "LICENSE", "REVISION",
    "Notices/MODIFICATIONS.txt",
)


def modifications(revision):
    notice = (ROOT / "packaging/windows/MODIFICATIONS.txt").read_bytes()
    if notice.count(b"@REVISION@") != 1 or not re.fullmatch("[0-9a-f]{40}", revision):
        raise ValueError("invalid Windows modification notice")
    return notice.replace(b"@REVISION@", revision.encode("ascii"))


def release_gtk(data, record):
    # The pinned unsigned GTK build embeds personal SVG export paths.
    if hashlib.sha256(data).hexdigest() != record["originalSha256"]:
        raise ValueError("unexpected GTK input")
    pe = struct.unpack_from("<I", data, 60)[0]
    if struct.unpack_from("<II", data, pe + 24 + 112 + 32) != (0, 0):
        raise ValueError("refusing to change a signed GTK library")

    def replace(match):
        return b'inkscape:export-filename="' + b"preview.svg".ljust(len(match[1])) + b'"'

    clean, count = re.subn(rb'inkscape:export-filename="(/home/[^"\0]+)"', replace, data)
    if (count != 6 or len(clean) != len(data) or b"/home/" in clean
            or hashlib.sha256(clean).hexdigest() != record["files"]["bin/libgtk-3-0.dll"]):
        raise ValueError("unexpected GTK resource metadata")
    return clean


def imports_of(files, prefix):
    """Inspect the GUI, CLI, GTK loaders and all dynamically loaded plugins."""
    for path in files:
        with path.open("rb") as fp:
            fp.seek(0x3c)
            fp.seek(struct.unpack("<I", fp.read(4))[0])
            if fp.read(6) != b"PE\0\0\x64\x86":
                raise ValueError(f"expected an x86-64 Windows binary in {path.name}")

    imports = set()
    for offset in range(0, len(files), 32):
        result = subprocess.check_output([prefix / "bin/objdump.exe", "-p", *files[offset:offset+32]],
                                         text=True, errors="replace")
        imports.update(re.findall(r"DLL Name:\s+(\S+)", result))
    if not imports:
        raise ValueError("no Windows imports found")
    return imports


def dependencies(app, prefix, collect=False):
    files = [p for p in app.rglob("*") if p.suffix.lower() in (".exe", ".dll")
             and p.relative_to(app).as_posix() not in EXCLUDE]
    for path in files:
        if VC_RUNTIME.fullmatch(path.name.lower()):
            raise ValueError(f"cannot redistribute {path.name}")
    on_demand = [p for p in files if ON_DEMAND.fullmatch(p.name.lower())]
    files = [p for p in files if p not in on_demand]
    optional = imports_of(on_demand, prefix) if on_demand else set()
    count = len(on_demand)
    extra = {}
    seen = set()
    while files:
        count += len(files)
        imports = imports_of(files, prefix)
        for name in imports:
            if VC_RUNTIME.fullmatch(name.lower()) or ON_DEMAND.fullmatch(name.lower()):
                raise ValueError(f"startup must not depend on {name}")
        imports |= {name for name in optional if not VC_RUNTIME.fullmatch(name.lower())}
        optional = set()
        files = []
        for name in sorted(imports):
            key = name.lower()
            if "DEVELOP_EVIDENCE" in os.environ and re.search("x26[45]", key):
                raise ValueError(f"forbidden dependency {name}")
            if key in seen or key.startswith(("api-ms-", "ext-ms-")):
                continue
            seen.add(key)
            if Path(name).name != name:
                raise ValueError(f"invalid import name {name}")
            if key in WINDOWS_DLLS or (app / "bin" / name).is_file():
                continue
            dep = prefix / "bin" / name
            if not collect or not dep.is_file() or dep.is_symlink():
                raise ValueError(f"unresolved import {name}")
            extra["bin/" + dep.name] = dep
            files.append(dep)
    print(f"Checked {count} x86-64 binaries and {len(seen)} imported libraries")
    return extra


def smoke_without_vc_runtime(app, out):
    """Run the smoke test as on a PC that never had the Visual C++ runtime."""
    copy = out / "No VC runtime"
    shutil.copytree(app, copy, copy_function=os.link)
    ort = copy / "bin/onnxruntime.dll"
    data = ort.read_bytes()
    # Build hosts have the runtime in System32. An import that does not exist
    # makes Windows refuse to load the library for the same reason.
    changed = data.replace(b"VCRUNTIME140.dll\0", b"NO_VCRUNTIME.dll\0")
    if changed == data:
        raise ValueError("expected ONNX Runtime to import the Visual C++ runtime")
    # break the hard link first, the packaged file must not change
    ort.unlink()
    ort.write_bytes(changed)
    subprocess.run([sys.executable, "-B", ROOT / "src/tests/develop_smoke.py",
                    copy / "bin/darktable-cli.exe", out / "No VC runtime test"], check=True)
    shutil.rmtree(copy, ignore_errors=True)


def notices(prefix, included):
    """Collect license files from the MSYS2 packages that own the bundled dependencies."""
    database = prefix.parent / "var/lib/pacman/local"
    if not database.is_dir():
        raise ValueError("the portable MSYS2 package database is required for notices")
    for manifest in sorted(database.glob("mingw-w64-ucrt-x86_64-*/files")):
        files = manifest.read_text(encoding="utf-8").splitlines()
        if not any(name.casefold() in included for name in files):
            continue
        for name in files:
            if name.startswith("ucrt64/share/licenses/") and not name.endswith("/"):
                path = (prefix.parent / name).resolve(strict=True)
                if not path.is_relative_to(prefix):
                    raise ValueError(f"invalid notice path in {manifest.parent.name}")
                yield name.removeprefix("ucrt64/share/licenses/"), path


def _write_payload_file(bundle, name, data):
    # UCRT64 libcurl resolves its default trust store relative to the executable.
    # Keep the share/curl copy for callers that explicitly set CURLOPT_CAINFO.
    if name == CA_SOURCE:
        bundle.writestr("Develop/" + CA_DEFAULT, data)
    bundle.writestr("Develop/" + name, data)


def package(install, prefix, onnx, out, revision):
    if not re.fullmatch("[0-9a-f]{40}", revision):
        raise ValueError("expected the full source commit ID")
    out.mkdir(parents=True, exist_ok=False)
    archive = out / f"Develop-Windows-x64-{revision}.zip"
    included = set()
    content = {p.relative_to(install).as_posix(): p for p in install.rglob("*") if p.is_file()}
    evidence = os.getenv("DEVELOP_EVIDENCE")
    if evidence:
        helper = install / "bin/develop-update.exe"
        for dll in imports_of([helper], prefix):
            if not dll.lower().startswith(("api-ms-", "ext-ms-")) and dll.lower() not in WINDOWS_DLLS:
                raise ValueError(f"non-system updater import {dll}")
        # CMake copies the stock codec's dependencies before substitution.
        for name in list(content):
            if re.fullmatch(r"bin/libx26[45][-0-9.]*\.dll", name, re.I):
                content.pop(name)
        for codec in (Path(evidence) / "runtime").glob("*.dll"):
            target = install / "bin" / codec.name
            shutil.copyfile(codec, target)
            content["bin/" + codec.name] = target
    extra = dependencies(install, prefix, collect=True)
    print("Adding transitive dependencies", sorted(extra))
    content.update(extra)
    with zipfile.ZipFile(archive, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as bundle:
        for name, path in sorted(content.items()):
            if path.is_symlink():
                raise ValueError(f"unexpected link {path.name}")
            if name in EXCLUDE:
                continue
            if path.suffix.lower() == ".jpg":
                if not re.fullmatch(r"share/darktable/(pixmaps/splashscreen-0[1-4]|style/(thumb|image)-1)\.jpg", name):
                    raise ValueError(f"unexpected JPEG {name}")
                if path.read_bytes() != (ROOT / "data" / name.removeprefix("share/darktable/")).read_bytes():
                    raise ValueError(f"modified project artwork {name}")
            if not name.startswith(("bin/", "lib/", "share/")) or path.suffix.lower() in (
                    ".dbg", ".pdb", ".xmp", ".dtdata", ".db", ".log", ".dtmodel", ".onnx", ".dng"):
                raise ValueError(f"unexpected build input {name}")
            included.add("ucrt64/" + name.casefold())
            data = path.read_bytes()
            if evidence and name == "bin/libgtk-3-0.dll":
                lock = json.loads((Path(evidence) / "lock.json").read_bytes())
                data = release_gtk(data, lock["components"]["gtk3"])
            if path.name == "loaders.cache":
                data = re.sub(rb"(?m)^# LoaderDir = [^\n]+\n", b"", data)
                if re.search(rb'(?m)^"[A-Za-z]:', data):
                    raise ValueError("non-relocatable pixbuf loader")
            if path.suffix.lower() in (".dll", ".exe", ".cache"):
                # upstream help uses a literal example. The MSYS2 Rust packages
                # contain file!() paths from their public hosted CI builds.
                checked = data.lower().replace(b"c:/users/username/", b"")
                checked = checked.replace(b"c:\\users\\runneradmin\\.cargo\\registry\\", b"")
                for marker in ("c:/users/", "c:\\users\\", "/c/users/"):
                    if any(marker.encode(encoding) in checked for encoding in ("ascii", "utf-16le")):
                        raise ValueError(f"build paths in {name}, check the compiler prefix maps")
            if name == "bin/darktable.exe":
                name = "bin/Develop.exe"
            _write_payload_file(bundle, name, data)
        for name in ("LICENSE", "AUTHORS"):
            bundle.writestr("Develop/" + name, (ROOT / name).read_bytes())
        bundle.writestr("Develop/REVISION", revision + "\n")
        bundle.writestr("Develop/Notices/MODIFICATIONS.txt", modifications(revision))
        for name, path in notices(prefix, included):
            bundle.write(path, "Develop/Notices/" + name)
        with zipfile.ZipFile(onnx) as ort:
            for name in ("LICENSE", "ThirdPartyNotices.txt"):
                bundle.writestr("Develop/Notices/ONNXRuntime/" + name, ort.read(name))

    unpack = out / "Extracted app"
    with zipfile.ZipFile(archive) as bundle:
        if len(bundle.namelist()) != len(set(bundle.namelist())):
            raise ValueError("duplicate files in package")
        bundle.extractall(unpack)
    app = unpack / "Develop"
    if evidence:
        base = os.environ["DEVELOP_BASE"]
        subprocess.run([sys.executable, "-B", ROOT / "tools/release/compliance.py", "stage",
                        app, evidence, base, revision], check=True)
        with zipfile.ZipFile(base + ".zip", "x", compression=zipfile.ZIP_DEFLATED) as final:
            for path in sorted(app.rglob("*")):
                if path.is_file():
                    final.write(path, path.relative_to(unpack))
        with zipfile.ZipFile(base + ".zip") as final:
            final.extractall(out / "Final")
        app = out / "Final/Develop"
    for name in REQUIRED:
        if not (app / name).is_file() or not (app / name).stat().st_size:
            raise ValueError(f"missing resource {name}")
    if (app / CA_SOURCE).read_bytes() != (app / CA_DEFAULT).read_bytes():
        raise ValueError("inconsistent TLS trust stores")
    dependencies(app, prefix)
    subprocess.run([sys.executable, "-B", ROOT / "src/tests/develop_smoke.py",
                    app / "bin/darktable-cli.exe", out / "Synthetic test"], check=True)
    smoke_without_vc_runtime(app, out)
    if evidence:
        archive = Path(base + ".zip")
    with archive.open("rb") as fp:
        checksum = hashlib.file_digest(fp, "sha256").hexdigest()
    (out / (archive.name + ".sha256")).write_text(f"{checksum}  {archive.name}\n", encoding="ascii", newline="\n")
    print(archive.name, checksum)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("install", type=Path)
    parser.add_argument("ucrt64", type=Path)
    parser.add_argument("onnx_nupkg", type=Path)
    parser.add_argument("new_output_directory", type=Path)
    parser.add_argument("revision")
    args = parser.parse_args()
    package(args.install.resolve(strict=True), args.ucrt64.resolve(strict=True),
            args.onnx_nupkg.resolve(strict=True), args.new_output_directory.resolve(), args.revision)
