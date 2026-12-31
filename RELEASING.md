# Releasing Zhiyi IME

GitHub Actions builds every official installer from a pushed tag, attests where it came from and puts
it into a draft release. Nobody uploads an installer built on their own computer.

This file is for the maintainer who makes a release and for anyone who wants to know how a release can
be trusted. To build the installer yourself, or to check one you downloaded, start with
[Building the installer yourself](docs/build-installer.en.md) ([中文](docs/build-installer.md)).

Replace `<version>` with the version number, for example `1.9.2`.

## What a release contains

| File | What it is |
|---|---|
| `zhiyi-v<version>-setup.exe` | the installer |
| `dist-v<version>.zip` | every file the installer was compiled from |
| `zhiyi-hant-<content-id>.zip` | Traditional input dictionaries and notices, only for a split build |
| `build-info.json` | the commit, the build time and the exact tools |
| `SHA256SUMS` | SHA-256 of each build artifact above |
| `latest.json`, `latest.json.sig` | the update manifest that Settings > Updates reads, and its signature |

All of them are made by one run of [release-installer.yml](.github/workflows/release-installer.yml),
and all of them carry a build provenance attestation.

The default installer includes Traditional input. To rehearse a split build, check `split_hant`
in a manual workflow run. Tagged builds use the split layout only when the repository variable
`ZHIYI_SPLIT_HANT` is `true`. In that layout, `build-info.json` names the companion ZIP under
`hant`. Keep it beside the installer when checking the draft or testing offline installation.

The program carries the public half of the update key (`update/src/update_public_key.inc`). It installs
an update only when the signature of `latest.json` verifies and the installer has the SHA-256 that
`latest.json` names.

## Checking a release

