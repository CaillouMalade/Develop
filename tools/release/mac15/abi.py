# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify thin arm64 Mach-O load commands and strong imports before and after relocation."""
from collections import defaultdict
import os
from pathlib import Path
import re
import struct
import subprocess
import sys

# version of the bundled libjpeg.8.dylib. It refuses callers built for another one
JPEG = 80


def inspect(path):
    data = path.read_bytes()
    def word(index):
        return struct.unpack_from("<I", data, index)[0]
    if word(0) != 0xFEEDFACF or word(4) != 0x100000C:
        raise ValueError(f"expected thin arm64 {path.name}")
    pos = 32
    row = dict(loads=[], rpaths=[], id=None, compat=0, edges={})
    table = None
    floors = []
    for _ in range(word(16)):
        cmd = word(pos) & 0x7FFFFFFF
        end = pos + word(pos + 4)
        if end <= pos or end > len(data):
            raise ValueError(path.name)
        if cmd in (12, 13, 24, 28, 31, 32, 35):
            start = pos + word(pos + 8)
            value = data[start:data.index(b"\0", start, end)].decode()
            if cmd == 28:
                row["rpaths"].append(value)
            elif cmd == 13:
                row.update(id=value, compat=word(pos + 20))
            else:
                row["loads"].append((value, word(pos + 20)))
        elif cmd == 50:
            if word(pos + 8) != 1:
                raise ValueError("expected macOS")
            floors.append(word(pos + 12))
        elif cmd == 36:
            floors.append(word(pos + 8))
        elif cmd == 2:
            table = struct.unpack_from("<III", data, pos + 8)
        pos = end
    if len(floors) != 1 or not 0 < floors[0] <= 15 << 16 or not table:
        raise ValueError(f"invalid deployment floor or missing symbols in {path.name}")
    offset, count, strings = table
    exports, imports = set(), defaultdict(set)
    for index, kind, _, flags, _ in struct.iter_unpack("<IBBHQ", memoryview(data)[offset:offset + count * 16]):
        if kind & 0xE1 != 1:
            continue
        start = strings + index
        name = data[start:data.index(b"\0", start)]
        if kind & 14:
            exports.add(name)
        elif 1 <= flags >> 8 <= len(row["loads"]) and not flags & 64:
            imports[row["loads"][(flags >> 8) - 1][0]].add(name)
    return row, exports, imports


def audit(paths):
    items = {name: inspect(path) for name, path in paths.items()}
    aliases = defaultdict(set)
    for name, (row, _, _) in items.items():
        for alias in (Path(name).name, paths[name].name, Path(row["id"] or "").name):
            if alias:
                aliases[alias].add(name)
    for name, (row, _, imports) in items.items():
        for link, required in row["loads"]:
            if link.startswith(("/System/Library/", "/usr/lib/")):
                continue
            candidates = aliases[Path(link).name]
            if len(candidates) != 1 or link.startswith("/opt/") or "x265" in link.lower():
                raise ValueError(f"unresolved dependency {name} -> {link}")
            target, = candidates
            dependency, exports, _ = items[target]
            if dependency["compat"] < required or imports[link] - exports:
                raise ValueError(f"incompatible dependency {name} -> {target}")
            row["edges"][link] = target
    return {name: item[0] for name, item in items.items()}


def jpeg_headers(deps, include):
    """Check every libjpeg header that the compiler really opened, whatever put it on its path."""
    include = Path(include).resolve()
    found = {Path(line.strip()) for line in deps.splitlines()
             if Path(line.strip()).name in ("jpeglib.h", "jconfig.h", "jmorecfg.h", "jerror.h")}
    if not {"jpeglib.h", "jconfig.h"} <= {path.name for path in found}:
        raise ValueError("no libjpeg headers in the build dependencies")
    if any(path.resolve().parent != include for path in found):
        raise ValueError(f"unexpected libjpeg headers {sorted(map(str, found))}")
    if not re.search(rf"^#define\s+JPEG_LIB_VERSION\s+{JPEG}\s*$", (include / "jconfig.h").read_text(), re.M):
        raise ValueError(f"expected libjpeg version {JPEG}")


def jpeg_calls(name, code):
    """Check the version constant passed at each libjpeg initialization in otool -tV output."""
    lines = code.splitlines()
    calls = [i for i, line in enumerate(lines) if re.search(r"\sb[lr]*\s.*_jpeg_Create(?:Dec|C)ompress\b", line)]
    for index in calls:
        version = None
        for line in reversed(lines[max(0, index - 16):index]):
            write = re.search(r"\s(\S+)\s+[wx]1,(?:\s*#(0x[0-9a-f]+)$)?", line)
            if write and not write[1].startswith(("st", "cmp", "cb", "tb")):
                version = int(write[2], 16) if write[1] == "mov" and write[2] else None
                break
        if version != JPEG:
            raise ValueError(f"{name} initializes libjpeg with version {version}, expected {JPEG}")
    return len(calls)


def jpeg_audit(paths):
    for name, path in paths.items():
        if any(b"_jpeg_Create" in symbol for names in inspect(path)[2].values() for symbol in names):
            code = subprocess.check_output(["/usr/bin/otool", "-tV", path], text=True)
            if not jpeg_calls(name, code):
                raise ValueError(f"cannot find the libjpeg calls in {name}")


if __name__ == "__main__":
    build, include = sys.argv[1:]
    include = Path(include).resolve()
    # ninja reports paths relative to the build folder
    os.chdir(build)
    jpeg_headers(subprocess.check_output(["ninja", "-t", "deps"], text=True), include)
