#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
test "$(uname -m)" = arm64
test "$(brew --prefix)" = /opt/homebrew
source tools/release/prepare.sh macos-arm64
if [[ -d /Applications/Xcode_26.3.app/Contents/Developer ]]; then
  export DEVELOPER_DIR=/Applications/Xcode_26.3.app/Contents/Developer
  echo "DEVELOPER_DIR=$DEVELOPER_DIR" >> "$GITHUB_ENV"
fi
xcodebuild -version
df -h .
grep -Ev "^brew '(cmocka|gmic|graphicsmagick|libsecret|lua@5.4|opencv|osm-gps-map|portmidi)'" \
  .ci/Brewfile > "$RUNNER_TEMP/Brewfile"
brew bundle install --file="$RUNNER_TEMP/Brewfile"
brew install openssl@3
export OPENSSL_ROOT_DIR="$(brew --prefix openssl@3)"
brew list --versions gtk+3 libraw onnxruntime imagemagick
cmake "${updates[@]}" -S . -B build -G Ninja -DPROJECT_VERSION=5.7.0 \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PWD/build/macosx" \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET="$MACOSX_DEPLOYMENT_TARGET" \
  -DBINARY_PACKAGE_BUILD=ON -DDONT_USE_INTERNAL_LIBRAW=ON -DBUILD_TESTING=OFF \
  -DUSE_GRAPHICSMAGICK=OFF -DUSE_IMAGEMAGICK=ON -DUSE_OPENCL=ON \
  -DTESTBUILD_OPENCL_PROGRAMS=OFF -DUSE_AI=ON -DONNXRUNTIME_OFFLINE=ON \
  -DUSE_LUA=OFF -DUSE_MCP=OFF -DUSE_MAP=OFF -DUSE_PORTMIDI=OFF \
  -DUSE_OPENCV=OFF -DUSE_GMIC=OFF -DUSE_LIBSECRET=OFF -DUSE_KWALLET=OFF
python3 -B tools/release/develop.py cache build/CMakeCache.txt
cmake --build build --parallel 3
cmake --install build
df -h .
DEVELOP_BUNDLE=1 bash packaging/macosx/3_make_hb_darktable_package.sh
python3 packaging/macosx/develop_bundle.py build/macosx/package/Develop.app --prepare
stage="$RUNNER_TEMP/Develop image"
mount="$RUNNER_TEMP/Develop volume"
dmg="$DEVELOP_BASE.dmg"
mkdir "$stage" "$mount"
ditto build/macosx/package/Develop.app "$stage/Develop.app"
ln -s /Applications "$stage/Applications"
hdiutil create -volname Develop -srcfolder "$stage" -fs HFS+ -format UDZO "$dmg"
hdiutil verify "$dmg"
hdiutil attach -noautoopen -nobrowse -readonly -mountpoint "$mount" "$dmg"
trap 'hdiutil detach "$mount"' EXIT
test "$(readlink "$mount/Applications")" = /Applications
app="$RUNNER_TEMP/Installed app/Develop.app"
mkdir "$RUNNER_TEMP/Installed app"
ditto "$mount/Develop.app" "$app"
hdiutil detach "$mount"
trap - EXIT
python3 packaging/macosx/develop_bundle.py "$app"
# Exercise the real swap and recovery code on separate copies, without launching either app.
fixture=$(mktemp -d "$RUNNER_TEMP/Develop helper.XXXXXX")
mkdir -m 700 "$fixture/stage"
ditto "$app" "$fixture/Develop.app"
ditto "$app" "$fixture/stage/Develop.app"
xattr -w com.apple.quarantine "0081;$(printf '%x' "$(date +%s)");Develop;" "$fixture/stage/Develop.app"
clang -arch arm64 -fobjc-arc -framework AppKit -framework Security \
  src/tests/develop_update_mac.m -o "$fixture/test-helper"
(cd "$fixture" && ./test-helper "$DEVELOP_UPDATE_VERSION")
python3 src/tests/develop_smoke.py "$app/Contents/MacOS/darktable-cli" "$RUNNER_TEMP/Synthetic test"
python3 -B tools/release/compliance.py roundtrip "$app/Contents/MacOS/darktable-cli" "$RUNNER_TEMP/Synthetic test" macos-arm64
