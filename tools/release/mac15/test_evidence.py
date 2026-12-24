# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the common ZIP checks with an unapproved Mac lock and disposable packs."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import compliance
from mac15.validate import CODEC, KIT


def digest(data):
    return hashlib.sha256(data).hexdigest()


class Evidence(unittest.TestCase):
    def setUp(self):
        self.data = bytes.fromhex("cffaedfe0c000001") + b"fixture"
        self.path = "Contents/Resources/lib/ImageMagick/modules-Q16HDRI/coders/aai.so"
        paths = [self.path, CODEC] + [f"Contents/Resources/lib/lib{i}.dylib" for i in range(345)]
        self.layout = dict(
            project={f"Contents/Resources/lib/darktable/{i}.so": f"lib/{i}.so" for i in range(179)},
            links={"gtk/lib/lib1.dylib": paths[3]},
            runtime={n: dict(original=digest(b"original"), sha256=digest(self.data)) for n in paths})
        self.entries = {"runtime/" + n: self.data for n in paths}
        for name in ("source/freeze.py", "resources/Contents/Info.plist", "resources/Contents/PkgInfo"):
            self.entries[name] = b"fixture"
        for name in ("source/index.theme", "resources/Contents/Resources/share/icons/hicolor/index.theme"):
            self.entries[name] = Path(__file__).with_name("index.theme").read_bytes()
        self.codec = {"runtime/libheif.1.dylib": b"original"}
        self.other = {}
        self.files = {n: digest(self.data) for n in paths if n != CODEC}

    def check(self, error, platform="macos-arm64", raw=None, pin=None):
        raw = json.dumps(self.layout).encode() if raw is None else raw
        self.entries["source/layout.json"] = raw
        records = {}
        lock = dict(platform=platform, components=records, project=list(self.layout["project"]))
        root = Path(tempfile.mkdtemp(prefix="sdk-evidence-"))
        for name, entries, files in [
            ("libheif", self.codec, {"libheif.1.dylib": digest(b"original")}),
            ("dependency", self.other, self.files), (KIT, self.entries, {})
        ]:
            pack = root / (name + ".zip")
            with zipfile.ZipFile(pack, "x") as archive:
                for member in ("LICENSE", "NOTICE", "build.sh", "source/code"):
                    if member == "source/code" and name == KIT:
                        continue
                    archive.writestr(member, b"fixture")
                for path, data in entries.items():
                    archive.writestr(path, data)
            records[name] = dict(origin="fixture", license="MIT", review="", compatible=False,
                                 version="1", patches=[], files=files, sha256=compliance.sha(pack))
        records[KIT]["layoutSha256"] = pin or digest(raw)
        with self.assertRaisesRegex(ValueError, error):
            compliance.evidence(root, lock)

    def test_valid_structure_still_requires_approval(self):
        self.check("unreviewed component libheif")

    def test_platform(self):
        self.check("unexpected SDK platform", platform="windows-x64")

    def test_codec_stays_flat(self):
        self.codec["runtime/" + CODEC] = self.data
        self.check("invalid or forbidden component")

    def test_other_pack_cannot_smuggle_runtime(self):
        self.other["runtime/other.dylib"] = self.data
        self.check("unexpected codec")

    def test_missing(self):
        self.entries.pop("runtime/" + self.path)
        self.check("wrong SDK membership")

    def test_extra(self):
        self.entries["runtime/extra.dylib"] = self.data
        self.check("wrong SDK membership")

    def test_alias(self):
        self.entries["runtime/" + self.path.upper()] = self.data
        self.check("ambiguous")

    def test_traversal(self):
        self.entries["runtime/../lib.dylib"] = self.data
        self.check("unsafe SDK path")

    def test_binary_in_resources(self):
        self.entries["resources/Contents/Resources/lib/unlisted.so"] = self.data
        self.check("unexpected SDK namespace")

    def test_theme_substitution(self):
        self.entries["source/index.theme"] = b"other"
        self.check("unexpected SDK fallback")

    def test_bad_layout(self):
        self.check("malformed SDK layout", raw=b'{"runtime": []}')
        self.check("duplicate SDK layout key", raw=b'{"links": {}, "links": {}}')
        self.check("layout hash mismatch", pin="0" * 64)

    def test_wrong_bytes(self):
        self.entries["runtime/" + self.path] += b"changed"
        self.check("runtime architecture or hash")

    def test_wrong_owner(self):
        self.files.pop(self.path)
        self.check("SDK inventory mismatch")

    def test_codec_must_match_original(self):
        self.layout["runtime"][CODEC]["original"] = digest(self.data)
        self.check("unmatched SDK input")

    def test_forbidden_even_when_declared(self):
        name = "Contents/Resources/lib/libx265.dylib"
        self.entries["runtime/" + name] = self.entries.pop("runtime/" + self.path)
        self.files[name] = self.files.pop(self.path)
        self.layout["runtime"][name] = self.layout["runtime"].pop(self.path)
        self.check("forbidden SDK runtime path")

    def test_link_escape(self):
        self.layout["links"]["../lib.dylib"] = CODEC
        self.check("unsafe SDK path")


if __name__ == "__main__":
    unittest.main()
