# SPDX-License-Identifier: GPL-3.0-or-later
"""Match staged files to reviewed inputs and ship their notices and source."""

import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

from develop import CONFIG, MODULES, PLATFORMS, sanitize, sha


def candidates(app, prefix):
    """Index actual package-manager files for offline review, without authorizing them."""
    owners = {}
    names = {p.name.lower() for p in app.rglob("*") if p.is_file()}

    def add(path, package):
        if path.name.lower() in names and path.is_file():
            owners.setdefault(sha(path), set()).add(package)

    if (prefix / "Cellar").is_dir():
        for keg in (prefix / "Cellar").glob("*/*"):
            for path in keg.rglob("*"):
                add(path, keg.relative_to(prefix / "Cellar").as_posix())
    else:
        db = prefix.parent / "var/lib/pacman/local"
        if not db.is_dir():
            raise ValueError("expected Homebrew or UCRT64 prefix")
        for manifest in db.glob("mingw-w64-ucrt-x86_64-*/files"):
            for entry in manifest.read_text(encoding="utf-8").splitlines():
                if entry.startswith("ucrt64/") and not entry.endswith("/"):
                    add(prefix.parent / entry, manifest.parent.name)
    for path in sorted(app.rglob("*")):
        if path.is_file():
            digest = sha(path)
            print(json.dumps(dict(path=path.relative_to(app).as_posix(), sha256=digest,
                                  candidates=sorted(owners.get(digest, ())))))


RELEASE_WORKFLOW = Path(".github/workflows/develop-release.yml")


def check_source(path):
    with tarfile.open(path, "r:gz") as source:
        names = {name.removeprefix("Develop/") for name in source.getnames()}
        if not {"CMakeLists.txt", "LICENSE", "AUTHORS", "tools/release/prepare.sh",
                RELEASE_WORKFLOW.as_posix()} <= names:
            raise ValueError("incomplete project source")
        workflow = "Develop/" + RELEASE_WORKFLOW.as_posix()
        members = [m for m in source.getmembers() if m.name == workflow]
        expected = Path(__file__).resolve().parents[2] / RELEASE_WORKFLOW
        if (len(members) != 1 or not members[0].isfile()
                or source.extractfile(members[0]).read() != expected.read_bytes()):
            raise ValueError("wrong release workflow")
        for module in MODULES:
            if not any(name.startswith(f"src/external/{module}/") for name in names):
                raise ValueError(f"missing {module} source")
        xml = source.extractfile("Develop/" + CONFIG.as_posix()).read()
        if sanitize(xml) != xml:
            raise ValueError("unredacted source")


def check_name(name):
    if not re.fullmatch(r"[a-zA-Z0-9_+.-]+", name) or name in (".", "..") or re.search("x26[45]", name, re.I):
        raise ValueError(f"invalid or forbidden component {name}")


def evidence(root, lock):
    validate_packs(root, lock)
    for name, record in lock["components"].items():
        if not record["review"].strip() or record["compatible"] is not True:
            raise ValueError(f"unreviewed component {name}")


