# Building the installer yourself

From 1.8.0 on, official installers are built only by GitHub Actions from a pushed tag
([release-installer.yml](../.github/workflows/release-installer.yml)), with a build provenance
attestation. Besides the installer, every release holds `dist-v<version>.zip` (every file the
installer was compiled from), `build-info.json` (the tools used) and `SHA256SUMS`. The packaging
scripts are public, so anyone can build the installer with the same
scripts and compare. The release process, how to check an official release and the full comparison
rules are in [RELEASING.md](../RELEASING.md).

## Requirements

- Windows 10/11 x64
- Visual Studio 2022 (17.14) or 2026 with "Desktop development with C++"
- Python 3.13 and git

The model, the word n-gram, Silero VAD, the two built-in language packs, ONNX Runtime and DirectML,
the WebView2 SDK and NSIS 3.13 are downloaded by `scripts\fetch_deps.py` from the URLs pinned in
[scripts/deps.lock.json](../scripts/deps.lock.json); each SHA-256 is checked and a mismatch stops it.

## Build

```cmd
git clone https://github.com/dd1000001000/zhiyi_ime
cd zhiyi_ime
package_laya.bat
```

The installer is `out\zhiyi-v<version>-setup.exe`. `package_laya.bat` finds Visual Studio with
vswhere, runs `fetch_deps.py` and then `scripts\package.py`; extra arguments go to `package.py`
(`python scripts\package.py --help`). A missing model, n-gram, VAD, language pack or `dumpbin` is an
error; add `--allow-missing` for a development package without them.

Environment variables (all optional):

| Variable | Default | Meaning |
|---|---|---|
| `VS_PATH`, `VS_GENERATOR` | newest Visual Studio with C++ tools | Visual Studio and CMake generator |
| `ZHIYI_VCVARS_VER`, `ZHIYI_TOOLSET` | the Visual Studio's defaults | MSVC tools; releases use `14.44` and `v143` |
| `ZHIYI_OUTPUT_DIR` | `out\` | where the installer goes |
| `SOURCE_DATE_EPOCH` | the commit time | time in the dictionary manifest and the installer's file times |

## Comparing with an official release

Check out the same tag and use the tools and build time of the release's `build-info.json`:

```cmd
git checkout v1.8.0
set ZHIYI_VCVARS_VER=14.44
set ZHIYI_TOOLSET=v143
set SOURCE_DATE_EPOCH=<source_date_epoch from build-info.json>
package_laya.bat --archive --check-toolchain
```

`ZHIYI_TOOLSET=v143` needs Visual Studio 2022 17.14 (or its Build Tools): with Visual Studio 2026,
CMake's Visual Studio generator only offers the v145 toolset, even when the 14.44 tools are
installed. There, build without these two variables and without `--check-toolchain`; our programs
then agree with the release only in structure (see the table below).

Then unpack your `out\dist-v1.8.0.zip` and the release's `dist-v1.8.0.zip` (every file the
installer was compiled from) and compare them file by file:

- Downloads, copied data, generated dictionaries, aux-code packs, shuangpin tables and
  `install-manifest.json`: identical.
- Our programs (`zhiyi*.exe/.dll/.ime`): identical with exactly the `cl`, `link` and Windows SDK
  versions of `build-info.json` (Release builds use `/Brepro` and `/pathmap`); with other versions
  only their structure agrees: the imported DLLs, the functions imported from every DLL but
  kernel32.dll, exports, sections and version resource. The kernel32.dll imports differ, because
  the static C runtime of another MSVC version uses other functions (e.g. TlsAlloc vs. FlsAlloc).
- The VC runtime (`msvcp140*.dll`, `vcruntime140*.dll`): identical from the same runtime folder;
  otherwise Microsoft-signed files of the version `build-info.json` records.
- When all of the above are identical, so is the installer.

## Checking a downloaded release

```cmd
gh attestation verify zhiyi-v1.8.0-setup.exe --repo dd1000001000/zhiyi_ime ^
  --signer-workflow dd1000001000/zhiyi_ime/.github/workflows/release-installer.yml ^
  --source-ref refs/tags/v1.8.0 --source-digest <commit SHA>
python scripts\update_signing.py verify-pub latest.json latest.json.sig
python scripts\update_signing.py check latest.json --installer zhiyi-v1.8.0-setup.exe --version 1.8.0
```

`<commit SHA>` is the commit the release page names. With it, a build of an earlier push of the
same tag (a tag may be pushed again while its release is a draft) does not pass. The `SHA256SUMS`
on the release page is the reference for the downloaded files.

The first proves the installer was built by this repository's release-installer.yml on a
GitHub-hosted runner; the second checks the update manifest's signature with the public key the
program ships (needs `pip install cryptography`); the third checks that `latest.json` is exactly the
manifest of that installer (version, download address, size, `sha256`, release notes). Run the last
two in a **checkout of the release's tag** (`git checkout v1.8.0`): they compare with the public key
and the `docs/release-notes` of that checkout.

From 1.8.2 on, `latest.json` is signed by the job `sign` of the same workflow run (1.8.0 was signed
on the maintainer's computer). The signing key (a passphrase-protected key file) and its passphrase
are two secrets of the GitHub environment `release`, which only accepts `v*` tags and needs the
maintainer's approval for every run; only the job `sign` uses it, only for a pushed tag, after the
job `verify` and the draft, only one of its steps gets the secrets, and the key file it writes is
deleted when the job ends. A signature can not be taken back, so the maintainer approves the signing
only after rebuilding and comparing the build and running the end-to-end tests on this installer on
their own computer, and then publishes the release by hand. From 1.8.2 on, `latest.json` and
`latest.json.sig` are attested too (the first command above works for them).
