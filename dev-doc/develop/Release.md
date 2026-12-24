# Develop stable releases

## Readiness

Publication is blocked pending reviewed dependency locks and corresponding
source for both platforms, documented HEIC preview coverage and native package checks.
The [updater](Updates.md) is optional. Builds with empty version and public
key settings have no update trust configured. Private test packages using
disposable keys must never become distribution artifacts.
Only the public verification key ships with the build scripts.
Run the offline tests with Python 3.11+ and OpenSSL 3 on PATH.

```sh
python3 -B tools/release/test_develop.py -v
```

The [candidate workflow](../../.github/workflows/develop-release.yml) has
read-only repository permissions. GitHub Actions runs validation and
coordination on Linux and builds only Windows. The legacy manual Mac
workflow displays instructions only. All Apple Silicon builds run through
T3 on the approved Mac. Never substitute a hosted macOS runner.

Require both independently reviewed locks and public evidence before
creating a protected stable tag at the reviewed main tip. Restrict
creation to the release owner and prevent tag movement and deletion.
The workflow validates version ordering and rechecks the remote tag and
main before handing off the four Windows hashes. Private manual tests
are limited to the default branch and cannot authorize publication.

Use the tag, full SHA and version from a successful run on the approved
Mac. Verify the same public key, locks and source revision there. Run the
native SDK, helper, quarantine, recovery and package checks. Use the
approved local build procedure, not a simulated Actions environment.
The Mac supplies the DMG, inventory and source archive. Windows artifacts
expire in seven days. Reject partial runs and mismatched revisions.
Combine the four Windows and three Mac assets in a clean directory.
Set RELEASE_TAG and DEVELOP_UPDATE_PUBLIC_KEY_HEX to the verified tag and
pinned key. Run `python3 -B tools/release/develop.py manifest assets` in
a fresh copy of that revision and retain the two unsigned files.
A separate reviewer checks all seven inputs before offline signing.

## Dependency and source review

Work from disposable native hosts. Inventory the unpacked Windows tree
and the Mac bundle before signing. For Mac libraries follow the [SDK review](../../tools/release/mac15/README.md).
Keep both the original build hashes and the exact hosted inputs. The
Mac build consumes relocated dependencies, except for the separately
pinned libheif that it relocates during assembly. The candidate command prints one JSON
record per file with matching installed package versions by content. Empty
or ambiguous matches need manual provenance tracing.

```sh
python3 -B tools/release/compliance.py candidates "$app" "$(brew --prefix)" > candidates.jsonl
# UCRT64
python3 -B tools/release/compliance.py candidates "$app" /ucrt64 > candidates.jsonl
```

Record reviews in `tools/release/macos-arm64.json` and
`tools/release/windows-x64.json`. Each lock is a JSON object with an exact
`project` array of paths relative to Develop.app or Develop, and a
`components` object keyed by unique package names. Only list files built
from the archived project, generated metadata and project resources in
`project`. Each component has the following fields.

| Field | Required evidence |
| --- | --- |
| version, origin | Exact version, package revision and immutable upstream or package identifier |
| license, review, compatible | Reviewed license expression, review reference and explicit boolean true |
| url, sha256 | Public HTTPS ZIP and its reviewed lowercase SHA-256 |
| files | Object mapping each shipped relative path to its lowercase original SHA-256. Use an empty object for static or installer components |
| patches | Exact array of paths under patches/ including every downstream change. Use an empty array only for an unpatched build |
| compilerSha256 | Required on Windows for the inno-setup component, covering ISCC.exe |

