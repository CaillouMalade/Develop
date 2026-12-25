#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
source_dir=$1
build_dir=$2
cd "$3/sdk"
export R="$PWD"
export G="$PWD/gtk15" P="$PWD/gtk15/prefix" HOME="$PWD/gtk15/home" TMPDIR="$PWD/gtk15/tmp" MACOSX_DEPLOYMENT_TARGET=15.0 LC_ALL=C
mkdir -p "$HOME" "$TMPDIR"
export PATH="/opt/homebrew/opt/gettext/bin:/opt/homebrew/opt/libxslt/bin:/opt/homebrew/bin:/usr/bin:/bin:/usr/sbin:/sbin"
unset DYLD_LIBRARY_PATH DYLD_FALLBACK_LIBRARY_PATH PKG_CONFIG_PATH CPATH LIBRARY_PATH CMAKE_PREFIX_PATH
export PKG_CONFIG_LIBDIR="$P/lib/pkgconfig:$P/share/pkgconfig" CPPFLAGS="" LDFLAGS="-arch arm64 -mmacosx-version-min=15.0" CFLAGS="-arch arm64 -mmacosx-version-min=15.0 -Werror=unguarded-availability-new" CXXFLAGS="-arch arm64 -mmacosx-version-min=15.0 -Werror=unguarded-availability-new"
for t in "$P" "$PWD"/next/{imaging/prefix,support/prefix,support2/prefix,magick/prefix,media/prefix,tiff} "$PWD"/target15/{abi8,deps1,leaves1}/prefix; do
 export PKG_CONFIG_LIBDIR="$PKG_CONFIG_LIBDIR:$t/lib/pkgconfig" LDFLAGS="$LDFLAGS -L$t/lib -Wl,-rpath,$t/lib" CPPFLAGS="$CPPFLAGS -I$t/include"
done
export PKG_CONFIG_LIBDIR="$PKG_CONFIG_LIBDIR:/opt/homebrew/Library/Homebrew/os/mac/pkgconfig/$(sw_vers -productVersion | cut -d. -f1):$G/protocol/share/pkgconfig"
export lt_cv_sys_max_cmd_len=786432 ac_cv_func_pipe2=no PYTHONDONTWRITEBYTECODE=1
export CMAKE_PREFIX_PATH="$P:$R/next/ort-prefix" PKG_CONFIG_LIBDIR="$PKG_CONFIG_LIBDIR:$R/next/ort-prefix/lib/pkgconfig" OPENSSL_ROOT_DIR="$R/target15/deps1/prefix"
for t in "$R"/next/{imaging/prefix,support/prefix,support2/prefix,magick/prefix,media/prefix,tiff} "$R"/target15/{abi8,deps1,leaves1}/prefix;do export CMAKE_PREFIX_PATH="$CMAKE_PREFIX_PATH:$t"; done
o="$R/target15/leaves1/prefix"

cmake \
  -DHOMEBREW_EXISTS=OFF \
  -DCMAKE_PREFIX_PATH="${CMAKE_PREFIX_PATH//:/;}" \
  -DLibArchive_LIBRARY="$P/lib/libarchive.dylib" \
  -DLibArchive_INCLUDE_DIR="$P/include" \
  -DLensFun_INCLUDE_DIR="$P/include/lensfun" \
  -DICU_ROOT="$P" \
  -DPKG_CONFIG_USE_CMAKE_PREFIX_PATH=FALSE \
  -DFETCHCONTENT_FULLY_DISCONNECTED=ON \
  -DCMAKE_IGNORE_PREFIX_PATH="/opt/homebrew;/usr/local" \
  -DOPENSSL_CRYPTO_LIBRARY="$OPENSSL_ROOT_DIR/lib/libcrypto.3.dylib" \
  -DOPENSSL_INCLUDE_DIR="$R/target15/deps1/openssl-3.6.2/include" \
  -DOpenMP_C_FLAGS="-Xclang -fopenmp" \
  -DOpenMP_CXX_FLAGS="-Xclang -fopenmp" \
  -DOpenMP_C_INCLUDE_DIR="$o/include" \
  -DOpenMP_CXX_INCLUDE_DIR="$o/include" \
  -DOpenMP_C_LIB_NAMES=libomp \
  -DOpenMP_CXX_LIB_NAMES=libomp \
  -DOpenMP_libomp_LIBRARY="$o/lib/libomp.dylib" \
  -S "$source_dir" -B "$build_dir" -G Ninja \
  -DDEVELOP_UPDATE_VERSION="$DEVELOP_UPDATE_VERSION" \
  -DDEVELOP_UPDATE_PUBLIC_KEY_HEX="$DEVELOP_UPDATE_PUBLIC_KEY_HEX" \
  -DOPENSSL_ROOT_DIR="$OPENSSL_ROOT_DIR" \
  -DPROJECT_VERSION=5.7.0 \
 -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$build_dir/macosx" \
 -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET="$MACOSX_DEPLOYMENT_TARGET" \
 -DBINARY_PACKAGE_BUILD=ON -DDONT_USE_INTERNAL_LIBRAW=ON -DBUILD_TESTING=OFF \
 -DUSE_GRAPHICSMAGICK=OFF -DUSE_IMAGEMAGICK=ON -DUSE_OPENCL=ON \
 -DTESTBUILD_OPENCL_PROGRAMS=OFF -DUSE_AI=ON -DONNXRUNTIME_OFFLINE=ON \
 -DUSE_LUA=OFF -DUSE_MCP=OFF -DUSE_MAP=OFF -DUSE_PORTMIDI=OFF \
 -DUSE_OPENCV=OFF -DUSE_GMIC=OFF -DUSE_LIBSECRET=OFF -DUSE_KWALLET=OFF

if grep -E ' (LINK_LIBRARIES|INCLUDES) = .*(/opt/homebrew/|/usr/local/)' "$build_dir/build.ninja"; then
  echo "Unexpected dependency outside the pinned SDK" >&2
  exit 1
fi
if [[ "${4:-}" == --configure-only ]]; then exit 0; fi
python3 -B "$source_dir/tools/release/develop.py" cache "$build_dir/CMakeCache.txt"
export CPATH="$R/next/imaging/prefix/include:$R/target15/leaves1/prefix/include"
cmake --build "$build_dir" --parallel 3
python3 -B "$source_dir/tools/release/mac15/abi.py" "$build_dir" "$R/target15/abi8/prefix/include"
cmake --install "$build_dir"
