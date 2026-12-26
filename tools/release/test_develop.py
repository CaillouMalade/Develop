# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline release tests using only synthetic packages and ephemeral keys."""

import hashlib
import io
import json
import os
from pathlib import Path
import re
import subprocess
import tarfile
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import compliance
import develop
import verify_download


class Release(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.assets = self.root / "assets"
        self.assets.mkdir()

    def test_windows_handoff(self):
        revision = "a" * 40
        base = "Develop-0.2.0-windows-x64"
        lock = {"approved": True, "components": {"fixture": {"version": "1"}}}
        for suffix in (".zip", "-setup.exe", "-source.tar.gz"):
            (self.assets / (base + suffix)).write_bytes(b"fixture")
        report = self.assets / (base + "-inventory.json")

        def check():
            develop.handoff(self.assets, "0.2.0", revision, lock)

        with self.assertRaises(ValueError):
            check()
        for change in ({"approved": False}, {"revision": "b" * 40}, {"files": {}}, {"components": {}}):
            data = dict(lock, revision=revision, files={"fixture": {}})
            report.write_text(json.dumps({**data, **change}))
            with self.assertRaises(ValueError):
                check()
        report.write_text(json.dumps(data))
        with patch("sys.stdout", new_callable=io.StringIO) as summary:
            check()
            self.assertIn(revision, summary.getvalue())
            for asset in self.assets.iterdir():
                self.assertIn(develop.sha(asset) + "  " + asset.name, summary.getvalue())
        (self.assets / "extra").write_bytes(b"fixture")
        with self.assertRaises(ValueError):
            check()

    def test_modules_in_locks(self):
        root = Path(__file__).resolve().parents[2]
        built = set(re.findall(r"^\s*add_iop\((\w+)", (root / "src/iop/CMakeLists.txt").read_text(), re.M))
        self.assertIn("developlayer", built)
        for platform, plugins, ext in (("windows-x64", "lib/darktable/plugins/", "dll"),
                                       ("macos-arm64", "Contents/Resources/lib/darktable/plugins/", "so")):
            project = json.loads((root / f"tools/release/{platform}.json").read_bytes())["project"]
            listed = {m[1] for m in (re.fullmatch(rf"{plugins}lib(\w+)\.{ext}", p) for p in project) if m}
            self.assertEqual(built, listed, platform)

    def test_version(self):
        key = "ab" * 32
        self.assertEqual(develop.version("v0.2.0", key), "0.2.0")
        for tag in ("0.2.0", "v1.2", "v01.2.0", "v1.2.0-rc1", "v1.2.0+1", "v1.2.0\n", "v1/2/3",
                    "v1000000000.0.0"):
            with self.assertRaises(ValueError):
                develop.version(tag, key)
        for bad in ("", "00" * 32, "zz" * 32, "a" * 63):
            with self.assertRaises(ValueError):
                develop.version("v0.2.0", bad)

    def test_manifest(self):
        for platform, ext in develop.PLATFORMS.items():
            for suffix in ("." + ext, "-source.tar.gz", "-inventory.json"):
                (self.assets / ("Develop-0.2.0-" + platform + suffix)).write_bytes(b"example")
        with self.assertRaises(ValueError):
            develop.manifest(self.assets, "0.2.0")
        installer = self.assets / "Develop-0.2.0-windows-x64-setup.exe"
        installer.write_bytes(b"installer")
        data = develop.manifest(self.assets, "0.2.0")
        parsed = json.loads(data)
        self.assertEqual(set(parsed["assets"]), set(develop.PLATFORMS))
        self.assertEqual(parsed["assets"]["windows-x64"], dict(
            name="Develop-0.2.0-windows-x64.zip", size=7, sha256=hashlib.sha256(b"example").hexdigest()))
        message = self.root / "latest.json"
        message.write_bytes(data)

        def openssl(*args, pem=None):
            return subprocess.check_output(["openssl", *args], input=pem)

        def public(pem):
            return openssl("pkey", "-pubout", "-outform", "DER", pem=pem)[-32:].hex()

        pem = openssl("genpkey", "-algorithm", "ED25519")
        key = public(pem)
        private = self.root / "ephemeral.pem"
        private.write_bytes(pem)
        signature = openssl("pkeyutl", "-sign", "-rawin", "-inkey", private, "-in", message)
        self.assertEqual(len(signature), 64)
        develop.verify(data, signature, key)
        with self.assertRaises(ValueError):
            develop.verify(data, signature[:-1], key)
        with self.assertRaises(subprocess.CalledProcessError):
            develop.verify(data.rstrip(), signature, key)
        with self.assertRaises(subprocess.CalledProcessError):
            develop.verify(data, signature, public(openssl("genpkey", "-algorithm", "ED25519")))
        downloads = self.root / "downloads"
        downloads.mkdir()
        for path in self.assets.iterdir():
            (downloads / path.name).write_bytes(path.read_bytes())
        sums = "".join(f"{develop.sha(p)}  {p.name}\n" for p in sorted(self.assets.iterdir()))
        (downloads / "latest.json").write_bytes(data)
        (downloads / "latest.json.sig").write_bytes(signature)
        checksums = downloads / "SHA256SUMS"
        checksums.write_bytes(sums.encode())
        (downloads / "SHA256SUMS.sig").write_bytes(
            openssl("pkeyutl", "-sign", "-rawin", "-inkey", private, "-in", checksums))
        verify_download.verify(downloads, "0.2.0", key)
        (downloads / installer.name).write_bytes(b"invalid")
        with self.assertRaises(ValueError):
            verify_download.verify(downloads, "0.2.0", key)
        (self.assets / "Develop-0.2.0-windows-x64.zip").write_bytes(b"tampered")
        with self.assertRaises(subprocess.CalledProcessError):
            develop.verify(develop.manifest(self.assets, "0.2.0"), signature, key)
        installer.write_bytes(b"")
        with self.assertRaises(ValueError):
            develop.manifest(self.assets, "0.2.0")

    def test_defaults(self):
        xml = b"".join(b"<name>plugins/imageio/storage/gphoto/" + field +
                       b"</name><type>string</type><default>synthetic</default>" for field in (b"id", b"secret"))
        self.assertNotIn(b"synthetic", develop.sanitize(xml))
        with self.assertRaises(ValueError):
            develop.sanitize(xml + xml)

    def test_restricted_codec(self):
        for name in ("libx265-224.dll", "libx264-165.dll", "LIBX265.dylib"):
            with self.assertRaises(ValueError):
                compliance.check_name(name)
        compliance.check_name("libkvazaar12.dll")
        with self.assertRaises(ValueError):
            compliance.roundtrip(None, self.root, "unknown")

    def test_transitive_imports(self):
        import sys
        for platform in ("macosx", "windows"):
            sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "packaging" / platform))
        import develop_bundle
        import develop_portable

        app = self.root / "Develop"
        prefix = self.root / "prefix"
        (app / "bin").mkdir(parents=True)
        (app / "bin/Develop.exe").write_bytes(b"fixture")
        (prefix / "bin").mkdir(parents=True)
        (prefix / "bin/helper.dll").write_bytes(b"fixture")
        with patch.dict(os.environ, DEVELOP_EVIDENCE=str(self.root), SYSTEMROOT=str(self.root)):
            with patch.object(develop_portable, "imports_of", side_effect=[{"helper.dll"}, {"libx265.dll"}]):
                with self.assertRaisesRegex(ValueError, "forbidden dependency"):
                    develop_portable.dependencies(app, prefix, collect=True)

            lib = app / "Contents/Resources/lib"
            lib.mkdir(parents=True)
            (lib / "app").write_bytes(bytes.fromhex("cffaedfe"))
            (prefix / "lib").mkdir()
            helper = prefix / "lib/helper.dylib"
            helper.write_bytes(b"fixture")
            loads = [([str(helper)], [], None), (["@rpath/libx265.dylib"], [], None)]
            with patch.object(develop_bundle, "inspect", side_effect=loads), patch.object(develop_bundle, "run"):
                with self.assertRaisesRegex(ValueError, "forbidden dependency"):
                    develop_bundle.relocate(app, prefix)

    def test_vc_runtime(self):
        import sys
        sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "packaging/windows"))
        import develop_portable

        # the host having a library must not make it a valid dependency
        system = self.root / "System32"
        system.mkdir()
        for name in ("VCRUNTIME140.dll", "onnxruntime.dll", "vendor.dll"):
            (system / name).write_bytes(b"fixture")
        folder = self.root / "Develop/bin"
        folder.mkdir(parents=True)
        runtime = {"KERNEL32.dll", "MSVCP140.dll", "MSVCP140_1.dll", "VCRUNTIME140.dll", "VCRUNTIME140_1.dll"}
        imports = {"Develop.exe": {"KERNEL32.dll", "libdarktable.dll"},
                   "libdarktable.dll": {"d3d12.dll", "WINSPOOL.DRV", "api-ms-win-crt-heap-l1-1-0.dll"},
                   "onnxruntime.dll": runtime, "onnxruntime_providers_shared.dll": {"VCRUNTIME140.dll"}}
        for name in imports:
            (folder / name).write_bytes(b"fixture")

        def imports_of(files, prefix):
            return set().union(*(imports[p.name] for p in files))

        def check():
            return develop_portable.dependencies(folder.parent, self.root / "prefix", collect=True)

        with patch.dict(os.environ, SYSTEMROOT=str(self.root)), patch.object(
                develop_portable, "imports_of", side_effect=imports_of):
            self.assertEqual(check(), {})
            for name in (*sorted(runtime - {"KERNEL32.dll"}), "onnxruntime.dll"):
                imports["libdarktable.dll"].add(name)
                with self.assertRaisesRegex(ValueError, "startup must not depend on " + name):
                    check()
                imports["libdarktable.dll"].remove(name)
            for user in ("libdarktable.dll", "onnxruntime.dll"):
                imports[user].add("vendor.dll")
                with self.assertRaisesRegex(ValueError, "unresolved import vendor.dll"):
                    check()
                imports[user].remove("vendor.dll")
            (folder / "vcruntime140.dll").write_bytes(b"fixture")
            with self.assertRaisesRegex(ValueError, "cannot redistribute"):
                check()

    def test_packages(self):
        for platform in develop.PLATFORMS:
            mac = platform.startswith("mac")
            work = self.root / platform
            app = work / ("Develop.app" if mac else "Develop")
            folder = app / ("Contents/Resources/lib" if mac else "bin")
            folder.mkdir(parents=True)
            codec = folder / ("libheif.1.dylib" if mac else "libheif-1.dll")
            codec.write_bytes(b"codec")
            rc = app / "share/darktablerc"
            rc.parent.mkdir()
            rc.write_bytes(b"plugins/imageio/storage/gphoto/id=\nnext=value\n")
            root = work / "evidence"
            root.mkdir()
            lock = dict(project=["share/darktablerc"], components={})
            for name in (["libheif"] if mac else ["libheif", "inno-setup"]):
                pack = root / (name + ".zip")
                files = {}
                with zipfile.ZipFile(pack, "x") as z:
                    for item in ("LICENSE", "NOTICE", "build.sh", "source/code.c", "patches/1.patch"):
                        z.writestr(item, b"example")
                    if name == "libheif":
                        z.write(codec, "runtime/" + codec.name)
                        files[codec.name] = develop.sha(codec)
                lock["components"][name] = dict(version="1", license="MIT", origin="synthetic",
                    review="fixture", compatible=True, files=files, patches=["patches/1.patch"],
                    sha256=develop.sha(pack))
            record = lock["components"]["libheif"]
            for field, value in (("compatible", False), ("license", "GPL-2.0-only"),
                                 ("sha256", "a" * 64), ("patches", [])):
                original = record[field]
                record[field] = value
                with self.assertRaises(ValueError):
                    compliance.evidence(root, lock)
                record[field] = original
            for path in ("unexpected.dll", "libx265.dll"):
                extra = folder / path
                extra.write_bytes(b"bad")
                with self.assertRaises(ValueError):
                    compliance.inventory(app, lock, {})
                extra.unlink()
            codec.write_bytes(b"changed")
            with self.assertRaises(ValueError):
                compliance.inventory(app, lock, {})
            codec.write_bytes(b"codec")
            rc.write_bytes(b"plugins/imageio/storage/gphoto/secret=synthetic")
            with self.assertRaises(ValueError):
                compliance.inventory(app, lock, {})
            rc.write_bytes(b"plugins/imageio/storage/gphoto/secret=\nnext=value")
            (root / "lock.json").write_text(json.dumps(lock))
            with tarfile.open(work / "Develop.tar.gz", "w:gz") as source:
                for path in ("CMakeLists.txt", "LICENSE", "AUTHORS", "tools/release/prepare.sh",
                             compliance.RELEASE_WORKFLOW.as_posix(), develop.CONFIG.as_posix(),
                             *(f"src/external/{mod}/code.c" for mod in develop.MODULES)):
                    data = b"fixture"
                    if path == compliance.RELEASE_WORKFLOW.as_posix():
                        data = (Path(__file__).resolve().parents[2] / path).read_bytes()
                    if path == develop.CONFIG.as_posix():
                        data = b"".join(b"<name>plugins/imageio/storage/gphoto/" + f +
                                        b"</name><type>string</type><default></default>" for f in (b"id", b"secret"))
                    info = tarfile.TarInfo("Develop/" + path)
                    info.size = len(data)
                    source.addfile(info, io.BytesIO(data))
            for workflow in ("develop-macos.yml", "develop-release.yml"):
                invalid = work / (workflow + ".tar.gz")
                with tarfile.open(work / "Develop.tar.gz") as original, tarfile.open(invalid, "w:gz") as bad:
                    for member in original:
                        if member.name.endswith("develop-release.yml"):
                            member.name = "Develop/.github/workflows/" + workflow
                            member.size = 7
                            bad.addfile(member, io.BytesIO(b"changed"))
                        else:
                            bad.addfile(member, original.extractfile(member))
                with self.assertRaisesRegex(ValueError, "incomplete project source|wrong release workflow"):
                    compliance.check_source(invalid)
            compliance.stage(app, root, self.assets / platform, "a" * 40)
            with tarfile.open(self.assets / (platform + "-source.tar.gz")) as tar:
                self.assertIn("libheif.zip", tar.getnames())
                self.assertIn("Develop.tar.gz", tar.getnames())
                for member in tar:
                    self.assertEqual((member.uid, member.gid, member.uname, member.gname), (0, 0, "", ""))
            self.assertTrue(list(app.rglob("Reviewed/libheif/LICENSE")))
            pack = root / "libheif.zip"
            with zipfile.ZipFile(pack, "w") as z:
                z.writestr("LICENSE", b"only")
            record["sha256"] = develop.sha(pack)
            with self.assertRaises(ValueError):
                compliance.evidence(root, lock)


if __name__ == "__main__":
    unittest.main()