For each component ZIP include nonempty LICENSE and NOTICE (all applicable
texts, attribution and redistribution terms), source/ with the exact preferred
source, build.sh with the actual build and install commands, supporting recipes,
and patches/ where applicable. Include generated input sources, vendored and
static components, plugin loaders, data, fonts, icons, codec libraries, runtime
DLLs and installer support code. Match Homebrew bottle receipts to the
corresponding formula revision, patches and resources. Match UCRT64 packages
to the exact PKGBUILD revision and all its sources and patches. For DirectML
and ONNX Runtime verify the NuGet version, providers, redistribution terms
and all third-party notices. Block distribution if rights or required sources
are unavailable. Never substitute a current branch, generic license or URL
list for source. Test offline reconstruction from the archive. Check
[GPLv3 sections 1, 5 and 6](https://www.gnu.org/licenses/gpl-3.0.en.html)
and each component's terms with the reviewer. Automated checks establish
file coverage and hashes. They cannot determine whether supplied code
rebuilds the component or whether a license determination is correct.

The libheif pack additionally contains runtime/ with the ABI-matching
libheif DLL or dylib under each imported filename. Its files map uses
basenames. Build against the same headers with WITH_X265=OFF and an
independently reviewed HEVC encoder and decoder. Include their full source
and flags. See [libheif codec options](https://github.com/strukturag/libheif/blob/master/CMakeLists.txt).
Check static linkage and dynamically loaded plugins during review. The
packager substitutes the reviewed codec before walking dependencies and
rejects remaining x265 imports and filenames. Rebuild any other importing
dependency without x265 before retrying. Require the packaged HEIC
round trip plus separate checks of supported bit depths, chroma and lossless
modes before approving a codec. A decoder-only build cannot pass export.

The release checkout clears both inherited Google Photos OAuth defaults
before configuration and source archiving. Do not supply replacements.
This does not sanitize repository history or GitHub's automatic tag archives.
Review the inherited client with its owner before making history public.
The source bundle contains the sanitized tracked tree with the four pinned
submodules, workflow and packaging scripts, the inventory and every reviewed
ZIP. Unpack Develop.tar.gz and the ZIPs, apply the recorded build recipes,
then follow the platform scripts using those inputs. Mac inventory hashes
describe files before ad-hoc signing. Keep assets below 2 GiB each. Stop
and redesign the source split if the reviewed packs exceed that limit.

## Update signing

The public key is pinned in [update-public-key.hex](../../tools/release/update-public-key.hex).
Do not generate a new key per release. The first launch uses a separate
offline signer after independent review of both packages, the installer,
source archives and inventories. Never commit the private key.

Keep private keys outside Actions. The workflow never publishes.
Independently verify the reviewed main and tag commit, workflow, locks,
package contents, version ordering and all seven asset hashes. Regenerate
`latest.json` and `SHA256SUMS` from the exact assets and compare both
byte-for-byte with the unsigned handoff. Sign each file separately offline
using Ed25519 over the exact UTF-8 bytes including the final LF. Save the
raw 64-byte signatures as `latest.json.sig` and `SHA256SUMS.sig`.
Verify both signatures and the seven downloads from the draft with
`tools/release/verify_download.py`. Recheck tag identity and version
ordering before an authorized maintainer publishes. Investigate failed
drafts manually and never overwrite a published version.

The stable endpoints are
`https://github.com/CaillouMalade/Develop/releases/latest/download/latest.json`
and the same URL with `.sig` appended. Schema 1 contains version without v
and only macos-arm64 DMG and windows-x64 ZIP entries with name, byte size
and lowercase SHA-256. Construct downloads under the same repository's
`releases/download/vX.Y.Z/` using the expected filename. No credentials are
needed. Treat private or missing releases as unavailable. The separate
installer and source files are authenticated by SHA256SUMS.sig. Verify all
seven assets with tools/release/verify_download.py before publishing.

The DMG contains Develop.app and an Applications link. Windows ZIPs have
one Develop/ root with bin/Develop.exe. The per-user installer puts that
same tree in LocalAppData/Programs/Develop and keeps uninstall data outside
the replaceable directory. Verify upgrade, rollback and uninstall against
the native updater before shipping.

Manifest signing is free. Mac signatures are ad hoc and Windows files are
unsigned. Expect Gatekeeper and SmartScreen friction. Optional future OS
signing would need separate protected jobs and credentials (Developer ID
certificate and password plus App Store Connect notarization credentials,
or a Windows Authenticode certificate and password or hardware-backed
signer). These are not consumed today. Sign nested code first, update the
ad-hoc verification policy, notarize and staple where applicable, and
rerun packaging tests before hashing final bytes.

## Legacy distribution review

Keep the old DMG and the six Actions artifacts separate from this release.
Before changing visibility, record each ID, run, commit, expiry, checksum,
audience and download history where available. Preserve restricted evidence.
Review each payload for OAuth defaults, x265, missing notices and matching
source. Reconstruct and provide corresponding source to previous recipients
where required. Escalate any credentials to their owner for review and
rotation. Obtain explicit authorization for any withdrawal, expiry changes,
replacement or recipient communication. Confirm the old links and all six
artifact records are addressed before opening access. Nothing in this
workflow modifies legacy assets.
