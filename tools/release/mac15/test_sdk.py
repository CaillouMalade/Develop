# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline tests. No network, editor launch, signing identity or release approval."""
import hashlib
import io
import zipfile
from pathlib import Path
import unittest
from unittest.mock import patch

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

    def test_order(self):
        app = Path("Develop.app")
        with patch.object(bundle.subprocess, "run") as call:
            bundle.seal(app, ["Contents/MacOS/darktable", "nested", "other"])
        commands = [c.args[0] for c in call.call_args_list]
        self.assertEqual([cmd[-1] for cmd in commands], [app / "nested", app / "other", app, app])
        self.assertEqual(commands[-1][1:4], ["--verify", "--deep", "--strict"])


if __name__ == "__main__":
    unittest.main()