def validate_packs(root, lock):
    """Check actual archive contents. This alone never authorizes release staging."""
    components = lock["components"]
    if "libheif" not in components or not lock["project"]:
        raise ValueError("missing codec or project inventory")
    for name, record in components.items():
        check_name(name)
        if (not all(record[k].strip() for k in ("version", "license", "origin"))
                or type(record["patches"]) is not list
                or "x265" in record["origin"].lower() or "GPL-2.0-only" in record["license"]):
            raise ValueError(f"invalid component {name}")
        pack = root / (name + ".zip")
        if sha(pack) != record["sha256"]:
            raise ValueError(f"wrong source pack for {name}")
        with zipfile.ZipFile(pack) as bundle:
            entries = [p for p in bundle.infolist() if not p.is_dir()]
            names = {p.filename for p in entries}
            if (len(entries) != len(names) or not {"LICENSE", "NOTICE", "build.sh"} <= names
                    or not any(p.filename.startswith("source/") and p.file_size for p in entries)
                    or {n for n in names if n.startswith("patches/")} != set(record["patches"])
                    or bundle.testzip() is not None):
                raise ValueError(f"incomplete source pack for {name}")
            if name == "mac15-sdk":
                from mac15.validate import validate
                validate(bundle, lock)
            for item in entries:
                path = item.filename
                if (path.startswith("/") or "\\" in path or ".." in path.split("/") or ":" in path
                        or (item.external_attr >> 16) & 0o170000 == 0o120000):
                    raise ValueError(f"unsafe pack entry {path}")
                if path in ("LICENSE", "NOTICE", "build.sh", *record["patches"]):
                    if not bundle.read(item).strip():
                        raise ValueError(f"empty {path}")
                if path.startswith("runtime/") and name != "mac15-sdk":
                    leaf = path[8:]
                    check_name(leaf)
                    if name != "libheif" or not re.fullmatch(r"(?:libheif[-.0-9]*\.(?:dll|dylib)|libkvazaar(?:10|12)\.dll)", leaf):
                        raise ValueError(f"unexpected codec {leaf}")
                    if record["files"].get(leaf) != hashlib.sha256(bundle.read(item)).hexdigest():
                        raise ValueError("codec does not match inventory")
            if name == "libheif" and not any(n.startswith("runtime/libheif") for n in names):
                raise ValueError("missing libheif runtime")
            if name == "libheif" and {n[8:] for n in names if n.startswith("runtime/")} != set(record["files"]):
                raise ValueError("incomplete codec pack")


def fetch(root, platform):
    lockfile = Path(__file__).with_name(platform + ".json")
    if not lockfile.is_file():
        raise ValueError(f"missing reviewed dependency lock {lockfile.name}, see dev-doc/develop/Release.md")
    lock = json.loads(lockfile.read_bytes())
    root.mkdir()
    shutil.copyfile(lockfile, root / "lock.json")
    for name, record in lock["components"].items():
        check_name(name)
        url = record["url"]
        if not url.startswith("https://"):
            raise ValueError("expected HTTPS source pack")
        with urllib.request.urlopen(url, timeout=120) as response, (root / (name + ".zip")).open("xb") as dst:
            shutil.copyfileobj(response, dst)
    evidence(root, lock)
    with zipfile.ZipFile(root / "libheif.zip") as bundle:
        for path in bundle.namelist():
            if path.startswith("runtime/") and not path.endswith("/"):
                bundle.extract(path, root)
    if not (root / "runtime").is_dir():
        raise ValueError("missing x265-free codec")


def inventory(app, lock, originals):
    owners = {}
    for name, record in lock["components"].items():
        for path, digest in record["files"].items():
            if path in owners or not re.fullmatch("[a-f0-9]{64}", digest):
                raise ValueError(f"ambiguous or invalid input {path}")
            owners[path] = (name, digest)
    files = {}
    project = set(lock["project"])
    for path in sorted(app.rglob("*")):
        if not path.is_file():
            continue
        rel = path.relative_to(app).as_posix()
        if re.search("x26[45]", rel, re.I):
            raise ValueError(f"forbidden payload {rel}")
        digest = sha(path)
        original = originals.get(rel, digest)
        if rel.endswith("/darktablerc") and re.search(
                rb"(?m)^[ \t]*plugins/imageio/storage/gphoto/(id|secret)[ \t]*=[ \t]*\S", path.read_bytes()):
            raise ValueError("inherited Google client in defaults")
        if rel in project:
            if path.suffix.lower() in (".dll", ".exe", ".so", ".dylib") and not (
                    rel.startswith(("lib/darktable/", "Contents/Resources/lib/darktable/"))
                    or re.fullmatch(r"bin/(Develop|develop-update|darktable(?:-[a-z-]+)?|libdarktable)\.(exe|dll)", rel)):
                raise ValueError(f"external binary classified as project code {rel}")
            project.remove(rel)
            owner = "Develop"
        else:
            key = path.name if path.name in lock["components"]["libheif"]["files"] else rel
            owner, expected = owners.pop(key, (None, None))
            if original != expected:
                raise ValueError(f"unknown or changed input {rel} {original}")
        files[rel] = dict(component=owner, sha256=digest, original=original)
    if owners or project or not files or not any(f["component"] == "libheif" for f in files.values()):
        raise ValueError(f"missing reviewed inputs {list(owners) + sorted(project)}")
    return files