The commands are in
[Checking a downloaded release](docs/build-installer.en.md#checking-a-downloaded-release).

Always pass the commit from the release page as `--source-digest`. A tag may be pushed again while its
release is a draft, so only the commit tells the released build from an earlier run of the same tag.

## How a release is made

1. Update `VERSION` and write `docs/release-notes/<version>.zh-CN.md` and `<version>.en-US.md`. Commit
   and push.
2. After changes to the workflow or the build scripts, rehearse first: start *Release installer* by hand
   (Run workflow), then run `python scripts\finish_release.py v<version> --dry-run --no-e2e`. A run
   started by hand builds and attests but never makes a release.
3. Push the tag `v<version>`. The workflow builds the installer and creates the draft release (jobs
   below). Its job `sign` then waits for approval. **Do not approve it yet.**
4. Run `python scripts\finish_release.py v<version>` on your own computer. It checks the build (steps
   below) and asks you to install this installer, so that the end-to-end tests run on it.
5. When the script asks for it, approve the job `sign` on the run's page. The workflow signs
   `latest.json` and adds it to the draft. The script waits for it and checks it.
6. Look over the draft and publish it by hand.

A signature can not be taken back. That is why the approval comes only after the rebuild, the comparison
and the tests passed.

### Jobs of the workflow

| Job | What it does |
|---|---|
| `build` | checks that the tag agrees with `VERSION`, downloads the dependencies pinned in [deps.lock.json](scripts/deps.lock.json), checks the tools against [toolchain.lock.json](scripts/toolchain.lock.json), builds x64 and x86, packages |
| `attest` | checks `SHA256SUMS` and attests all build artifacts and the checksums |
| `verify` | on a clean runner, verifies the attestations and that the installer holds exactly the files of the dist archive |
| `draft-release` | creates the draft release with all verified files |
| `sign` | after the approval: checks that the installer is the one `verify` checked and that the tag still points to this commit, signs `latest.json`, checks the signature with the public key |
| `attest-manifest` | attests `latest.json` and `latest.json.sig` |
| `add-manifest` | adds the two files to the draft; it never replaces a `latest.json` that is there |

The jobs from `draft-release` on run only for a pushed tag. Each job has only the permissions it needs:
only `draft-release` and `add-manifest` may write to the repository.

### What finish_release.py checks

1. The tag, `VERSION` and the release notes agree, and the draft has no `latest.json` yet.
2. It downloads the draft's build artifacts, including the Traditional ZIP when present.
3. Their attestations and checksums are right, and the tools match `toolchain.lock.json`.
4. It rebuilds the tag in a clean git worktree with the same lock files and build time.
5. It compares the two builds file by file (rules under
   [Reproducing an official build](#reproducing-an-official-build)).
6. It runs NSIS on the dist archive again. The result must be the released installer, byte for byte.
7. It waits until you have installed the released installer, checks the installed files, and runs the
   maintainer's own end-to-end tests (`ZHIYI_RELEASE_HOOKS`).
8. It waits for the signed `latest.json`, then checks its attestation, its signature and that it is
   exactly the manifest of this installer.
9. It checks that the draft still holds the files it checked.

The exit code is the number of the step that stopped. The script uploads nothing, unless `--sign-local`
is used, and never publishes a release. It needs git, the GitHub CLI (logged in), Python 3.13 with
`cryptography`, 7-Zip and the build tools of the release. `python scripts\finish_release.py --help` lists the options.

## The update key

The key file is encrypted with a passphrase. The file and the passphrase are the secrets
`ZHIYI_UPDATE_KEY_PEM` and `ZHIYI_UPDATE_KEY_PASSPHRASE` of the GitHub environment `release`.

- The environment accepts only `v*` tags and needs the maintainer's approval for every run.
- Only the job `sign` uses it, and only one step of that job gets the secrets. The key file is deleted
  when the job ends.
- **Never store the two secrets as repository or organization secrets.** A workflow that names a deleted
  environment creates it again without protection, and such secrets would then reach the job `sign`
  without any approval.

## When something goes wrong

| Situation | What to do |
|---|---|
| The build or a check fails before anything was signed | delete the draft, fix, push the tag again |
| The same, but `latest.json` is signed or the release is published | make a new version number |
| A new run of the tag does not start | an earlier run still waits for its approval: reject it or cancel that run |
| The approval waited for more than 30 days | GitHub fails the job; re-run it from the run's page |
| `finish_release.py` stopped waiting for the approval | run it again with `--manifest-only`; this needs a run in the same work folder that passed the tests |
| `sign` was approved too early, so the script stops at step 1 | delete `latest.json` and `latest.json.sig` from the draft, run the script again, and re-run the job `sign` when it asks |
| The workflow can not sign | reject the waiting job `sign`, then run the script with `--sign-local` |

`--sign-local` signs with a key file on the maintainer's computer and uploads the two files to the draft.
Reject the waiting job first: approved later, it would sign the same version a second time. Files
signed this way have no attestation.

## Building the installer yourself

See [Building the installer yourself](docs/build-installer.en.md) for the requirements, the commands and
the environment variables.

### Reproducing an official build

The commands are in
[Comparing with an official release](docs/build-installer.en.md#comparing-with-an-official-release).
This is what to expect when you compare your dist archive with the released one:

| Files | Expected |
|---|---|
| downloads (model, n-grams, VAD, language packs, ONNX Runtime, DirectML), copied data, skins, schemes, settings pages, licenses, NSIS scripts, generated dictionaries and tables, `install-manifest.json` | identical |
| `zhiyi*.exe`, `zhiyi*.dll`, `zhiyi*.ime` | identical with exactly the `cl`, `link` and Windows SDK versions of `build-info.json`; otherwise the same structure |
| `msvcp140*.dll`, `vcruntime140*.dll` | identical with the same VC runtime folder; otherwise files signed by Microsoft, of the version in `build-info.json` |
| the installer | identical when everything above is |

"The same structure" means the same imported DLLs, the same functions imported from every DLL but
`kernel32.dll`, and the same exports, sections and version resource. The `kernel32.dll` functions may
differ, because the static C runtime of another MSVC version uses other ones.

Two things can spoil a comparison:

- **Line endings.** Build from a git checkout. `.gitattributes` decides the line endings of the copied
  text files, and a source archive edited on Windows may have others.
- **The build time.** A source archive has no git history. Set `SOURCE_DATE_EPOCH` there, or the build
  stops at once.
