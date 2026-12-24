# Credits and corresponding source

Develop builds on the [darktable source and contributor history](Source.md).
Keep [AUTHORS](../../AUTHORS), the [GPL](../../LICENSE), file headers and
component notices with the source. The following references identify build
inputs. They do not certify a binary or replace its notices or source archive.

## Shared components

The exact RawSpeed, whereami, OpenCL headers and libxcf revisions are the
gitlinks under [src/external](../../src/external). Their upstream locations
are in [.gitmodules](../../.gitmodules). Both platforms use GTK 3 and GLib
from [GNOME](https://gitlab.gnome.org/GNOME/gtk), and the optional updater
uses [OpenSSL](https://github.com/openssl/openssl) for Ed25519 verification.

## Windows x64

The [Windows lock](../../tools/release/windows-x64.json) records independent
technical redistribution clearance for 97 evidence packs. The reviewed
delta-vex checksum manifest has SHA-256
`7ea2f8ae977f0ba524f7705413aaf0e2ec5703f8c8f1eb9e7b4fcddc2b534027`.
This covers the recorded inputs only. Verify each final package separately.

The librsvg Rust runtime source bundle includes vex-sdk 0.27.1,
Copyright (c) 2025 vexide. Its [MIT license](https://github.com/vexide/vex-sdk/blob/6c0b83d35b6fc31a7607efe456e387df45476314/LICENSE.md)
is included with the notices. The crate records a dirty source tree,
so use the archived crate for reconstruction. Retain both the two-clause
and three-clause BSD notices for libarchive.

Use the [UCRT64 build](../../tools/release/windows.sh), [portable package
builder](../../packaging/windows/develop_portable.py) and [inventory tool](../../tools/release/windows_evidence.py).
Match installed files and .BUILDINFO recipe hashes to the [MSYS2 source
archives](https://repo.msys2.org/mingw/sources/) and [MINGW-packages
recipes](https://github.com/msys2/MINGW-packages). Retain patches and notices
from the exact source when binary packages omit them.

The Windows test build uses Microsoft's [ONNX Runtime DirectML 1.24.4](https://www.nuget.org/packages/Microsoft.ML.OnnxRuntime.DirectML/1.24.4)
([source](https://github.com/microsoft/onnxruntime/tree/v1.24.4), MIT).
Keep LICENSE and ThirdPartyNotices.txt from the NuGet package. A source tag
alone does not verify the binary build or cover all bundled dependencies.

The experimental Windows codec uses [libheif 1.23.7](https://github.com/strukturag/libheif/tree/v1.23.7)
(LGPL) and [Kvazaar 2.3.2](https://github.com/ultravideo/kvazaar/tree/v2.3.2)
(BSD, Tampere University, ITU/ISO/IEC and project contributors).
The test recipe builds separate depth variants and patches dispatch and plane
copying. Preserve that recipe with the exact sources. Only 4:2:0 passed at
8, 10 and 12 bits. The Windows preview checks all 12 modes. It requires these three 4:2:0
outputs and accepts explicit failure without output for unsupported 4:2:2,
4:4:4 and RGB lossless modes. The full profile requires every mode to pass.
Do not substitute reduced chroma or bit depth.

## macOS arm64

See the [macOS build](../../tools/release/mac.sh), [Brewfile](../../.ci/Brewfile)
and [bundle checks](../../packaging/macosx/develop_bundle.py). Record the exact
[Homebrew formulas](https://github.com/Homebrew/homebrew-core), bottle hashes,
patches, sources and transitive dependencies for each build.

The macOS [librsvg](https://gitlab.gnome.org/GNOME/librsvg) build uses
a patched locale_config 0.3.0 that queries CoreFoundation directly.
The current normal and build dependencies are listed in
`evidence/mac-cargo.json` in the librsvg source pack. The separate
`source/crates.json` includes reconstruction inputs outside those trees.

Historical macOS builds used the following Steven Sheldon crates. Their
manifests declare MIT. Their source archives are absent from this set.

- [block 0.1.6](https://docs.rs/crate/block/0.1.6/source/)
- [malloc_buf 0.0.6](https://docs.rs/crate/malloc_buf/0.0.6/source/)
- [objc-foundation 0.1.1](https://docs.rs/crate/objc-foundation/0.1.1/source/)
- [objc_id 0.1.1](https://docs.rs/crate/objc_id/0.1.1/source/)

Retain upstream copyright and permission notices. These crate archives
lack standalone LICENSE files. Obtain and verify the applicable notices
before redistribution. See [release requirements](Release.md).