def _source_member(info):
    # Local builds must not embed the builder's account in tar headers.
    info.uid = info.gid = 0
    info.uname = info.gname = ""
    return info


def stage(app, root, base, revision):
    check_source(root.parent / "Develop.tar.gz")
    lock = json.loads((root / "lock.json").read_bytes())
    evidence(root, lock)
    if app.suffix != ".app" and "inno-setup" not in lock["components"]:
        raise ValueError("missing installer source and notices")
    origins = root / "originals.json"
    originals = json.loads(origins.read_bytes()) if origins.exists() else {}
    files = inventory(app, lock, originals)
    resources = app / "Contents/Resources" if app.suffix == ".app" else app
    notices = resources / "Notices/Reviewed"
    notices.mkdir(parents=True)
    report = Path(str(base) + "-inventory.json")
    report.write_text(json.dumps(dict(revision=revision, files=files, **lock), indent=2), encoding="utf-8")
    shutil.copyfile(report, notices / "inventory.json")
    with tarfile.open(str(base) + "-source.tar.gz", "x:gz") as archive:
        archive.add(root.parent / "Develop.tar.gz", "Develop.tar.gz", filter=_source_member)
        archive.add(report, "inventory.json", filter=_source_member)
        for name in lock["components"]:
            pack = root / (name + ".zip")
            archive.add(pack, pack.name, filter=_source_member)
            with zipfile.ZipFile(pack) as bundle:
                for item in ("LICENSE", "NOTICE"):
                    bundle.extract(item, notices / name)


def roundtrip(cli, folder, profile="full"):
    if profile not in ("full", *PLATFORMS):
        raise ValueError("unknown HEIC profile")
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/tests"))
    from develop_smoke import isolated
    env = isolated(folder)

    def render(src, dst, module, **settings):
        options = []
        for key, value in settings.items():
            options.extend(["--conf", f"plugins/imageio/format/heif/{key}={value}"])
        subprocess.run([cli, folder / src, folder / dst, "--out-ext", module, "--apply-custom-presets", "false",
                        "--core", "--configdir", folder / "config", "--cachedir", folder / "cache",
                        "--tmpdir", folder / "tmp", "--library", ":memory:", "--disable-opencl", *options],
                       check=True, timeout=240, env=env, cwd=folder)

    render("render-one.png", "codec", "heif", bitdepth=8, subsample=3, compression_type=1, quality=50)
    render("codec.heic", "decoded", "png")
    if (folder / "decoded.png").read_bytes()[:24] != (folder / "render-one.png").read_bytes()[:24]:
        raise ValueError("HEIC round trip failed")

    # Check the HEVC configuration record, since a successful export can
    # still have reduced bit depth or chroma resolution.
    for depth in ((8,) if profile == "macos-arm64" else (8, 10, 12)):
        for subsample, lossy, chroma in ((3, 1, 1), (2, 1, 2), (1, 1, 3), (0, 0, 3)):
            name = f"heic-{depth}-{subsample}"
            try:
                render("render-one.png", name, "heif", bitdepth=depth, subsample=subsample,
                       compression_type=lossy, quality=50)
            except subprocess.CalledProcessError as error:
                if (error.returncode != 1 or profile == "full" or chroma == 1
                        or (folder / (name + ".heic")).exists()):
                    raise
                print(f"{name} unsupported, no substituted output")
                continue
            data = (folder / (name + ".heic")).read_bytes()
            start = data.index(b"hvcC") + 4
            config = data[start:start + 23]
            if (len(config) != 23 or config[0] != 1 or config[16] & 3 != chroma
                    or 8 + (config[17] & 7) != depth or 8 + (config[18] & 7) != depth):
                raise ValueError(f"unexpected HEVC depth or chroma in {name}")


if __name__ == "__main__":
    command, *args = sys.argv[1:]
    if command == "fetch" and args[1] in PLATFORMS:
        fetch(Path(args[0]), args[1])
    elif command == "candidates":
        candidates(*map(Path, args))
    elif command == "stage":
        stage(*map(Path, args[:3]), args[3])
    elif command == "roundtrip":
        roundtrip(*map(Path, args[:2]), *args[2:])
    else:
        raise ValueError(command)
