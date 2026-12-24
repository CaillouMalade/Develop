#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
test "$(uname -m)" = arm64
test "$(brew --prefix)" = /opt/homebrew
# Homebrew supplies build tools only. Runtime libraries and headers come from the lock.
export PATH="/opt/homebrew/bin:/usr/bin:/bin:/usr/sbin:/sbin"
python3 -B tools/release/mac15/test_sdk.py
python3 -B tools/release/mac15/test_evidence.py
python3 -B tools/release/mac15/sdk.py check tools/release/macos-arm64.json
source tools/release/prepare.sh macos-arm64
python3 -B tools/release/mac15/sdk.py unpack "$DEVELOP_EVIDENCE/lock.json"
brew install cmake ninja pkgconf gettext intltool libxslt glib
export PATH="/opt/homebrew/opt/gettext/bin:/opt/homebrew/opt/libxslt/bin:$PATH"
clang -arch arm64 src/tests/develop_update_ready.c $(pkg-config --cflags --libs glib-2.0) -o "$work/test-ready"
"$work/test-ready"
kit="$work/mac15"
build="$work/build"
bash tools/release/mac15/native.sh "$PWD" "$build" "$kit"
package="$work/package/Develop.app"
python3 -B tools/release/mac15/bundle.py "$kit" "$build/macosx" "$package"
python3 -B packaging/macosx/develop_bundle.py "$package"
stage="$RUNNER_TEMP/Develop image"
mount="$RUNNER_TEMP/Develop volume"
dmg="$DEVELOP_BASE.dmg"
mkdir "$stage" "$mount"
ditto "$package" "$stage/Develop.app"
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
