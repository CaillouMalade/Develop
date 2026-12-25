# SPDX-License-Identifier: GPL-3.0-or-later
"""Create a version-neutral candidate SDK from audited Mac prefixes and relocated files."""
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import sys
import zipfile

KIT = "mac15-sdk"
MARK = b"@DEVELOP_SDK_ROOT@"
PREFIXES = ("gtk15/prefix", "gtk15/protocol", "next/ort-prefix", "next/tiff",
            "next/imaging/prefix", "next/support/prefix", "next/support2/prefix", "next/magick/prefix",
            "next/media/prefix", "target15/abi8/prefix", "target15/deps1/prefix",
            "target15/leaves1/prefix", "target15/deps1/openssl-3.6.2")

# leaves1 also has a libjpeg-turbo for ABI 62, which nothing links. Its headers
# would shadow those in abi8, which match the bundled libjpeg.8.dylib
UNUSED = re.compile(r"target15/leaves1/prefix/(?:include/(?:jconfig|jerror|jmorecfg|jpeglib|turbojpeg)\.h"
                    r"|lib/pkgconfig/lib(?:turbo)?jpeg\.pc|lib/cmake/libjpeg-turbo/.*)")


def sha(data):
    return hashlib.sha256(data).hexdigest()


FALLBACK = "Contents/Resources/share/icons/hicolor/index.theme"
HISTORICAL = "Contents/Resources/Supplemental Notices/hicolor-icon-theme/"
NOTES = "Contents/Resources/Attribution/NOTES.md"


def current_notes(data):
    lines = data.decode().splitlines(keepends=True)
    for i, line in enumerate(lines):
        if line.startswith("Hicolor 0.18 supplies"):
            lines[i] = ("Develop provides its own fallback icon index. Shared MIME XML grants GPL version 2 "
                        "or later. Zstandard offers BSD or GPL terms. See the component notices for "
                        "the BSD selection and additional code licenses.\n")
        elif line.startswith("* Dima Kudosh's difflib"):
            lines[i] = ("* The difflib 0.4.0 crate is an external workspace resolution input, absent "
                        "from the distributed archives and Mac target graphs. " + line[2:])
    return "".join(lines).encode()


def freeze(work, app, review, output):
    binaries = json.loads((review / "binaries.json").read_bytes())
    files = json.loads((review / "files.json").read_bytes())
    sources, runtime, project, links = {}, {}, {}, {}
    root = os.fsencode(work)
    with zipfile.ZipFile(output, "x") as archive:
        def add(name, data):
            if (b"/Users" + b"/") in data and not name.startswith("resources/"):
                raise ValueError(f"personal path in {name}")
            info = zipfile.ZipInfo(name)
            info.external_attr = 0o100644 << 16
            archive.writestr(info, data, compress_type=zipfile.ZIP_DEFLATED)

        for name, row in sorted(binaries.items()):
            if "component" not in row:
                project[name] = str(Path(row["input"]).relative_to("gtk15/native/macosx"))
                continue
            data = (app / name).read_bytes()
            original = (work / row["input"]).resolve(strict=True)
            if sha(data) != row["sha"] or sha(original.read_bytes()) != row["input_sha256"]:
                raise ValueError(name)
            runtime[name] = dict(sha256=row["sha"], original=row["input_sha256"])
            sources[original] = name
            add("runtime/" + name, data)
        # The app uses the VideoToolbox build of the same libheif headers.
        sources[(work / "next/media/prefix/lib/libheif.dylib").resolve(strict=True)] = \
            "Contents/Resources/lib/libheif.1.dylib"
        for prefix in PREFIXES:
            for part in ("include", "lib/pkgconfig", "share/pkgconfig", "lib/cmake", "lib/glib-2.0/include"):
                # CMake FindTIFF uses the C library. The optional upstream config also imports unused tiffxx.
                if prefix == "next/tiff" and part == "lib/cmake":
                    continue
                for path in sorted((work / prefix / part).rglob("*")):
                    if not path.is_file() or UNUSED.fullmatch(path.relative_to(work).as_posix()):
                        continue
                    data = path.read_bytes()
                    if MARK in data or b"\0" in data:
                        raise ValueError(path.name)
                    add("sdk/" + str(path.relative_to(work)), data.replace(root, MARK))
            for path in sorted((work / prefix / "lib").glob("*.dylib")):
                if path.resolve() in sources:
                    links[str(path.relative_to(work))] = sources[path.resolve()]
        for name, entry in sorted(files.items()):
            if name in binaries or name in ("Contents/_CodeSignature/CodeResources", "Contents/share"):
                continue
            data = (app / name).read_bytes()
            if sha(data) != entry["sha256"]:
                raise ValueError(name)
            if name.startswith(HISTORICAL):
                continue
            if name == FALLBACK:
                data = Path(__file__).with_name("index.theme").read_bytes()
            elif name == NOTES:
                data = current_notes(data)
            elif name == "Contents/Info.plist":
                info = plistlib.loads(data)
                for key in ("CFBundleVersion", "CFBundleShortVersionString", "DevelopSourceRevision"):
                    info.pop(key)
                info["CFBundleDisplayName"] = "Develop"
                data = plistlib.dumps(info)
            elif name == "Contents/Resources/PREVIEW.txt":
                data = (b"Develop for Apple Silicon. Ad hoc signature. No notarization. "
                        b"HEIC export requires even dimensions and full-range lossy 8-bit 4:2:0. "
                        b"See Attribution/CREDITS.txt and Attribution/NOTES.md.\n")
            add("resources/" + name, data)
        add("source/layout.json", json.dumps(dict(runtime=runtime, project=project, links=links),
                                              sort_keys=True, indent=1).encode())
        add("source/freeze.py", Path(__file__).read_bytes())
        add("source/index.theme", Path(__file__).with_name("index.theme").read_bytes())
        add("LICENSE", (app / "Contents/Resources/LICENSE").read_bytes())
        add("NOTICE", (app / "Contents/Resources/Attribution/CREDITS.txt").read_bytes()
            + b"\nSee all companion source packs, resources/Contents/Resources/Attribution, "
              b"Notices and Supplemental Notices for component-specific terms.\n")
        add("build.sh", b'#!/bin/bash\nset -eu\npython3 -B source/freeze.py "$@"\n')


if __name__ == "__main__":
    freeze(*(Path(x).resolve() for x in sys.argv[1:]))
