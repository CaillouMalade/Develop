# Develop source provenance

Develop is a downstream RAW editor based on [darktable at 1b034ac3c69b11b26a46eae5761d27984bb4c652](https://github.com/darktable-org/darktable/tree/1b034ac3c69b11b26a46eae5761d27984bb4c652).
The full development history and baseline tag `develop-base-1b034ac` are retained separately.
The first private source snapshot starts a separate history so upstream automation,
sample photos, benchmark sidecars, expected test images and old binary history do
not accompany the build inputs. The original source and fixtures for upstream
regression tests remain available at that revision. The application preserves
the upstream license, authors, source notices and About credits.

## Build provenance

The seven gitlinks and [.gitmodules](../../.gitmodules) are inherited unchanged.
The [release workflow](../../.github/workflows/develop-release.yml) checks out only RawSpeed, whereami,
OpenCL headers and libxcf. The Mac build gets headers, LibRaw and the rest of the
runtime from a [pinned SDK](../../tools/release/mac15/README.md).
Homebrew supplies build tools only.
The override 5.7.0 identifies the upstream processing and model compatibility line.
The disk image name includes the stable version. The app plist records the full revision.

The approved Apple Silicon Mac builds through T3 with a macOS 15 deployment target. It stages the app
with the [pinned package builder](../../tools/release/mac15/bundle.py),
then [resolves and checks embedded libraries](../../packaging/macosx/develop_bundle.py).
It creates a compressed HFS+ disk image, verifies it, mounts it read-only and
copies the app into a path with spaces. It then validates arm64 slices, ad-hoc
signatures and load commands, then [renders generated DNG and PNG inputs](../../src/tests/develop_smoke.py).
The packaged desktop executable also initializes GTK through its thumbnail
interface with an in-memory library. The [thumbnail entry point](../../src/main.c)
exits with the command result. On macOS, returning from the
[launch callback](../../src/osx/osx.mm) would leave the
[AppKit loop](https://developer.apple.com/documentation/appkit/nsapplication/run%28%29?language=objc)
running. The desktop check first exposed this timeout on `7cd0f8de`. It renders a generated RAW into a 256 by
192 JPEG, which the CLI decodes and checks.

The thumbnail interface skips the editor shell. A second desktop process
opens a generated PNG normally, in its own temporary profile and memory
library. The smoke test requires the rendered image ID to match the active
editor, the Develop base and workspace colors to resolve, the toolbar,
Adjust controls, canvas and browser to be mapped, and the temporary preview
to have cleared. A missing or disabled workspace fails the check. The test
ends only the process it started. Its disposable profile is never reused.
This checks startup and layout on the build host. Human review of typography,
gestures and application feel is a separate step. The Windows archive uses
the same test.
The CLI must also refuse to overwrite its generated input, replace a regular
output and copy a DNG beside an existing XMP without modifying the XMP.
The tests compare the DNG bytes and parse the new sidecar.
Actions retains Windows candidates for seven days. The Mac supplies its three files separately. The app
uses ad-hoc signing and has no notarization or Developer ID signature.
See the [release checklist](Release.md) for source, notice and signing gates.

## Windows portable build

For local development only, use a dedicated MSYS2 UCRT64 environment with the [Windows build
dependencies](../../packaging/windows/README.md), UCRT64 LibRaw and Ninja.
Start at a clean source revision and use a **new** staging directory. The
packager checks the installed tree, so it must not contain previous builds.
Keep test executables and user data out of the install prefix. This example
uses a sibling build tree and a fresh shell with Python 3.11 or later.
The [ONNX finder](../../cmake/modules/FindONNXRuntime.cmake) verifies the pinned
DirectML NuGet package. For an offline rebuild, reuse its verified build cache
and set `-DONNXRUNTIME_OFFLINE=ON`.

```bash
git submodule update --init --depth=1 -- src/external/rawspeed \
  src/external/whereami src/external/OpenCL src/external/libxcf
base="$(cd .. && pwd)"
maps="-ffile-prefix-map=$(cygpath -m "$base")=. -ffile-prefix-map=$(cygpath -w "$base")=."
b="$base/develop-build"
cmake -S . -B "$b" -G Ninja -DPROJECT_VERSION=5.7.0 \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$b/portable" \
  -DCMAKE_C_FLAGS="$maps" -DCMAKE_CXX_FLAGS="$maps" \
  -DBINARY_PACKAGE_BUILD=ON -DDONT_USE_INTERNAL_LIBRAW=ON -DBUILD_TESTING=OFF \
  -DUSE_AI=ON -DUSE_OPENCL=ON -DTESTBUILD_OPENCL_PROGRAMS=OFF \
  -DUSE_MCP=OFF -DUSE_LUA=OFF -DUSE_MAP=OFF -DUSE_CAMERA_SUPPORT=OFF \
  -DUSE_OPENCV=OFF -DUSE_GMIC=OFF -DUSE_GRAPHICSMAGICK=OFF \
  -DUSE_IMAGEMAGICK=OFF -DUSE_LIBSECRET=OFF -DUSE_KWALLET=OFF -DUSE_PORTMIDI=OFF
cmake --build "$b" --parallel 4
cmake --install "$b" --component DTApplication
python -B packaging/windows/develop_portable.py "$b/portable" /ucrt64 \
  "$b/_deps/microsoft.ml.onnxruntime.directml.1.24.4.nupkg" \
  "$b/verified" "$(git rev-parse HEAD)"
```

The [portable packager](../../packaging/windows/develop_portable.py) checks
PE architecture and imports, adds runtime notices, extracts the ZIP and
runs the synthetic CLI tests from the extracted app. It emits a separate
SHA-256 file. The ZIP is unsigned. OpenCL is compiled in but the smoke tests
request CPU rendering. AI model weights are separate.

## Desktop validation

For Windows testing, configure a separate tree with cmocka and
`-DBUILD_TESTING=ON`. Build the application, plugins, `develop-test-workflow`
and `develop-test-studio`. In a disposable copy of the installed app, place
both test executables beside
`darktable-cli.exe`. Use a new path for the run directory.

```bash
python -B src/tests/develop_smoke.py "$app/bin/darktable-cli.exe" "$run" \
  --workflow "$app/bin/develop-test-workflow.exe" --burst \
  --studio "$app/bin/develop-test-studio.exe"
```

The [workspace test](../../src/tests/develop_studio.c) runs a fresh profile, a
second launch and an upgrade fixture with the preview shortcut bindings. It
uses a disposable on-disk library. The driver fingerprints both the generated
inputs and their imported copies and checks which JPEG files were written.
See [workspace verification](Studio.md#verification) for scope and limits.

The [full workspace test](../../src/tests/develop_workflow.c) uses a memory library and
isolated configuration, cache and temporary directories. It exercises the
import chooser, protected offline and sidecar names, copy verification,
culling, pinned inspection, key remapping, rating and color, smart albums,
editing, comparison, adjustment transfer, disk recipes, receipts and retry.
A test encoder writes a partial render and reports failure to verify that
an earlier output stays intact. Two recipes request a common name to check
for distinct outputs. The optional burst checks 500 generated frames across
50 scenes.
The driver fingerprints the input folders before and after the run. An
optional `DEVELOP_TEST_MODELS` directory containing the extracted
`mask-object-sam21-small` model enables two CPU segmentation checks. In an
AI-enabled build, the test also opens object selection from the cursor row,
adds and subtracts points and commits a path to a new local adjustment.
The model is optional and excluded from the archives.

`--masks` tests the masks of a subject or the sky with a synthetic model that
is part of the source: undo while one is computed, copies to several photos,
cancel and retry, updates during an export, a killed session and a missing model.
It tests AI denoise the same way, compares the pixels in the viewer after rapid
changes with those shown before and with the export, fitted and at 100%, and
repeats that with OpenCL. The output says so when there is no OpenCL device.
`--without-ai <develop-test-studio.exe>` of a build with `-DUSE_AI=OFF` then opens
the same library.

Run `ctest --output-on-failure` in the test build directory. On Windows
with GCC 16, `test_imageio_jpeg` checks failures during libjpeg startup and
`test_presenter_choose` checks backend selection on simulated platforms.
Configure with the [integration images](../../AGENTS.md#testing) in place
to include `test_flexi_presets` and `test_flexi_preset_masks`, which check
masks in presets and styles.

CTest skips `test_spektra_pack` if no Spektrafilm data pack is available.
Use `ctest -V` to see skipped cases within a passing suite. On Windows,
`test_atomic_file` skips its symlink case if it cannot create a link.
With MCP enabled, `test_mcp_paths` also skips three cases on Windows.

These tests do not establish camera-specific rendering, hardware acceleration,
or Mac GUI behavior. See the [continuous workspace](Studio.md) for current defaults
and the [preview guide](Workspace.md) for the original panels.

## Downstream changes

The first source snapshot contains a Develop theme, a curated adjustment panel,
Library and Edit navigation, comparison, selective adjustment transfer, import
verification, recent batches, visual grouping and per-recipe disk delivery state.
The engine's processing IDs and order are unchanged. Delivery receipts live
in the application's configuration directory. They do not travel with XMP.

For a local reversal, the upstream revision is the reference for every modified
source file. Keep any existing Develop profile intact and use a fresh disposable
profile when comparing builds. Never open a production catalog with a test build.
