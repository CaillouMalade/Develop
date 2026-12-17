"""Exercise the packaged editor and CLI with synthetic images in an isolated profile."""

import argparse
import hashlib
import os
from pathlib import Path
import struct
import subprocess
from xml.etree import ElementTree
import zlib


def write_dng(path, width=512, height=384):
    entries = {}

    def tag(key, fmt, values):
        sizes = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8, 10: 8}
        if fmt in (1, 2):
            data = bytes(values)
        else:
            code = {3: "H", 4: "I", 5: "I", 10: "i"}[fmt]
            data = struct.pack("<" + code * len(values), *values)
        entries[key] = (fmt, len(data) // sizes[fmt], data)

    tag(254, 4, [0])
    tag(256, 4, [width])
    tag(257, 4, [height])
    tag(258, 3, [16])
    tag(259, 3, [1])
    tag(262, 3, [32803])
    tag(271, 2, b"Develop\0")
    tag(272, 2, b"Fixture\0")
    tag(273, 4, [0])
    tag(274, 3, [1])
    tag(277, 3, [1])
    tag(278, 4, [height])
    tag(279, 4, [width * height * 2])
    tag(284, 3, [1])
    tag(33421, 3, [2, 2])
    tag(33422, 1, [0, 1, 1, 2])
    tag(50706, 1, [1, 4, 0, 0])
    tag(50707, 1, [1, 1, 0, 0])
    tag(50708, 2, b"Develop Fixture\0")
    tag(50710, 1, [0, 1, 2])
    tag(50711, 3, [1])
    tag(50714, 3, [64])
    tag(50717, 4, [16383])
    tag(50721, 10, [1, 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 1, 1])
    tag(50728, 5, [1, 2, 1, 1, 2, 3])
    tag(50778, 3, [21])
    start = 8 + 2 + 12 * len(entries) + 4
    extra = bytearray()
    records = bytearray()
    for key, (fmt, count, data) in sorted(entries.items()):
        if key == 273:
            strip = 8 + 2 + len(records) + 8
        if len(data) > 4:
            value = struct.pack("<I", start + len(extra))
            extra.extend(data)
            if len(extra) % 2:
                extra.append(0)
        else:
            value = data.ljust(4, b"\0")
        records.extend(struct.pack("<HHI", key, fmt, count) + value)
    header = bytearray(b"II*\0" + struct.pack("<IH", 8, len(entries)))
    header.extend(records + bytes(4) + extra)
    struct.pack_into("<I", header, strip, len(header))
    with path.open("xb") as out:
        out.write(header)
        for y in range(height):
            samples = []
            for x in range(width):
                value = (x * 8500 // width) + (y * 2400 // height)
                if (x // 48 + y // 48) % 2:
                    value += 2000
                samples.append(128 + value * (2, 4, 4, 3)[(y % 2) * 2 + x % 2] // 4)
            out.write(struct.pack("<" + "H" * width, *samples))


def write_png(path, scene=0, shift=0, *, burst=False):
    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data
                + struct.pack(">I", zlib.crc32(kind + data)))

    width, height = (192, 128) if burst else (384, 256)
    rows = bytearray()
    for y in range(height):
        rows.append(0)
        if burst:
            for x in range(8):
                cell = bytes((scene, y * 8 // height, x))
                tint = hashlib.sha256(cell).digest()[:3]
                rows.extend(bytes(20 + c % 210 + shift for c in tint) * (width // 8))
            continue
        for x in range(width):
            if not scene and (x + shift - width // 2)**2 + (y - height // 2)**2 < 66**2:
                rows.extend((35, 214, 240))
                continue
            level = (x + shift) * 255 // width if scene == 0 else 255 - y
            tint = 35 if ((x + shift) // 48 + y // 64) % 2 else 0
            rows.extend((min(255, level), min(255, level // 2 + tint), 200 if scene else 45))
    with path.open("xb") as out:
        out.write(b"\x89PNG\r\n\x1a\n")
        out.write(chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)))
        out.write(chunk(b"IDAT", zlib.compress(rows)))
        out.write(chunk(b"IEND", b""))


def write_burst(root):
    root.mkdir()
    # each scene reappears after all 49 other scenes, with a small brightness shift
    for shot in range(10):
        for scene in range(50):
            write_png(root / f"{shot}-{scene:02}.png", scene, shot, burst=True)


def isolated(root):
    env = os.environ.copy()
    for key in ("DEVELOP_TEST_ROOT", "DEVELOP_TEST_BURST", "GTK_PATH", "GTK_DATA_PREFIX",
                "GDK_PIXBUF_MODULE_FILE", "GSETTINGS_SCHEMA_DIR", "GI_TYPELIB_PATH",
                "GIO_EXTRA_MODULES", "GIO_MODULE_DIR", "XDG_DATA_DIRS", "XDG_CONFIG_DIRS"):
        env.pop(key, None)
    folders = dict(HOME="home", USERPROFILE="home", APPDATA="home/roaming",
                   LOCALAPPDATA="home/local", XDG_CONFIG_HOME="config",
                   XDG_CACHE_HOME="cache", XDG_DATA_HOME="home/data",
                   TEMP="tmp", TMP="tmp", TMPDIR="tmp")
    for key, folder in folders.items():
        (root / folder).mkdir(parents=True, exist_ok=True)
        env[key] = str(root / folder)
    env.update(GSETTINGS_BACKEND="memory", OMP_NUM_THREADS="4", LANG="C", LC_ALL="C")
    if os.name == "nt":
        env["PATH"] = os.pathsep.join([str(Path(env["SYSTEMROOT"]) / "System32"), env["SYSTEMROOT"]])
    else:
        env["PATH"] = "/usr/bin:/bin:/usr/sbin:/sbin"
    return env


def desktop_thumbnail(executable, root, source):
    # The desktop executable initializes GTK and its plugins before serving
    # the thumbnail request. No separate GIMP installation is involved.
    root.mkdir()
    env = isolated(root)
    command = [executable, "--configdir", root / "config", "--cachedir", root / "cache",
               "--tmpdir", root / "tmp", "--disable-opencl", "-t", "4", "--library", ":memory:",
               "--conf", "write_sidecar_files=never", "--conf", "show_splash_screen=false",
               "--gimp", "thumb", source, "256"]
    try:
        result = subprocess.run(command, cwd=root, env=env, timeout=240, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, encoding="utf-8", errors="replace")
    except subprocess.TimeoutExpired as timeout:
        log = (timeout.stdout or b"").decode("utf-8", errors="replace")
        wrote_image = any((root / "tmp").glob("XDT2GIMP_*/thumb.jpg"))
        raise RuntimeError(f"desktop timed out, thumbnail present={wrote_image}\n{log[-1800:]}") from timeout
    if result.returncode or "<<<gimp\n" not in result.stdout:
        raise RuntimeError(f"desktop initialization failed ({result.returncode})\n{result.stdout[-1800:]}")
    report = result.stdout.rsplit("<<<gimp\n", 1)[1].splitlines()
    if report[1:3] != ["512 384", "gimp>>>"]:
        raise RuntimeError(f"unexpected thumbnail response {report[:3]}")
    output = Path(report[0]).resolve(strict=True)
    if not output.is_relative_to((root / "tmp").resolve()) or output.name != "thumb.jpg":
        raise RuntimeError("thumbnail escaped the isolated temporary folder")
    if (root / "config/library.db").exists() or not output.read_bytes().startswith(b"\xff\xd8"):
        raise RuntimeError("unexpected persistent library or missing desktop JPEG")
    return output


def smoke(cli, root, workflow=None, burst=False):
    root.mkdir(parents=True, exist_ok=False)
    env = isolated(root)
    flags = ["--core", "--configdir", str(root / "config"), "--cachedir", str(root / "cache"),
             "--tmpdir", str(root / "tmp"), "--disable-opencl", "-t", "4"]

    def run(*args, conflict=None, protected=False):
        settings = [] if conflict is None else ["--conf", f"plugins/imageio/storage/disk/overwrite={conflict}"]
        result = subprocess.run([cli, *args, *flags, *settings], cwd=root, env=env, timeout=240,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                encoding="utf-8", errors="replace")
        print(result.stdout, flush=True)
        if protected:
            if result.returncode != 1 or "[imageio_storage_disk] protected output" not in result.stdout:
                raise RuntimeError("expected the disk backend to block this target")
        else:
            result.check_returncode()
        return result.stdout

    paths = run("--print-paths")
    resolved = dict(line.split(maxsplit=1) for line in paths.splitlines()
                    if line.startswith(("configdir ", "cachedir ", "tmpdir ", "library ")))
    for name, subdir in (("configdir", "config"), ("cachedir", "cache"), ("tmpdir", "tmp")):
        if Path(resolved[name]).resolve() != (root / subdir).resolve():
            raise RuntimeError(f"unexpected {name}")
    if resolved["library"] != ":memory:":
        raise RuntimeError("expected an in-memory library")
    card = root / "card"
    card.mkdir()
    write_dng(card / "raw.dng")
    for name, scene, shift in (("one", 0, 0), ("two", 0, 3), ("three", 1, 0)):
        write_png(card / (name + ".png"), scene, shift)

    if burst:
        write_burst(root / "burst")
        env["DEVELOP_TEST_BURST"] = "1"

    def fingerprints():
        folders = (card, root / "burst") if burst else (card,)
        return {p.relative_to(root): hashlib.sha256(p.read_bytes()).hexdigest()
                for folder in folders for p in folder.iterdir()}

    before = fingerprints()
    for filename, size in (("raw.dng", (512, 384)), ("one.png", (384, 256))):
        output = root / ("render-" + Path(filename).stem + ".png")
        run(str(card / filename), str(output), "--apply-custom-presets", "false")
        data = output.read_bytes()
        if (not data.startswith(b"\x89PNG\r\n\x1a\n") or len(data) < 1024
                or struct.unpack(">II", data[16:24]) != size):
            raise RuntimeError(f"invalid render of {filename}")
        print(filename, size, len(data), hashlib.sha256(data).hexdigest())
    # Point overwrite at a generated input and at an ordinary old export.
    # Exercise both branches to catch an unconditional rejection.
    one = card / "one.png"
    run(str(one), str(one.with_suffix("")), "--out-ext", "png", "--apply-custom-presets", "false",
        conflict=1, protected=True)
    existing = root / "replace.png"
    existing.write_bytes(b"previous output")
    run(str(one), str(existing.with_suffix("")), "--out-ext", "png", "--apply-custom-presets", "false",
        conflict=1)
    if not existing.read_bytes().startswith(b"\x89PNG\r\n\x1a\n"):
        raise RuntimeError("ordinary overwrite failed")
    reserved = root / "archive.dng.xmp"
    reserved.write_bytes(b"existing sidecar")
    run(str(card / "raw.dng"), str(root / "archive"), "--out-ext", "copy",
        "--apply-custom-presets", "false", conflict=0)
    if (reserved.read_bytes() != b"existing sidecar" or (root / "archive.dng").exists()
            or (root / "archive_01.dng").read_bytes() != (card / "raw.dng").read_bytes()):
        raise RuntimeError("copy export did not preserve the original and reserved paths")
    ElementTree.parse(root / "archive_01.dng.xmp")
    print("protected input, rendered replacement and original plus XMP export passed")
    desktop = None
    if cli.parent.name == "MacOS" and cli.parent.parent.name == "Contents":
        desktop = cli.with_name("darktable")
    elif os.name == "nt" and (cli.parent.parent / "REVISION").is_file():
        desktop = cli.with_name("Develop.exe")
    if desktop:
        thumbnail = desktop_thumbnail(desktop, root / "Desktop check", card / "raw.dng")
        decoded = root / "desktop-preview.png"
        run(str(thumbnail), str(decoded), "--apply-custom-presets", "false")
        if struct.unpack(">II", decoded.read_bytes()[16:24]) != (256, 192):
            raise RuntimeError("desktop thumbnail did not decode at the expected size")
        print("desktop initialized GTK and generated a decodable 256x192 JPEG from the DNG")
    if workflow:
        env["DEVELOP_TEST_ROOT"] = str(root)
        env["GTK_CSD"] = "0"
        subprocess.run([workflow], cwd=root, env=env, timeout=240, check=True)
    if fingerprints() != before:
        raise RuntimeError("input files changed or sidecars appeared")
    print("synthetic RAW and RGB renders passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("new_directory", type=Path)
    parser.add_argument("--workflow", type=Path, help="optional GTK workflow test executable")
    parser.add_argument("--burst", action="store_true", help="exercise 500 synthetic images in the GTK test")
    args = parser.parse_args()
    if args.burst and not args.workflow:
        parser.error("--burst requires --workflow")
    smoke(args.cli.resolve(strict=True), args.new_directory.resolve(),
          args.workflow.resolve(strict=True) if args.workflow else None, args.burst)
