"""Exercise the packaged editor and CLI with synthetic images in an isolated profile."""

import argparse
import hashlib
import os
from pathlib import Path
import random
import shutil
import struct
import subprocess
import time
from xml.etree import ElementTree
import zlib


def write_dng(path, width=512, height=384, *, optics=False, alternate=False, noise=None, orientation=1):
    entries = {}

    def tag(key, fmt, values):
        sizes = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8, 7: 1, 10: 8}
        if fmt in (1, 2, 7):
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
    model = b"Fixture B\0" if alternate else b"Fixture\0"
    tag(272, 2, model)
    tag(273, 4, [0])
    tag(274, 3, [orientation])
    tag(277, 3, [1])
    tag(278, 4, [height])
    tag(279, 4, [width * height * 2])
    tag(284, 3, [1])
    tag(33421, 3, [2, 2])
    tag(33422, 1, [0, 1, 1, 2])
    tag(50706, 1, [1, 4, 0, 0])
    tag(50707, 1, [1, 1, 0, 0])
    tag(50708, 2, b"Develop " + model)
    tag(50710, 1, [0, 1, 2])
    tag(50711, 3, [1])
    tag(50714, 3, [64])
    tag(50717, 4, [16383])
    tag(50721, 10, [11 if alternate else 1, 10 if alternate else 1, 0, 1, 0, 1, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 1, 1])
    tag(50728, 5, [1, 2, 1, 1, 2, 3])
    tag(50778, 3, [21])
    if optics:
        # DNG OpcodeList3 is big-endian, including in a little-endian TIFF.
        warp = struct.pack(">I8d", 1, 1., -.12, .015, 0., 0., 0., .5, .5)
        falloff = struct.pack(">7d", .45, .1, 0., 0., 0., .5, .5)
        payload = struct.pack(">I", 2)
        for op, data in ((1, warp), (3, falloff)):
            payload += struct.pack(">4I", op, 0x01030000, 1, len(data)) + data
        tag(51022, 7, payload)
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
                if noise is not None:
                    value += noise.randrange(1200)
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


