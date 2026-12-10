# Releasing Zhiyi IME

From 1.8.0 on, every official installer is built by GitHub Actions from a pushed tag, with a build
provenance attestation, and the workflow itself puts it into the release. Nobody uploads an
installer built on their own computer. This file says how
a release is made, how you can check one, and how you can build the installer yourself.

## What a release contains

| File | Made by | What it is |
|---|---|---|
| `zhiyi-v<version>-setup.exe` | [release-installer.yml](.github/workflows/release-installer.yml) | the installer |
| `dist-v<version>.zip` | the same run | every file the installer was compiled from (the NSIS input) |
| `build-info.json` | the same run | the commit, build time and the exact tools (MSVC, Windows SDK, VC runtime, NSIS, Python) |
| `SHA256SUMS` | the same run | SHA-256 of the three files above (`sha256sum --check` format) |
| `latest.json`, `latest.json.sig` | the maintainer, after checking the run | the update manifest that Settings > Updates reads, signed with the update key |

The first four files carry a build provenance attestation. The workflow attaches them to a draft
release; the maintainer adds `latest.json` and `latest.json.sig` to that draft and publishes it.

The update signing key is **not** on GitHub (not in the repository and not in the workflow's
secrets). It stays on the maintainer's computer; the program carries its public half
(`update/src/update_public_key.inc`) and installs an update only when `latest.json` verifies and the
installer's SHA-256 matches it. The key file is protected by a passphrase, because the maintainer
installs and tests the CI build on that computer before signing.

## Checking a release

