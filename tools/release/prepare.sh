# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
test "$GITHUB_ACTIONS" = true
test "$(git rev-parse HEAD)" = "$GITHUB_SHA"
test -z "$(git status --porcelain --untracked-files=no)"
git submodule update --init --depth=1 --jobs 3 -- \
  src/external/rawspeed src/external/whereami src/external/OpenCL src/external/libxcf
DEVELOP_UPDATE_VERSION=$(python3 -B tools/release/develop.py version)
export DEVELOP_UPDATE_VERSION
work="$RUNNER_TEMP/release-build"
if [[ "$1" == windows-x64 ]]; then
  work=$(cygpath -m "$work")
fi
mkdir -p "$work" "$work/assets"
export DEVELOP_BASE="$work/assets/Develop-$DEVELOP_UPDATE_VERSION-$1"
export DEVELOP_EVIDENCE="$work/evidence"
python3 -B tools/release/develop.py prepare "$work/Develop.tar.gz"
python3 -B tools/release/compliance.py fetch "$DEVELOP_EVIDENCE" "$1"
updates=("-DDEVELOP_UPDATE_VERSION=$DEVELOP_UPDATE_VERSION"
         "-DDEVELOP_UPDATE_PUBLIC_KEY_HEX=$DEVELOP_UPDATE_PUBLIC_KEY_HEX")
