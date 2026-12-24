# Verified Develop updates

## Building and releasing

Use a fresh build directory. Set both CMake cache strings on every release build.

- `DEVELOP_UPDATE_VERSION=0.2.0` is the version being built. Strip only the
  leading v from a stable tag such as `v0.2.0`. Each field is a decimal integer
  of one to nine digits without leading zeros. Reject prereleases and suffixes.
- `DEVELOP_UPDATE_PUBLIC_KEY_HEX` is the trusted 32-byte Ed25519 public key
  encoded as 64 hexadecimal characters. Supply it independently of the
  download. Never put signing material in the build, package or repository.
  A key change requires a bridge release signed with the previous key.

Leaving either value empty omits the updater. Enabled builds require
OpenSSL 3 or later (Crypto) and JSON-GLib 1.10 or later, plus the existing
curl and libarchive dependencies. Bundle their runtime libraries and notices.
A first trusted installation must come from a separate distribution channel.

Publish both final assets and the following two files together on the
public stable GitHub Release for `CaillouMalade/Develop`. Mark it latest
only once all assets are present. The client checks
`https://github.com/CaillouMalade/Develop/releases/latest/download/latest.json`
and the adjacent `latest.json.sig` anonymously. It derives asset URLs as
`https://github.com/CaillouMalade/Develop/releases/download/vX.Y.Z/<name>`.

- `latest.json` must be plain UTF-8 JSON, at most 16 KiB. Use exactly the
  fields below, without duplicate keys, escapes or additional metadata.
  Replace the illustrative sizes and hashes with the final byte lengths
  and lowercase SHA-256 digests. Each asset must be 1 byte to 4 GiB.
- `latest.json.sig` must contain exactly 64 raw bytes of detached Ed25519
  signature over the exact published JSON bytes, including any final newline.
  Sign after serialization. Do not reformat or change line endings afterward.

```json
{
  "schema": 1,
  "version": "0.2.0",
  "assets": {
    "macos-arm64": {
      "name": "Develop-0.2.0-macos-arm64.dmg",
      "size": 123,
      "sha256": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
    },
    "windows-x64": {
      "name": "Develop-0.2.0-windows-x64.zip",
      "size": 123,
      "sha256": "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
    }
  }
}
```

## Package layout

**Windows x64** uses a portable ZIP with a single `Develop/` prefix.
Include only regular files with printable ASCII names and forward slashes.
Omit explicit directory entries, links, encrypted files, reserved device
names and case collisions. Limit the ZIP to 100,000 entries and 12 GiB
uncompressed. Keep paths short enough for the installed location. Include
the entire runtime, plugins, resources, licenses and attribution. In particular
keep `bin/Develop.exe`, `bin/develop-update.exe`, `bin/libdarktable.dll`
and `share/darktable/darktablerc`. The helper is built and installed by CMake.
Check its PE imports for system libraries only.

Install in a dedicated local folder named `Develop` or `darktable` under a
trusted user-writable parent. An existing CMake installation with
`bin/darktable.exe` keeps that executable name. The complete application
directory is replaced. Keep profiles, photos and other data outside it.
Use a manual install for managed installations, shared prefixes and
protected folders. No installer registration or elevation is performed.

**Apple Silicon** uses a single-volume DMG with a real `Develop.app` at its
root. Use bundle identifier `com.cailloumalade.develop` and an executable
thin arm64 Mach-O at `Contents/MacOS/darktable`. Use only internal relative
symlinks in the app. Finish relocation and code signing before creating
the image. Ad-hoc signing is supported. The updater mounts read-only,
copies the bundle, sets quarantine, verifies the signature and uses an
atomic swap. Include the signed Contents/MacOS/develop-update helper. Set
CFBundleShortVersionString to the exact manifest version. Install in a writable location on a filesystem supporting
directory exchange. Gatekeeper can still deny launch.

## Interaction and recovery

