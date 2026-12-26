# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline tests. No network, editor launch, signing identity or release approval."""
import hashlib
import io
import zipfile
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import abi
import bundle
import sdk


class Tests(unittest.TestCase):
    def test_routes(self):
        names = [sdk.KIT, "mac-supplements", "libheif", "gtk+3"]
        lock = {"components": {n: dict(url=sdk.URL + sdk.asset(n), sha256="1" * 64) for n in names}}
        sdk.routes(lock)
        self.assertEqual(sdk.asset("gtk+3"), "macos-arm64-gtk-plus-3.zip")
        lock["components"]["gtk-plus-3"] = lock["components"]["gtk+3"]
        with self.assertRaises(ValueError):
            sdk.routes(lock)
        del lock["components"]["gtk-plus-3"]
        for url in ["https://example.org/a.zip", sdk.URL + "../a.zip", sdk.URL + "libheif.zip"]:
            lock["components"]["libheif"]["url"] = url
            with self.assertRaises(ValueError):
                sdk.routes(lock)

    def test_bytes(self):
        path = Path(__file__)
        row = dict(size=path.stat().st_size, sha256=hashlib.sha256(path.read_bytes()).hexdigest())
        sdk.verify(path, row)
        with self.assertRaises(ValueError):
            sdk.verify(path, dict(row, size=row["size"] + 1))
        with self.assertRaises(ValueError):
            sdk.verify(path, dict(row, sha256="0" * 64))

    def test_paths(self):
        for path in ["../other", "/escape", "folder/../../x", "a\\b"]:
            with self.assertRaises(ValueError):
                sdk.safe(Path.cwd(), path)

    def test_rebuild_patches(self):
        def archive(entries):
            result = io.BytesIO()
            with zipfile.ZipFile(result, "w") as z:
                for path, data in entries.items():
                    z.writestr(path, data)
            return result.getvalue()

        overlay = "shared/recipe/overlay/"
        entries = {}
        packs = {}
        records = {}
        for name, script in (("onnx", "target15/build-onnx.sh"), ("imagemagick", "next/magick.py")):
            leaf = name + ".diff"
            data = name.encode()
            entries[overlay + script] = leaf.encode() + sdk.sha(data).encode()
            entries[overlay + "declared/" + leaf] = data
            records[name] = {"patches": ["patches/" + leaf]}
            packs[name + ".zip"] = archive({"patches/" + leaf: data})
        packs["librsvg.zip"] = archive(entries)
        packs["bad.zip"] = archive({"patches/onnx.diff": b"changed"})
        reader = zipfile.ZipFile
        with patch.object(sdk.zipfile, "ZipFile", lambda f: reader(io.BytesIO(packs[f.name]))):
            sdk.check_patches(Path("."), {"components": records})
            packs["onnx.zip"] = packs["bad.zip"]
            with self.assertRaisesRegex(ValueError, "patch mismatch"):
                sdk.check_patches(Path("."), {"components": records})
            records["onnx"]["patches"] = []
            with self.assertRaisesRegex(ValueError, "missing or duplicate"):
                sdk.check_patches(Path("."), {"components": records})

    def test_jpeg_headers(self):
        with tempfile.TemporaryDirectory() as tmp:
            good, bad = Path(tmp) / "abi8", Path(tmp) / "leaves1"
            for folder, version in ((good, 80), (bad, 62)):
                folder.mkdir()
                (folder / "jpeglib.h").touch()
                (folder / "jconfig.h").write_text(f"#define JPEG_LIB_VERSION  {version}\n")

            def deps(folder):
                return f"a.o: #deps 2, deps mtime 1 (VALID)\n    {folder}/jpeglib.h\n    {folder}/jconfig.h\n\n"

            abi.jpeg_headers(deps(good), good)
            for text, folder in ((deps(bad), good), (deps(good) + deps(bad), good), (deps(bad), bad), ("", good)):
                with self.assertRaises(ValueError):
                    abi.jpeg_headers(text, folder)

    def test_jpeg_unused(self):
        root = "target15/leaves1/prefix/"
        for name in ("include/jpeglib.h", "include/jconfig.h", "include/turbojpeg.h", "lib/pkgconfig/libjpeg.pc",
                     "lib/cmake/libjpeg-turbo/libjpeg-turboConfig.cmake"):
            self.assertTrue(sdk.UNUSED.fullmatch(root + name))
            self.assertFalse(sdk.UNUSED.fullmatch(root.replace("leaves1", "abi8") + name))
        for name in ("include/png.h", "include/openjpeg-2.5/openjpeg.h", "lib/pkgconfig/libpng.pc"):
            self.assertFalse(sdk.UNUSED.fullmatch(root + name))

    def test_jpeg_calls(self):
        # the first call is from the 0.2.3 package, which crashed reading its first thumbnail
        call = "0000000000305f5c\tbl\t0x3bfadc ; symbol stub for: _jpeg_CreateDecompress\n"
        old = "0000000000305f48\tmov\tw1, #0x3e\n0000000000305f58\tmov\tw2, w8\n"
        new = old.replace("0x3e", "0x50")
        self.assertEqual(abi.jpeg_calls("new", new + call), 1)
        self.assertEqual(abi.jpeg_calls("none", new), 0)
        for text in (old + call, call, new + call + old + call, new + "0\tmov\tw1, w9\n" + call):
            with self.assertRaises(ValueError):
                abi.jpeg_calls("bad", text)

    def test_jpeg_audit(self):
        def inspect(path):
            return {}, set(), {"@rpath/libjpeg.8.dylib": {path.name.encode()}}

        paths = {"plugin": Path("_jpeg_CreateCompress"), "other": Path("_jpeg_destroy")}
        code = "0\tmov\tw1, #{}\n4\tbl\t0x8 ; symbol stub for: _jpeg_CreateCompress\n"
        with patch.object(abi, "inspect", inspect), patch.object(abi.subprocess, "check_output") as otool:
            otool.return_value = code.format("0x50")
            abi.jpeg_audit(paths)
            otool.assert_called_once()
            for text in (code.format("0x3e"), ""):
                otool.return_value = text
                with self.assertRaises(ValueError):
                    abi.jpeg_audit(paths)

    def test_later_plugin(self):
        old, new = (bundle.PLUGINS + f"lib{n}.so" for n in ("old", "new"))
        layout = dict(project={"Contents/MacOS/darktable": "bin/darktable", old: "lib/darktable/plugins/libold.so"})
        lock = dict(project=["Contents/MacOS/other", "Contents/Resources/AUTHORS", old, new])
        self.assertEqual(bundle.outputs(layout, lock), {**layout["project"], new: "lib/darktable/plugins/libnew.so"})
        self.assertEqual(len(layout["project"]), 2)

    def test_order(self):
        app = Path("Develop.app")
        with patch.object(bundle.subprocess, "run") as call:
            bundle.seal(app, ["Contents/MacOS/darktable", "nested", "other"])
        commands = [c.args[0] for c in call.call_args_list]
        self.assertEqual([cmd[-1] for cmd in commands], [app / "nested", app / "other", app, app])
        self.assertEqual(commands[-1][1:4], ["--verify", "--deep", "--strict"])


if __name__ == "__main__":
    unittest.main()