def write_subject(path, center):
    """An orange disc on gray, which the synthetic model takes for a subject."""
    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data
                + struct.pack(">I", zlib.crc32(kind + data)))

    width, height = 384, 256
    rows = bytearray()
    for y in range(height):
        rows.append(0)
        for x in range(width):
            inside = center is not None and (x - center * width)**2 + (y - 128)**2 < 60**2
            rows.extend((242, 115, 26) if inside else (64 + x // 16, 76, 90))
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


def check_workspace(data):
    source = Path(__file__).resolve().parents[2] / "data"
    for name in ("themes/chunk-studio.css", "themes/develop.css", "themes/darktable.css",
                 "themes/chunk-fonts.css", "pixmaps/develop.svg", "pixmaps/develop-wordmark.svg"):
        if (data / name).read_bytes().replace(b"\r\n", b"\n") != (source / name).read_bytes().replace(b"\r\n", b"\n"):
            raise RuntimeError(f"installed workspace differs from the build source in {name}")
    defaults = (data / "darktablerc").read_text(encoding="utf-8").splitlines()
    for setting in ("ui_last/develop_workspace=true", "ui_last/theme=develop",
                    "darkroom/ui/develop_scroll_adjust=true",
                    "ui_last/develop_browser_layout=auto", "ui_last/develop_before_full=false",
                    "plugins/darkroom/modulegroups_preset=develop", "write_sidecar_files=never"):
        if [line for line in defaults if line.startswith(setting.partition("=")[0] + "=")] != [setting]:
            raise RuntimeError(f"unexpected workspace default, expected {setting}")
    print("installed workspace resources and defaults match this source")


def desktop_editor(executable, root, source, *, preview=False):
    # The GIMP thumbnail path skips the workspace. Open a real image through
    # normal startup and wait for the editor's own mapped-widget diagnostics.
    root.mkdir()
    env = isolated(root)
    if preview:
        # Reproduce the old preview's hidden right panel and saved bindings.
        # Leave all Studio keys absent so startup must select the new defaults.
        config = root / "config"
        (config / "darktablerc-common").write_text("ui_last/theme=develop\n", encoding="utf-8")
        (config / "darktablerc").write_text(
            "darkroom/ui/0/right_visible=FALSE\ndarkroom/ui/0/bottom_visible=TRUE\n"
            "lighttable/ui/1/right_visible=FALSE\nplugins/darkroom/modulegroups_preset=develop\n"
            "plugins/darkroom/modulegroups/last_preset=develop\n", encoding="utf-8")
        (config / "shortcutsrc").write_text(
            "g=views/darkroom/guide lines/toggle\nb;ctrl=views/darkroom/color assessment\n"
            "comma=lib/albums/inspect;item:fit\nperiod=lib/albums/inspect;item:2x\n", encoding="utf-8")
    command = [executable, "--configdir", root / "config", "--cachedir", root / "cache",
               "--tmpdir", root / "tmp", "--disable-opencl", "-t", "4", "--library", ":memory:",
               "--conf", "write_sidecar_files=never", "--conf", "show_splash_screen=false",
               "-d", "control", source]
    log = root / "editor.log"
    deadline = time.monotonic() + 240
    with log.open("xb") as output, subprocess.Popen(command, cwd=root, env=env, stdout=output,
                                                   stderr=subprocess.STDOUT) as editor:
        try:
            trace = ""
            with log.open("r", encoding="utf-8", errors="replace") as events:
                while time.monotonic() < deadline:
                    for line in events:
                        if "[Develop]" in line:
                            raise RuntimeError(line.strip())
                        if "[studio] editor " in line:
                            trace = line.strip()
                    if editor.poll() is not None:
                        raise RuntimeError(f"desktop exited during startup ({editor.returncode})")
                    if "[studio] editor theme=develop base=1 style=1 toolbar=1 adjust=1 viewer=1 browser=bottom" in trace:
                        print("preview settings" if preview else "fresh profile", source.name, trace, flush=True)
                        return
                    time.sleep(0.2)
            raise RuntimeError(f"desktop did not show the editable workspace, last status {trace!r}")
        finally:
            # Only the just-launched editor with its private in-memory library.
            if editor.poll() is None:
                editor.terminate()
                try:
                    editor.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    editor.kill()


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
    if result.returncode or "<<<gimp\n" not in result.stdout or "[Develop]" in result.stdout:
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


def desktop_relaunch(executable, root, source):
    # Browsed thumbnails reach the disk cache when the editor quits. Only the
    # next launch reads them back, with the same catalog.
    root.mkdir()
    env = isolated(root)
    command = [executable, "--configdir", root / "config", "--cachedir", root / "cache",
               "--tmpdir", root / "tmp", "--disable-opencl", "-t", "4", "--library", root / "library.db",
               "--conf", "write_sidecar_files=never", "--conf", "show_splash_screen=false",
               "--conf", "cache_disk_backend=true", "-d", "control", "-d", "cache", source]
    quit_app = ("ObjC.import('AppKit'); function run(argv) { return "
                "$.NSRunningApplication.runningApplicationWithProcessIdentifier(Number(argv[0])).terminate }")
    for launch in ("first", "second"):
        log = root / (launch + ".log")
        cached = {p: p.read_bytes() for p in (root / "cache").glob("mipmaps-*.d/*/*.jpg")}
        if launch == "second" and (not cached or not all(
                data.startswith(b"\xff\xd8") and data.endswith(b"\xff\xd9") for data in cached.values())):
            raise RuntimeError(f"expected complete JPEG thumbnails in the disk cache, found {list(cached)}")
        wanted = "from disk cache" if launch == "second" else "[mipmap_cache] generate mip"
        with log.open("xb") as output, subprocess.Popen(command, cwd=root, env=env, stdout=output,
                                                       stderr=subprocess.STDOUT) as editor:
            try:
                deadline = time.monotonic() + 240
                while wanted not in log.read_text(encoding="utf-8", errors="replace"):
                    if editor.poll() is not None or time.monotonic() > deadline:
                        raise RuntimeError(f"{launch} launch stopped early ({editor.returncode}), see {log}")
                    time.sleep(0.2)
                time.sleep(5)
                if editor.poll() is not None:
                    raise RuntimeError(f"{launch} launch exited with {editor.returncode}")
                subprocess.run(["/usr/bin/osascript", "-l", "JavaScript", "-e", quit_app, str(editor.pid)],
                               check=True, timeout=30, stdout=subprocess.DEVNULL)
                if editor.wait(timeout=60):
                    raise RuntimeError(f"{launch} launch quit with {editor.returncode}")
            finally:
                if editor.poll() is None:
                    editor.kill()
        text = log.read_text(encoding="utf-8", errors="replace")
        if "failed to decompress" in text or "Wrong JPEG library" in text:
            raise RuntimeError(f"{launch} launch could not read a thumbnail, see {log}")
        print(launch, "launch,", text.count("from disk cache"), "thumbnails read from the disk cache", flush=True)


def _rgb(path):
    # Compare decoded samples only. History and export timestamps vary between files.
    png = path.read_bytes()
    if png[:8] != b"\x89PNG\r\n\x1a\n" or png[24:29] != bytes((8, 2, 0, 0, 0)):
        raise RuntimeError(f"expected non-interlaced RGB8 output in {path.name}")
    width, height = struct.unpack_from(">II", png, 16)
    chunks = bytearray()
    offset = 8
    while offset + 12 <= len(png):
        size, kind = struct.unpack_from(">I4s", png, offset)
        if kind == b"IDAT":
            chunks.extend(png[offset + 8:offset + 8 + size])
        offset += size + 12
    rows = zlib.decompress(chunks)
    stride = width * 3
    if len(rows) != height * (stride + 1):
        raise RuntimeError(f"unexpected PNG dimensions in {path.name}")
    output = bytearray()
    prior = bytes(stride)
    for start in range(0, len(rows), stride + 1):
        mode = rows[start]
        row = bytearray(rows[start + 1:start + 1 + stride])
        if mode > 4:
            raise RuntimeError(f"invalid PNG filter in {path.name}")
        if mode:
            for i, value in enumerate(row):
                left = row[i - 3] if i >= 3 else 0
                above = prior[i]
                if mode == 4:
                    corner = prior[i - 3] if i >= 3 else 0
                    estimate = left + above - corner
                    a, b, c = abs(estimate - left), abs(estimate - above), abs(estimate - corner)
                    predict = left if a <= b and a <= c else above if b <= c else corner
                else:
                    predict = left if mode == 1 else above if mode == 2 else (left + above) // 2
                row[i] = (value + predict) & 255
        output.extend(row)
        prior = row
    return width, height, bytes(output)


def _check_packaged_edits(root, run):
    # Known v1 history bytes test discovery and replay without an installed editor profile.
    # Each channel has room for 20 pairs of floats. The first curve raises the midpoint.
    identity = struct.pack("<4f144x", 0, 0, 1, 1)
    master = struct.pack("<6f136x", 0, 0, .5, .72, 1, 1)
    zeros = [0.] * 4
    ones = [1.] * 4
    recipes = {
        "developlayer": struct.pack("<ii f 48x", 1, 1, .75),
        "develophdr": struct.pack("<4f", 50, 25, 0, 0),
        "developcolor": struct.pack("<i11f308x", 1, 0, 360, 0, 1, .5, 45, .2, 0, 0, 0, 0),
        "developdetail": struct.pack("<8f", 1.5, 2, 0, .4, .25, .5, .5, 0),
        "developlevels": struct.pack("<20f", *zeros, 1.4, 1, 1, 1, *ones, *zeros, *ones),
        "developcurve": master + identity * 4 + struct.pack("<6i", 3, 2, 2, 2, 2, 2),
    }
    before = _rgb(root / "render-raw.png")
    exports = {before}
    for op, params in recipes.items():
        history = root / f"{op}.xmp"
        history.write_text(f'''<x:xmpmeta xmlns:x="adobe:ns:meta/">
<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">
 <rdf:Description rdf:about="" xmlns:darktable="http://darktable.sf.net/"
  darktable:xmp_version="5" darktable:iop_order_version="4" darktable:history_end="1">
  <darktable:history><rdf:Seq>
   <rdf:li darktable:num="0" darktable:operation="{op}" darktable:modversion="1"
    darktable:enabled="1" darktable:params="{params.hex()}" darktable:multi_priority="0"/>
  </rdf:Seq></darktable:history>
 </rdf:Description>
</rdf:RDF></x:xmpmeta>''', encoding="utf-8")
        out = root / f"{op}.png"
        run(str(root / "card/raw.dng"), str(history), str(out), "--apply-custom-presets", "false")
        image = _rgb(out)
        diff = sum(abs(a - b) for a, b in zip(before[2], image[2]))
        print(op, "synthetic DNG, absolute RGB8 difference", diff)
        if image[:2] != before[:2] or image in exports or diff < 1000:
            raise RuntimeError(f"unexpected render for {op}")
        exports.add(image)


def _check_editor_exports(root, run):
    directory = root / "renders"
    directory.mkdir()

    def export(index, name):
        photo = root / "card" / ("frame-05.dng" if index == 5 else f"frame-{index:02}.png")
        out = directory / (name + ".png")
        run(str(photo), str(root / (name + ".xmp")), str(out), "--apply-custom-presets", "false")
        return _rgb(out)

    before = export(1, "original")
    if before != export(1, "empty") or before != export(1, "undone"):
        raise RuntimeError("an empty or undone layer changed the export")
    filled, half, painted = (export(1, tag) for tag in ("filled", "half", "painted"))
    if len({before, filled, half, painted}) != 4:
        raise RuntimeError("mask or opacity changes had no effect")
    if any(painted != export(1, tag) for tag in ("redone", "returned", "reopened-layer")):
        raise RuntimeError("the painted adjustments changed across redo, navigation or reopen")
    if painted[:2] != before[:2] or painted[2][:3] != before[2][:3] or painted[2][-3:] != before[2][-3:]:
        raise RuntimeError("the stroke affected the corners outside the mask")
    tools = {tag: export(2, tag) for tag in ("sampled", "ranges", "levels", "luma", "curve",
                                           "detail", "rotated", "flipped", "perspective-full", "perspective")}
    if len(set(tools.values())) != len(tools):
        raise RuntimeError("some inline edits did not affect the rendered pixels")
    if tools["sampled"] != export(2, "selection"):
        raise RuntimeError("color selection preview leaked into export")
    if tools["rotated"][:2] != (256, 384) or tools["detail"] != export(2, "unflipped"):
        raise RuntimeError("incorrect rotation or flip undo")
    if tools["perspective"] != export(2, "reopened-tools"):
        raise RuntimeError("tool changes did not survive reopen")
    grain = export(2, "grain")
    uniform = export(2, "uniform")
    if tools["detail"] == grain or tools["detail"] != export(2, "grain-undo"):
        raise RuntimeError("grain did not render or did not undo cleanly")
    if grain == uniform or uniform != export(2, "uniform-undo") or grain != export(2, "grain-restored"):
        raise RuntimeError("switching grain type did not restore each individual preset")
    grade = export(3, "wheel")
    ungraded = export(3, "wheel-undo")
    if grade == ungraded or grade != export(3, "wheel-redo"):
        raise RuntimeError("three-way grading did not render or did not redo cleanly")
    auto = export(3, "haze-auto")
    sampled = export(3, "haze-sampled")
    if auto == sampled or auto != export(3, "haze-undo") or sampled != export(3, "haze-redo"):
        raise RuntimeError("sampling the haze color did not render, undo or redo correctly")
    if auto != export(3, "haze-reset"):
        raise RuntimeError("automatic shadow tone did not restore the original dehaze result")
    tones = [sum(export(3, "tone-" + level)[2]) for level in ("low", "zero", "high")]
    if ungraded != _rgb(directory / "tone-high.png"):
        raise RuntimeError("one undo did not restore the ungraded image")
    if not tones[0] < tones[1] < tones[2]:
        raise RuntimeError("negative, zero and positive tone adjustments are out of order")
    edited = export(5, "raw-edited")
    if edited != export(5, "raw-reopened"):
        raise RuntimeError("masked RAW edits changed on reopen")
    for field in ("exposure", "saturation", "opacity", "amount"):
        stepped = export(5, f"raw-{field}-step")
        if stepped[:2] != edited[:2] or stepped == edited or export(5, f"raw-{field}-undo") != edited:
            raise RuntimeError(f"incorrect first {field} step or undo on the reopened RAW")
    lens = {tag: export(5, "lens-" + tag) for tag in ("off", "both", "falloff", "distortion", "mix")}
    if len(set(lens.values())) != len(lens):
        raise RuntimeError("embedded lens adjustments did not change the rendered pixels independently")
    if any(lens["off"] != export(5, "lens-" + tag) for tag in ("zero", "undo")):
        raise RuntimeError("the lens correction at zero strength changed the export")
    if lens["distortion"] != export(5, "lens-redo") or lens["mix"] != export(5, "lens-returned"):
        raise RuntimeError("lens correction changed across redo or navigation")
    print("editor export checks passed for layers, color, levels, curves, detail, geometry, optics and HDR")


def studio_test(executable, root, *, render=None, audit_scale=0):
    root.mkdir(parents=True, exist_ok=False)
    env = isolated(root)
    env.update(DEVELOP_TEST_ROOT=str(root), GTK_CSD="0", GTK_IM_MODULE="gtk-im-context-simple")
    env.setdefault("DEVELOP_AUDIT_CONTROLS", "check")
    card = root / "card"
    card.mkdir()
    write_png(card / "frame-01.png")
    write_png(card / "frame-02.png", shift=3)
    write_png(card / "frame-03.png", scene=1)
    write_png(card / "frame-04.png", scene=6, burst=True)
    write_dng(card / "frame-05.dng", optics=bool(render))

    def fingerprints(folder):
        return {p.name: hashlib.sha256(p.read_bytes()).digest() for p in folder.iterdir()}

    original = fingerprints(card)
    phases = ("editor", "editor-reopen") if render else (
        "first", "open-file", "reopen", "linked", "linked-reopen", "motion", "preview")
    if audit_scale:
        phases = ("controls-2x" if audit_scale == 2 else "controls",)
    if not render and not audit_scale:
        large = root / "large-card"
        large.mkdir()
        for i in range(201):
            write_png(large / f"large-{i:03d}.png", scene=i, burst=True)
        originals = fingerprints(large)
        mixed = root / "mixed-card"
        mixed.mkdir()
        for i in range(2):
            write_dng(mixed / f"mixed-{i}.dng", alternate=bool(i))
        cameras = fingerprints(mixed)
        portraits = root / "orientation-card"
        portraits.mkdir()
        for orientation in (1, 6, 8):
            write_dng(portraits / f"exif-{orientation}.dng", 1536, 1024, orientation=orientation)
        rotations = fingerprints(portraits)
        phases += ("large", "large-reopen", "mixed", "orientation", "orientation-reopen")
    for phase in phases:
        if phase == "preview":
            # Use a copy so the unmodified profile also gets a normal second launch.
            profile = root / "preview"
            shutil.copytree(root / "studio", profile)
            common = profile / "darktablerc-common"
            settings = common.read_text(encoding="utf-8").splitlines()
            common.write_text("".join(line + "\n" for line in settings
                                      if not line.startswith("ui_last/develop_shortcuts_version=")),
                              encoding="utf-8")
            (profile / "shortcutsrc").write_text(
                "g=views/darkroom/guide lines/toggle\nb;ctrl=views/darkroom/color assessment\n"
                "comma=views/darkroom/zoom;item:fit\nperiod=views/darkroom/zoom;item:100%\n"
                "comma=lib/albums/inspect;item:fit\nperiod=lib/albums/inspect;item:2x\n"
                "F8=views/darkroom/guide lines/toggle\n", encoding="utf-8")
        if phase in ("open-file", "linked"):
            shutil.copytree(root / "studio", root / phase)
        subprocess.run([executable, phase], cwd=root, env=env, timeout=420 if audit_scale else 180, check=True)
        if phase == "preview":
            keys = (profile / "shortcutsrc").read_text(encoding="utf-8").splitlines()
            if "F8=views/darkroom/guide lines/toggle" not in keys:
                raise RuntimeError("the preview upgrade lost a custom shortcut")
        if fingerprints(card) != original or fingerprints(root / "Session") != original:
            raise RuntimeError("studio changed a source, import copy or sidecar")
        if phase == "mixed" and (fingerprints(mixed) != cameras
                                 or fingerprints(root / "mixed-session") != cameras):
            raise RuntimeError("mixed camera edit changed a source or import copy")
        if phase.startswith("large") and (fingerprints(large) != originals
                                          or fingerprints(root / "large-session") != originals):
            raise RuntimeError("linked editing changed a source, import copy or sidecar")
        if phase.startswith("orientation") and (fingerprints(portraits) != rotations
                                                or fingerprints(root / "orientation-session") != rotations):
            raise RuntimeError("orientation test changed a source or import copy")
        if render or audit_scale:
            continue
        outputs = sorted((root / "Web").iterdir())
        if [p.name for p in outputs] != ["frame-01.jpg", "frame-02.jpg"] or any(
                not p.read_bytes().startswith(b"\xff\xd8") for p in outputs):
            raise RuntimeError("studio export did not produce both selected JPEGs")
    if render:
        _check_editor_exports(root, render)
        if fingerprints(card) != original or fingerprints(root / "Session") != original:
            raise RuntimeError("rendering changed the source or imported copy")


def batch_test(executable, root):
    """Retry the failed middle image through the same disk recipes."""
    root.mkdir(parents=True, exist_ok=False)
    env = isolated(root)
    env.update(DEVELOP_TEST_ROOT=str(root), GTK_CSD="0", GTK_IM_MODULE="gtk-im-context-simple")
    env.pop("DEVELOP_TEST_MODELS", None)
    shutil.copytree(Path(__file__).parent / "unittests/ai/rawdenoise", root / "models")
    card = root / "card"
    card.mkdir()
    for i in range(1, 4):
        write_dng(card / f"shot-{i}.dng", noise=random.Random(i))
    original = {p.name: p.read_bytes() for p in card.iterdir()}
    numbered = root / "numbered"
    numbered.mkdir()
    (root / "previous").write_bytes(b"previous render")
    shutil.copyfile(root / "previous", numbered / "0002.png")
    subprocess.run([executable, "batch"], cwd=root, env=env, timeout=180, check=True)
    for folder in (card, root / "store"):
        if {p.name: p.read_bytes() for p in folder.iterdir()} != original:
            raise RuntimeError("batch export changed a source, import copy or sidecar")
    for folder in (numbered, root / "named", root / "expanded"):
        if len(list(folder.glob("*.png"))) != 3:
            raise RuntimeError(f"unexpected number of outputs in {folder.name}")
    for i, slot in enumerate((3, 1, 2), start=1):
        sample = _rgb(root / "named" / f"shot-{i}.png")
        if _rgb(numbered / f"{i:04}.png") != sample:
            raise RuntimeError(f"batch export wrote the wrong photo to slot {i}")
        if _rgb(root / "expanded" / f"proof_{slot:04}.png") != sample:
            raise RuntimeError(f"adding a photo to the batch displaced shot {i}")


def masks_test(executable, root, without_ai=None):
    """Masks found by a model, with a synthetic one, and what a build without AI makes of them."""
    root.mkdir(parents=True, exist_ok=False)
    env = isolated(root)
    env.update(DEVELOP_TEST_ROOT=str(root), GTK_CSD="0", GTK_IM_MODULE="gtk-im-context-simple")
    env.setdefault("DEVELOP_AUDIT_CONTROLS", "check")
    (root / "card").mkdir()
    write_dng(root / "card" / "frame-05.dng")
    shutil.copytree(Path(__file__).parent / "unittests/ai/semantic", root / "models")
    (root / "no-models").mkdir()
    card = root / "masks-card"
    card.mkdir()
    for i, center in enumerate((.25, .75, None, .5, .4, None, .6, .3)):
        write_subject(card / f"subject-{i}.png", center)
    original = {p.name: p.read_bytes() for p in card.iterdir()}
    phases = [(executable, phase) for phase in ("masks", "masks-reopen", "masks-none")]
    if without_ai:
        phases.append((without_ai, "masks-without-ai"))
    for program, phase in phases:
        if phase == "masks-without-ai":
            shutil.copytree(root / "masks", root / phase)
        subprocess.run([program, phase], cwd=root, env=env, timeout=180, check=True)
        for folder in (card, root / "masks-session"):
            if {p.name: p.read_bytes() for p in folder.iterdir()} != original:
                raise RuntimeError("masks changed a source, import copy or sidecar")


def denoise_test(executable, root, without_ai=None):
    """AI denoise with a synthetic model, and what a build without AI makes of its results."""
    root.mkdir(parents=True, exist_ok=False)
    env = isolated(root)
    env.update(DEVELOP_TEST_ROOT=str(root), GTK_CSD="0", GTK_IM_MODULE="gtk-im-context-simple")
    env.setdefault("DEVELOP_AUDIT_CONTROLS", "check")
    (root / "card").mkdir()
    write_dng(root / "card" / "frame-05.dng")
    shutil.copytree(Path(__file__).parent / "unittests/ai/rawdenoise", root / "models")
    (root / "no-models").mkdir()
    card = root / "denoise-card"
    card.mkdir()
    for i in range(5):
        write_dng(card / f"noisy-{i}.dng", noise=random.Random(i))
    write_png(card / "noisy-5.png")
    original = {p.name: p.read_bytes() for p in card.iterdir()}
    phases = [(executable, phase) for phase in ("denoise", "denoise-reopen", "denoise-none", "denoise-pixels", "denoise-opencl")]
    if without_ai:
        phases.append((without_ai, "denoise-without-ai"))
    for program, phase in phases:
        if phase == "denoise-without-ai":
            shutil.copytree(root / "denoise", root / phase)
        subprocess.run([program, phase], cwd=root, env=env, timeout=180, check=True)
        for folder in (card, root / "denoise-session"):
            if {p.name: p.read_bytes() for p in folder.iterdir()} != original:
                raise RuntimeError("AI denoise changed a source, import copy or sidecar")


def smoke(cli, root, workflow=None, burst=False, studio=None, masks=False, without_ai=None):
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
    _check_packaged_edits(root, run)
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
        check_workspace(cli.parent.parent / "Resources/share/darktable")
        desktop = cli.with_name("darktable")
    elif os.name == "nt" and (cli.parent.parent / "REVISION").is_file():
        check_workspace(cli.parent.parent / "share/darktable")
        desktop = cli.with_name("Develop.exe")
    if desktop:
        thumbnail = desktop_thumbnail(desktop, root / "Desktop check", card / "raw.dng")
        decoded = root / "desktop-preview.png"
        run(str(thumbnail), str(decoded), "--apply-custom-presets", "false")
        if struct.unpack(">II", decoded.read_bytes()[16:24]) != (256, 192):
            raise RuntimeError("desktop thumbnail did not decode at the expected size")
        print("desktop initialized GTK and generated a decodable 256x192 JPEG from the DNG")
        desktop_editor(desktop, root / "Editor check", card / "one.png")
        desktop_editor(desktop, root / "Preview settings check", card / "raw.dng", preview=True)
        if os.name != "nt":
            photos = root / "photos"
            photos.mkdir()
            for name in ("one", "two", "three"):
                run(str(card / (name + ".png")), str(photos / (name + ".jpg")), "--apply-custom-presets", "false")
            desktop_relaunch(desktop, root / "Relaunch check", photos)
    if workflow:
        batch_test(workflow, root / "batch")
        env["DEVELOP_TEST_ROOT"] = str(root)
        env["GTK_CSD"] = "0"
        subprocess.run([workflow], cwd=root, env=env, timeout=240, check=True)
    if studio:
        studio_test(studio, root / "workspace")
        studio_test(studio, root / "editor", render=run)
        if os.environ.get("DEVELOP_AUDIT_DRAWERS") == "1":
            for scale in (1, 2):
                studio_test(studio, root / f"controls-{scale}x", audit_scale=scale)
    if masks:
        masks_test(studio, root / "masks", without_ai)
        denoise_test(studio, root / "denoise", without_ai)
    if fingerprints() != before:
        raise RuntimeError("input files changed or sidecars appeared")
    print("synthetic RAW and RGB renders passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("new_directory", type=Path)
    parser.add_argument("--workflow", type=Path, help="optional GTK workflow test executable")
    parser.add_argument("--studio", type=Path, help="test the continuous workspace and reopen its profile")
    parser.add_argument("--burst", action="store_true", help="exercise 500 synthetic images in the GTK test")
    parser.add_argument("--masks", action="store_true", help="test masks found by a model and AI denoise, in a build with AI")
    parser.add_argument("--without-ai", type=Path,
                        help="with --masks: the continuous workspace test of a build without AI")
    args = parser.parse_args()
    if args.masks and not args.studio:
        parser.error("--masks requires --studio")
    if args.burst and not args.workflow:
        parser.error("--burst requires --workflow")
    smoke(args.cli.resolve(strict=True), args.new_directory.resolve(),
          args.workflow.resolve(strict=True) if args.workflow else None, args.burst,
          args.studio.resolve(strict=True) if args.studio else None, args.masks,
          args.without_ai.resolve(strict=True) if args.without_ai else None)
