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
The manual [Mac build source](mac-build.yml) checks out only RawSpeed, whereami,
OpenCL headers and libxcf. System LibRaw comes from Homebrew. The workflow uses
the upstream [Brewfile](../../.ci/Brewfile) with unused optional packages filtered out.
The override 5.7.0 identifies the upstream processing and model compatibility line.
Each Mac archive records the exact downstream source commit in its name and plist.

The build uses the standard Apple Silicon macOS 15 runner. It stages the app
with the [Homebrew packager](../../packaging/macosx/3_make_hb_darktable_package.sh),
then [resolves and checks embedded libraries](../../packaging/macosx/develop_bundle.py).
After extraction into a path with spaces, it validates arm64 slices, ad-hoc
signatures and load commands, then [renders generated DNG and PNG inputs](../../src/tests/develop_smoke.py).
Only the zipped app and its SHA-256 checksum belong in the private artifact.
The app is neither Developer ID signed nor notarized.

## Downstream changes

The first source snapshot contains a Develop theme, a curated adjustment panel,
Library and Edit navigation, comparison, selective adjustment transfer, import
verification, recent batches, visual grouping and per-recipe disk delivery state.
The engine's processing IDs and order are unchanged. Delivery receipts live
in the application's configuration directory. They do not travel with XMP.

For a local reversal, the upstream revision is the reference for every modified
source file. Keep any existing Develop profile intact and use a fresh disposable
profile when comparing builds. Never open a production catalog with a test build.
