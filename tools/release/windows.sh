#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
test "$MSYSTEM" = UCRT64
source tools/release/prepare.sh windows-x64
python3 -B tools/release/windows_inputs.py "$work"
b="$work/build"
maps="-ffile-prefix-map=$(cygpath -m "$PWD")=. -ffile-prefix-map=$(cygpath -w "$PWD")=."
maps+=" -ffile-prefix-map=$work=. -ffile-prefix-map=$(cygpath -w "$work")=."
cmake "${updates[@]}" -S . -B "$b" -G Ninja -DPROJECT_VERSION=5.7.0 \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$b/portable" \
  -DCMAKE_C_FLAGS="$maps" -DCMAKE_CXX_FLAGS="$maps" \
  -DBINARY_PACKAGE_BUILD=ON -DDONT_USE_INTERNAL_LIBRAW=ON -DBUILD_TESTING=OFF \
  -DUSE_AI=ON -DUSE_OPENCL=ON -DTESTBUILD_OPENCL_PROGRAMS=OFF \
  -DUSE_MCP=OFF -DUSE_LUA=OFF -DUSE_MAP=OFF -DUSE_CAMERA_SUPPORT=OFF \
  -DUSE_OPENCV=OFF -DUSE_GMIC=OFF -DUSE_GRAPHICSMAGICK=OFF \
  -DUSE_IMAGEMAGICK=OFF -DUSE_LIBSECRET=OFF -DUSE_KWALLET=OFF -DUSE_PORTMIDI=OFF
python3 -B tools/release/develop.py cache "$b/CMakeCache.txt"
cmake --build "$b" --parallel 4
cmake --install "$b" --component DTApplication
python3 -B packaging/windows/develop_portable.py "$b/portable" /ucrt64 \
  "$b/_deps/microsoft.ml.onnxruntime.directml.1.24.4.nupkg" "$work/verified" "$GITHUB_SHA"
python3 -B tools/release/compliance.py roundtrip \
  "$work/verified/Final/Develop/bin/darktable-cli.exe" "$work/verified/Synthetic test" windows-x64
python3 -B src/tests/develop_update.py "$work/verified/Final/Develop/bin/develop-update.exe" "$DEVELOP_BASE.zip"
