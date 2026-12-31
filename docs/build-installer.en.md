# Building the installer yourself

[中文](build-installer.md)

How to build the installer with the public scripts, compare it with an official release, and check a
release you downloaded.

Official installers are built only by GitHub Actions from a pushed tag
([release-installer.yml](../.github/workflows/release-installer.yml)), with a build provenance
attestation. The release process is in [RELEASING.md](../RELEASING.md).

Replace `<version>` below with the version number, for example `1.9.2`.

## Requirements

- Windows 10/11 x64
- Visual Studio 2022 (17.14) or 2026 with "Desktop development with C++"
- Python 3.13 and git

`scripts\fetch_deps.py` downloads the rest:

- the recommendation model and the word n-grams for Simplified Chinese, Traditional Chinese and Cantonese
- the source files of the Cangjie, Quick and Array code tables
- the two built-in language packs and Silero VAD
- ONNX Runtime, DirectML and the WebView2 SDK
- NSIS 3.13

The addresses and SHA-256 values are fixed in [scripts/deps.lock.json](../scripts/deps.lock.json).
A file that does not match stops the build.

## Build

```cmd
git clone https://github.com/dd1000001000/zhiyi_ime
cd zhiyi_ime
package_laya.bat
```

The installer is `out\zhiyi-v<version>-setup.exe`. `package_laya.bat` finds Visual Studio, downloads
the dependencies and runs `scripts\package.py`, which gets all extra arguments
(`python scripts\package.py --help`). The common ones:

| Argument | Effect |
|---|---|
| `--skip-nsis` | only prepare `dist\`, no installer |
| `--fast` | do not compress large files: a faster build and a larger installer |
| `--split-hant` | experiment with a separate Traditional input ZIP. The default installer includes all the data. |
| `--allow-missing` | only warn when the model, an n-gram, a language pack or the like is missing; for development packages |
| `--archive` | also write `dist-v<version>.zip` and `SHA256SUMS` |
| `--check-toolchain` | stop when the tools differ from the ones releases use |

Use a separate output folder when testing a split build. It requires a fresh, complete
dictionary build, so it cannot be combined with `--skip-dict` or `--allow-missing`.
Keep `zhiyi-hant-<content ID>.zip` beside the installer and `dist-v<version>.zip`
for verification. For an offline install, choose the ZIP on the language page or pass
`/HANTFILE="<absolute ZIP path>"`. Keep `/D=` last when specifying an installation folder.
Upgrades, including silent ones, require the pack only when Traditional is in the user's
language cycle or a ZIP was explicitly selected. Setup can reuse all 27 files from a matching
older installation and checks for a matching ZIP beside the installer before downloading.
Keep the ZIP for a local build, as its online asset may be unavailable.

Environment variables, all optional:

| Variable | Default | Meaning |
|---|---|---|
| `VS_PATH`, `VS_GENERATOR` | the newest Visual Studio with C++ tools | Visual Studio and CMake generator |
| `ZHIYI_VCVARS_VER`, `ZHIYI_TOOLSET` | the Visual Studio's defaults | MSVC tools; releases use `14.44` and `v143` |
| `ZHIYI_VC_REDIST_VERSION` | the one in `scripts\toolchain.lock.json` | version of the VC++ runtime put in the installer |
| `NSIS_DIR` | the downloaded NSIS 3.13 | another `makensis.exe` |
| `ZHIYI_OUTPUT_DIR` | `out\` | where the installer goes |
| `SOURCE_DATE_EPOCH` | the commit time | file times in the dictionary manifest and the installer |

## Comparing with an official release

Check out the same tag and use the tools and build time from the release's `build-info.json`:

```cmd
git checkout v<version>
set ZHIYI_VCVARS_VER=14.44
set ZHIYI_TOOLSET=v143
set SOURCE_DATE_EPOCH=<source_date_epoch from build-info.json>
package_laya.bat --archive --check-toolchain
```

`v143` needs Visual Studio 2022 17.14 or its Build Tools. Visual Studio 2026 only offers v145, even
with the 14.44 tools installed. With 2026, leave out the first two variables and
`--check-toolchain`; the program files then agree with the release only in structure.

Then unpack your `out\dist-v<version>.zip` and the file of the same name in the release, and compare
them file by file:

| Files | Expected |
|---|---|
| downloads, copied data, generated dictionaries, `install-manifest.json` | identical |
| `zhiyi*.exe`, `zhiyi*.dll`, `zhiyi*.ime` | identical with the same compiler, linker and Windows SDK versions; otherwise only the same structure |
| `msvcp140*.dll`, `vcruntime140*.dll` | identical with the same runtime version; otherwise files signed by Microsoft |
| the installer | identical when everything above is |

[RELEASING.md](../RELEASING.md#reproducing-an-official-build) says exactly what "the same structure" means.

## Checking a downloaded release

You need the [GitHub CLI](https://cli.github.com/), Python 3 and `pip install cryptography`. Run the
last two commands in a source checkout of the release's tag.

```cmd
gh attestation verify zhiyi-v<version>-setup.exe --repo dd1000001000/zhiyi_ime ^
  --signer-workflow dd1000001000/zhiyi_ime/.github/workflows/release-installer.yml ^
  --source-ref refs/tags/v<version> --source-digest <commit SHA>
python scripts\update_signing.py verify-pub latest.json latest.json.sig
python scripts\update_signing.py check latest.json --installer zhiyi-v<version>-setup.exe --version <version>
```

1. The first proves that this repository's workflow built the installer on a GitHub machine from that
   commit. `<commit SHA>` is on the release page. The other files of the release can be checked the
   same way.
2. The second checks the signature of the update manifest with the public key the program ships.
3. The third checks that the manifest is the one for this installer: version, address, size, SHA-256
   and release notes.

To check only that a download is complete, compare it with `SHA256SUMS` in the release.