The Studio toolbar stays quiet for an offline or private repository, bad
metadata, or an equal or older version. Click **Update available** to
download, or click progress to cancel. After verification, **No** keeps
the staged update available until quit. **Yes** runs the regular quit path.
Windows Attachment Services may block the staged executable. The Windows
helper waits for exit before moving the original. It restores the previous
folder if replacement fails, launch fails or the process exits with an
error within ten seconds. On macOS the helper waits for exit, checks for a running copy and
revalidates quarantine, version, bundle ID and the code directory hash pinned
from the verified image. Launch Services opens the app with normal system
prompts. Denial or an observed early exit restores the previous bundle if
the original directory identities still match and no copy is running.
The replacement must reach Studio idle and remain running for five seconds.
A pending prompt, unexpected instance or missing acknowledgement after
120 seconds leaves the backup in place. Never exchange a running app or
automatically retry a rejected launch.

The updater-disabled 290abce0 preview needs one independent installation
of the verified bootstrap. Quit Develop, retain the previous app and use a
writable local Applications folder. Keep the profile outside the app. Follow
macOS trust prompts. If blocked, keep the previous version. Ad hoc signatures
do not establish a trusted publisher. For normal public distribution, sign
nested code and the bundle with Developer ID, notarize and staple before
computing the final signed manifest. See Apple's [distribution guidance](https://developer.apple.com/developer-id/).

For a headless Mac replacement test, build src/tests/develop_update_mac.m
with clang -fobjc-arc -framework AppKit -framework Security. Run it with
the version as its argument inside a fresh disposable directory containing
Develop.app and a private stage directory with the matching quarantined
stage/Develop.app. Launch outcomes are simulated. No editor opens.

For a disposable Mac profile rehearsal, build both versions with the profile
guard. Before signing each local test bundle, set the boolean
`DevelopUpdateRehearsal` to true in Contents/Info.plist. Never distribute
these marked fixtures. The marker stays with a relocated app so missing
paths or environment prevent launch. The helper rejects an unmarked
replacement for a rehearsal. Use a dedicated test host or user without personal files. Path options
alone cannot isolate AppKit preferences, system folders or external references
in an existing catalog. Start with a fresh private directory matching
`/private/tmp/develop-restart.XXXXXXXX` (eight random alphanumeric characters)
and place the writable Develop.app inside. Create owner-only directories
`home`, `config`, `cache`, `tmp` and `data` there. Use the absolute directory
as DEVELOP_UPDATE_PROFILE and the corresponding child paths as HOME,
XDG_CONFIG_HOME, XDG_CACHE_HOME, TMPDIR and XDG_DATA_HOME. Set
GSETTINGS_BACKEND to memory. Supply only these arguments in order, replacing
$P with the absolute profile directory.

```
--configdir $P/config --cachedir $P/cache --tmpdir $P/tmp --library $P/config/library.db --disable-opencl
```

Keep OpenCL disabled for every rehearsal launch. Even with the OpenCL
preference off, device detection can create kernel cache symlinks that
the profile guard rejects. Start fresh if any links already exist.
The second database is config/data.db. The app loads resources, modules
and translations from the updated bundle. Keep the profile separate from
the exchange and use the same invocation after manual recovery. Restoring
a bundle does not undo database migrations. Test the configuration without
launching an editor by compiling src/tests/develop_update_profile.m with
clang -fobjc-arc -framework AppKit and running the test executable.

Backups remain beside the installation in `.Develop-update-XXXXXX`, under
`previous` on Windows or `Develop.app` on Mac. To recover manually, quit all
copies, move the failed installation aside, then return the backup to the
original location. An interruption may leave a partial staging folder.
Inspect it for a backup before cleanup. If the OS blocks installation,
keep the existing version or install a trusted release manually. Leave
system protections enabled.

## Local verification

From an MSYS2 UCRT64 shell, configure an enabled build with a disposable
public key, then run the following from the repository root.

```sh
cmake --build build --target darktable develop-update-gui-test
python3 src/tests/develop_update.py build/bin/develop-update.exe
build/bin/develop-update-gui-test.exe
```

The tests generate ephemeral signing keys and disposable programs. They
substitute local files for HTTP, simulate GTK decisions and OS trust checks,
and exercise Windows replacement and rollback. They do not access GitHub.
Build again with an empty key and check that the updater is absent.

Before distribution, test both platforms in disposable profiles with signed
fixtures. Check a pending edit, cancellation, clean quit, blocked launch,
read-only destination, recovery, and successful relaunch. On Apple Silicon
also check mount and detach failures, invalid signatures, external symlinks
and quarantine. Verify the final packages on machines without build tools.