1. Provenance of the installer (needs the [GitHub CLI](https://cli.github.com/)):

   ```
   gh attestation verify zhiyi-v1.8.0-setup.exe --repo dd1000001000/zhiyi_ime ^
     --signer-workflow dd1000001000/zhiyi_ime/.github/workflows/release-installer.yml ^
     --source-ref refs/tags/v1.8.0 --source-digest <commit SHA>
   ```

   This proves the file was built by that workflow, on a GitHub-hosted runner, from that commit
   of the tag. Take `<commit SHA>` from the release page: a tag may be pushed again while its
   release is a draft, and only the commit tells the released build from an earlier run.
   `dist-v<version>.zip`, `build-info.json` and `SHA256SUMS` are attested the same way.
   `sha256sum -c --ignore-missing SHA256SUMS` checks the files you downloaded against the
   `SHA256SUMS` of the release page.

2. The update manifest (needs Python 3 and `pip install cryptography`), in a checkout of the tag:

   ```
   python scripts\update_signing.py verify-pub latest.json latest.json.sig
   ```

   Then compare the `sha256` in `latest.json` with `certutil -hashfile zhiyi-v1.8.0-setup.exe SHA256`.

## How a release is made

1. `VERSION` and `docs/release-notes/<version>.{zh-CN,en-US}.md` are updated, committed and pushed.
2. The first time, or after workflow changes: a trial run of *Release installer* (Run workflow on the
   branch) and a dry run of the local checks (`finish_release.py v<version> --dry-run --no-e2e`).
3. The tag `v<version>` is pushed. The workflow checks that the tag and `VERSION` agree, downloads
   every dependency at the URL and SHA-256 of [scripts/deps.lock.json](scripts/deps.lock.json), checks
   the tools against [scripts/toolchain.lock.json](scripts/toolchain.lock.json), builds x64 and x86 and
   packages (job `build`, read-only). Job `attest` checks `SHA256SUMS` and attests the four files.
   Job `verify`, on a clean runner, verifies the attestations and that the installer holds exactly
   the files of the dist archive. Job `draft-release` creates a **draft** release with the four
   files. Each job has only the permissions it needs; only `draft-release` may write to the
   repository, and only on a tag.
4. On the maintainer's computer, [scripts/finish_release.py](scripts/finish_release.py):
   - downloads the draft's files and verifies their four attestations (signer workflow, tag,
     commit, GitHub-hosted runner),
   - rebuilds the tag in a clean git worktree with the same lock files and build time, and compares
     the two builds file by file (rules below),
   - runs NSIS again on the dist archive: the result must be the released installer, byte for byte,
   - waits until the maintainer has installed **this installer**, then runs the end-to-end and
     smoke tests (a local hook),
   - signs `latest.json` for this installer, checks the signature with the public key of the tagged
     source, and adds `latest.json` and `latest.json.sig` to the draft (`gh release upload --clobber`).
5. The maintainer checks the draft and publishes it by hand.

A manual run of the workflow (Run workflow) is a rehearsal: it builds and attests, and makes no
release, also when it is started on a tag. Only a pushed tag makes the draft.

A tag may be deleted and pushed again only while its release is a draft (delete the draft first).
After it is published, a fix gets a new version number.

## Building the installer yourself

Requirements: Windows 10/11 x64, Visual Studio 2022 (17.14) or 2026 with the C++ desktop workload,
Python 3.13, git. Everything else is downloaded and checked by `scripts\fetch_deps.py`: the model and
n-gram, Silero VAD, the two built-in language packs, ONNX Runtime and DirectML, the WebView2 SDK and
NSIS 3.13.

```
git clone https://github.com/dd1000001000/zhiyi_ime
cd zhiyi_ime
package_laya.bat
```

The installer is written to `out\`. `package_laya.bat` finds Visual Studio with vswhere, runs
`scripts\fetch_deps.py` and then `scripts\package.py`; extra arguments go to `package.py`
(`python scripts\package.py --help`). Settings, all optional:

| Variable | Default | Meaning |
|---|---|---|
| `VS_PATH`, `VS_GENERATOR` | newest Visual Studio with C++ tools | which Visual Studio and CMake generator |
| `ZHIYI_VCVARS_VER`, `ZHIYI_TOOLSET` | the Visual Studio's defaults | MSVC tools; the release uses `14.44` and `v143` |
| `ZHIYI_VC_REDIST_VERSION` | `scripts\toolchain.lock.json` | which VC runtime folder is shipped beside ONNX Runtime |
| `ZHIYI_OUTPUT_DIR` | `out\` | where the installer goes |
| `SOURCE_DATE_EPOCH` | the commit time | the build time written into the dictionary manifest and the installer's file times |
| `NSIS_DIR` | NSIS 3.13 from `fetch_deps.py` | another makensis |

A missing model, n-gram, VAD, language pack or `dumpbin` stops the build (`--allow-missing` makes
a development package without them).

### Reproducing an official build

Check out the tag and use the tools and build time of the release's `build-info.json`:

```
git checkout v1.8.0
set ZHIYI_VCVARS_VER=14.44
set ZHIYI_TOOLSET=v143
set SOURCE_DATE_EPOCH=<source_date_epoch from build-info.json>
package_laya.bat --archive --check-toolchain
```

`ZHIYI_TOOLSET=v143` needs Visual Studio 2022 17.14 (or its Build Tools): with Visual Studio 2026,
CMake's Visual Studio generator only offers the v145 toolset, even when the 14.44 tools are
installed. There, build without these two variables and without `--check-toolchain`; our programs
then agree with the release only in structure (see the table below). A source archive has no git
history: set `SOURCE_DATE_EPOCH` there, or the build stops at once.

`--check-toolchain` stops when your tools differ from `scripts\toolchain.lock.json`. Then unpack
your `out\dist-v1.8.0.zip` and the release's `dist-v1.8.0.zip` and compare them file by file:

| Files | Expected |
|---|---|
| downloads (model, n-gram, VAD, language packs, ONNX Runtime, DirectML), copied data, skins, schemes, settings page, licenses, NSIS scripts, generated dictionaries, aux-code packs, shuangpin tables, `install-manifest.json` | identical |
| `zhiyi*.exe`, `zhiyi*.dll`, `zhiyi*.ime` | identical with exactly the same `cl`, `link` and Windows SDK versions as `build-info.json` (Release builds use `/Brepro` and `/pathmap`); with other versions only the structure agrees: imported DLLs, the functions imported from every DLL but `kernel32.dll` (the static C runtime of another MSVC version imports other `kernel32.dll` functions), exports, sections, version resource |
| `msvcp140*.dll`, `vcruntime140*.dll` | identical with the same VC runtime folder; otherwise Microsoft-signed files of the version `build-info.json` records |
| the installer | identical when everything above is identical: `makensis` of the same dist with NSIS 3.13 and the same file times gives the same bytes |

Line endings matter for copied text files: build from a git checkout (the repository's
`.gitattributes` decides them), not from a source archive edited on Windows.
