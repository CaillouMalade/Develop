#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
test "$MSYSTEM" = UCRT64
lock=$(cd "$(dirname "$0")" && pwd)/ucrt64.lock
mode=${1:-check}
case "$mode" in
  install)
    test "$GITHUB_ACTIONS" = true
    test "$RUNNER_ENVIRONMENT" = github-hosted
    test "$GITHUB_REPOSITORY_ID" = 1499776095
    cache=$(cygpath -u "$RUNNER_TEMP")/develop-ucrt64
    mkdir "$cache"
    ;;
  check) cache=/var/cache/pacman/pkg ;;
  *) exit 2 ;;
esac
cd "$cache"
packages=()
expected=()
while read -r name version digest signature; do
  signature=${signature%$'\r'}
  [[ "$name" =~ ^mingw-w64-ucrt-x86_64-[a-zA-Z0-9_+.-]+$ ]]
  [[ "$version" =~ ^[a-zA-Z0-9_+.~-]+$ ]]
  [[ "$digest" =~ ^[a-f0-9]{64}$ && "$signature" =~ ^[a-f0-9]{64}$ ]]
  file="$name-$version-any.pkg.tar.zst"
  if [[ "$mode" = install ]]; then
    for suffix in '' .sig; do
      /usr/bin/curl -fsSL --proto '=https' --proto-redir '=https' --retry 3 --max-time 180 \
        "https://repo.msys2.org/mingw/ucrt64/$file$suffix" -o "$file$suffix"
    done
  fi
  printf '%s  %s\n%s  %s.sig\n' "$digest" "$file" "$signature" "$file" | sha256sum --check --status
  packages+=("$file")
  expected+=("$name $version")
done < "$lock"
test "${#packages[@]}" = 136
if [[ "$mode" = install ]]; then
  # pacman-key --verify requires lock-never, which hosted MSYS2 does not set.
  # Require trusted signatures in libalpm itself without changing the runner keyring.
  config="$cache/pacman.conf"
  sed -E 's/^[[:space:]]*LocalFileSigLevel[[:space:]]*=.*/LocalFileSigLevel = Required TrustedOnly/' \
    /etc/pacman.conf > "$config"
  policy=$(pacman-conf --config "$config" LocalFileSigLevel)
  [[ "$policy" == $'PackageRequired\nPackageTrustedOnly' ]]
  pacman --config "$config" -U --downloadonly --noconfirm "${packages[@]}"
  pacman --config "$config" -U --needed --noconfirm "${packages[@]}"
fi
# Extra UCRT64 packages can change CMake autodetection and the DLL closure.
diff -u <(printf '%s\n' "${expected[@]}" | LC_ALL=C sort) \
        <(pacman -Q | grep '^mingw-w64-ucrt-x86_64-' | LC_ALL=C sort)
echo "Verified ${#packages[@]} UCRT64 packages and signature hashes"
