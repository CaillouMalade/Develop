# Windows source and attribution review

The Windows application build uses MSYS2 UCRT64. The candidate workflow verifies tools/release/ucrt64.lock, obtains both platform locks, fetches the evidence archives by SHA-256, and checks the licensed source and notice inputs before packaging. Run the process on a disposable build host. The application needs only the public update key. Use the version associated with the chosen release and never put signing credentials in a build.

The source archive for each final tag must include the exact tag workflow, packaging/windows/develop_portable.py, tools/release/windows_inputs.py, windows.sh, installer.ps1, ucrt64.sh, ucrt64.lock, windows-x64.json, dev-doc/develop/Release.md and this document. The GTK transformation checks both file hashes and changes six embedded SVG export paths in the unsigned pinned DLL. The approved build must use the reviewed libheif and high-depth Kvazaar replacements. Refer to source/rebuild.py and the two patches inside libheif.zip. The source pack for the certificate store includes the exact recipe, MSYS2 and Mozilla provenance, Debian attribution and license texts. The app carries component notices.

For each Rust component extract its evidence ZIP, enter that directory and follow source/rust/README.txt. Use matching MSYS2 Cargo and rustc 1.100.1 for librsvg or 1.87.0 for rav1e. The vendor reconstruction command is

    python -I source/rust/reconstruct.py C:/short/new-directory

It verifies original crate checksums, recreates a local Cargo source directory, checks the effective Cargo.lock, fetches offline and compares Windows dependency graphs. It does not rebuild native DLLs. Cargo's graph identifies selected dependencies. Direct DLL paths and companion archive names are recorded separately. Link-time elimination can remove code. A clean build should receive a new binary review.

The embedded external code and source-mapping notices are versioned separately from the application. The dependency evidence release has no reference to the final lock or its own future commit. The final tag and its matching project source archive identify the exact application revision. Confirm the final archive against the frozen commit before signing. The independent review record must cover every component and all corresponding notices.

## Replacing the statically linked RawSpeed library

The Windows build uses the LGPL route. Keep RawSpeed's license and file
headers. The source archive contains the application sources, the RawSpeed
tree at src/external/rawspeed and the build files needed to change and
relink it. Work in a separate extracted source directory in UCRT64 with the
packages from tools/release/ucrt64.lock. Use a short path without spaces.
The commands below assume the unpacked evidence directory is a sibling
named evidence. Use a fresh build directory. No signing key is required.

```sh
python3 -B tools/release/reconstruct_onnx.py ../evidence/onnxruntime.zip ort-check
mkdir -p build/_deps
bsdtar -xOf ../evidence/onnxruntime.zip source/microsoft.ml.onnxruntime.directml.1.24.4.nupkg > build/_deps/microsoft.ml.onnxruntime.directml.1.24.4.nupkg
cmake -S . -B build -G Ninja -DPROJECT_VERSION=5.7.0 \
  -DCMAKE_BUILD_TYPE=Release -DBINARY_PACKAGE_BUILD=ON \
  -DDONT_USE_INTERNAL_LIBRAW=ON -DBUILD_TESTING=OFF \
  -DUSE_AI=ON -DUSE_OPENCL=ON -DTESTBUILD_OPENCL_PROGRAMS=OFF \
  -DUSE_MCP=OFF -DUSE_LUA=OFF -DUSE_MAP=OFF -DUSE_CAMERA_SUPPORT=OFF \
  -DUSE_OPENCV=OFF -DUSE_GMIC=OFF -DUSE_GRAPHICSMAGICK=OFF \
  -DUSE_IMAGEMAGICK=OFF -DUSE_LIBSECRET=OFF -DUSE_KWALLET=OFF -DUSE_PORTMIDI=OFF
cmake --build build --parallel 4
```

Edit RawSpeed in this source copy. For a visible binary marker, change the
diagnostic "Dimensions too large for allocation." in
src/external/rawspeed/src/librawspeed/common/RawImage.cpp to include a
unique ASCII prefix. Then run the following commands.

```sh
cmake --build build --target rawspeed --parallel 4
cmake --build build --parallel 4
cmake --install build --component DTApplication --prefix "$PWD/local-relink"
```

Ninja recompiles the edited object into lib/darktable/rawspeed/librawspeed.a
under build and relinks bin/libdarktable.dll. Search both files with
`strings` for your marker. Use the resulting DLL with the matching
executable and modules in a separate local copy. Do not mix application
versions. The local build above omits update trust. For a matching release
configuration supply the published version and public key as in windows.sh.
The codec and resource transformations in the package builder are separate
from the RawSpeed link step.

## Offline Microsoft payload check

Run reconstruct_onnx.py as above with Python 3.11 or newer. It verifies
the source pack SHA-256, Microsoft NuGet SHA-512 and all four output
SHA-256 values against the lock. Compare the two native DLLs under bin and
the two original files under Notices/ONNXRuntime with the extracted ZIP.
The versioned NuGet payload is the Windows package input. A source build
of Microsoft's runtime requires additional upstream tools and dependencies.
No bit-for-bit compiler reproduction is claimed.

## Additional Windows source records

The GTK pack lists patches/finish.py explicitly. Its source/finish.py copy
is identical and sits beside the reconstruction metadata. Preserve
packaging/windows/MODIFICATIONS.txt with the project source. The package
builder supplies the application revision in Notices/MODIFICATIONS.txt.

The SVT-AV1 shared library includes the FASTFEAT object target (fast.c,
fast_9.c and nonmax.c). The upstream CMake files conditionally add the
safestringlib objects to the encoder application and tests. The source pack
retains both sets of terms and LICENSE-BSD2.md.

The Rust packs retain the standard library tree and the registry dependencies
in its own Cargo.lock. See source/rust/runtime/selection.json for the file
hashes and runtime_subset.py for reconstruction from the original compiler
archive. The Rust compiler itself is a build prerequisite. The original
archive signatures do not authenticate individual extracts. The crate
inventory distinguishes linked candidates, build dependencies and other
locked sources. Supplemental licenses and provenance caveats are recorded
in NOTICE and source/rust/upstream-records.json.
