#!/usr/bin/env python3
# Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
"""Maintainer's last steps of a release, after the release workflow built the installer (RELEASING.md).

  python scripts/finish_release.py v1.8.2     # check, rebuild, compare, e2e; then wait while the
                                              # maintainer approves the workflow's job sign, and
                                              # check the latest.json it adds; uploads nothing
  python scripts/finish_release.py v1.8.2 --manifest-only
                                              # steps 8 and 9 only, after an earlier run passed the
                                              # e2e tests and stopped waiting for the approval
  python scripts/finish_release.py v1.8.0 --sign-local
                                              # fallback for a draft that gets no latest.json from the
                                              # workflow (1.8.0, or the job sign failed or was
                                              # rejected): sign here and add the manifest;
                                              # reject a job sign still waiting for approval on
                                              # the web first
  python scripts/finish_release.py v1.8.2 --dry-run --no-e2e --run-id <id>
                                              # trial on a manually started run: signs with a
                                              # throwaway key, uploads nothing
  python scripts/finish_release.py v1.8.0 --upload-only
                                              # --sign-local's step 9 again after a failed upload:
                                              # re-checks the files the earlier run signed, uploads them

The release workflow (.github/workflows/release-installer.yml) builds the tag and creates a DRAFT
release with the installer, the dist archive, build-info.json, SHA256SUMS and an optional Traditional
input ZIP named by build-info.hant. Its job sign then
waits for the maintainer's approval (environment "release"). The maintainer approves only after
steps 1-7 of this script passed: a signature can not be taken back, so nothing is signed for an
installer that was not rebuilt, compared and tested here. The job sign signs latest.json for the
installer, the job add-manifest adds latest.json + latest.json.sig to the draft, and step 8 checks
them. This script never creates or publishes a release and, by default, uploads nothing.

Steps (the exit code is the number of the step that stopped):
  1  preflight: the tag on origin is the local tag, VERSION and release notes at it, the tag's
     release is still a draft without latest.json(.sig) (the job sign is approved only after
     step 7; a manifest there already means it was approved too early: the script stops and
     names the ways on; --manifest-only expects them) (with --sign-local also: nothing signed yet
     for this version in the work folder, the signing key file exists and is passphrase-protected;
     only its PEM header is read)
  2  download the draft release's build files (a trial: the workflow run's artifact)
  3  gh attestation verify for every build file, including any separate Traditional input ZIP;
     SHA256SUMS, the dist archive and the files inside the installer agree; build-info matches
     scripts/toolchain.lock.json as it is in the tagged commit
  4  rebuild the tag locally in a clean git worktree with the same lock files and build time
  5  compare CI and local file by file (rules below); compare-report.json / compare-report.txt
  6  run makensis again on the CI dist archive: the result must be the CI installer, byte for byte
  7  e2e and smoke tests on the CI installer: the script waits until the maintainer has installed
     that installer, checks that the installed files are the CI dist's files (SHA-256 of every
     file in install-manifest.json), then runs the maintainer's hook (ZHIYI_RELEASE_HOOKS);
     the result is saved in finish-report.json (--manifest-only continues from it)
  8  the workflow's latest.json: names the run and asks the maintainer to approve its job sign,
     then waits (--wait minutes) until the draft holds latest.json + latest.json.sig; downloads
     them, gh attestation verify (made by the same workflow for this tag and commit), and checks:
     the signature verifies with the public key that the tagged source builds into the program
     (update/src/update_public_key.inc), and latest.json is byte for byte the manifest
     update_signing.py makes for the CI installer (version, file, url, size, sha256, the release
     notes of the tag; "published" is the day the workflow signed: a date, not before the build,
     not in the future). With --sign-local: sign latest.json here with the update key and check
     it the same way.
  9  check that the draft still holds the CI installer and the checked latest.json(.sig); upload
     nothing. With --sign-local: upload latest.json and latest.json.sig to the draft (gh release
     upload --clobber). Publishing stays a manual step.

Comparison rules (step 5):
  identical      downloaded files (models, n-gram, VAD, language packs, ONNX Runtime, DirectML),
                 copied files (data, skins, schemes, settings page, licenses, NSIS scripts),
                 generated dictionaries, aux-code packs, shuangpin tables, install-manifest.json,
                 install_payload.nsh
  program files  zhiyi*.exe/.dll/.ime: identical when both builds used the same cl, link and
                 Windows SDK; otherwise a structural check (machine, subsystem, sections, the
                 imported DLLs, the functions imported from every DLL but kernel32.dll, delay
                 imports, exports, version resource, no debug directory or build path), reported
                 as such. kernel32.dll functions are listed, not judged: the static C runtime of
                 another MSVC version imports other ones (e.g. TlsAlloc instead of FlsAlloc).
  VC runtime     identical when both shipped the same VC\\Redist folder; otherwise a valid
                 Authenticode signature by one of Microsoft's signer subjects (exact match) with a
                 Microsoft root, and the file version and SHA-256 CI recorded
The installer itself is shown to come from the CI dist by step 6, not by a local NSIS run.

Environment:
  ZHIYI_RELEASE_WORK   work folder (default: %TEMP%\\zhiyi-release\\v<version>)
  ZHIYI_UPDATE_KEY     --sign-local only: the update signing key (default
                       %USERPROFILE%\\.zhiyi-release\\update-signing.pem), passphrase-protected
                       (scripts/update_signing.py protect-key); the passphrase is asked for in step 8,
                       or taken from ZHIYI_UPDATE_KEY_PASSPHRASE
  ZHIYI_RELEASE_HOOKS  a .cmd the maintainer keeps outside the repository; called as
                       "<hooks> e2e <installer>" after that installer was installed: runs the e2e
                       and smoke tests, exit code 0 = passed
  ZHIYI_7Z             7z.exe (or Bandizip's bz.exe) to open the installer (scripts/check_installer.py)
Needs: git, gh (logged in), Python 3.13 with 'cryptography', Visual Studio with the MSVC tools of
scripts/toolchain.lock.json, and what package_laya.bat needs.
"""

from __future__ import annotations

import argparse
import datetime
import secrets
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zipfile
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parent
ROOT = SCRIPTS.parent
sys.path.insert(0, str(SCRIPTS))

import check_installer  # noqa: E402
import hant_pack  # noqa: E402
import toolchain_info  # noqa: E402

REPO = "dd1000001000/zhiyi_ime"
WORKFLOW = "release-installer.yml"
WORKFLOW_NAME = "Release installer"  # the name: line of .github/workflows/release-installer.yml
SIGNER_WORKFLOW = f"{REPO}/.github/workflows/{WORKFLOW}"
ARTIFACT = "zhiyi-windows-release"
# The update manifest the release workflow's jobs sign + add-manifest add to the draft.
MANIFEST_FILES = ("latest.json", "latest.json.sig")
POLL_SECONDS = 30  # step 8: how often the draft is looked at while the job sign waits
# Our programs (the build's own output): compared byte for byte only with the same toolchain.
PROGRAM_FILES = {
    "zhiyi_tsf_x64.dll": "x64", "zhiyi_ime_x64.ime": "x64", "zhiyi-resources.dll": "x64",
    "zhiyi-server.exe": "x64", "zhiyi-settings.exe": "x64", "zhiyi-skin.exe": "x64",
    "zhiyi-scheme.exe": "x64", "zhiyi-mcp.exe": "x64", "zhiyi-installer-helper.exe": "x64",
    "zhiyi_tsf_x86.dll": "x86", "zhiyi_ime_x86.ime": "x86",
    "zhiyi-ime-host-probe-x64.exe": "x64", "zhiyi-ime-host-probe-x86.exe": "x86",
}
VC_RUNTIME = set(toolchain_info.VC_RUNTIME_DLLS)
# The VC runtime DLLs are Microsoft's. Their Authenticode signer is one of these subjects, exactly
# (the 14.44 redist DLLs are signed as "Microsoft Windows" or "Microsoft Windows Software
# Compatibility Publisher", not as "Microsoft Corporation"), and the chain ends at a Microsoft root.
_MICROSOFT = "O=Microsoft Corporation, L=Redmond, S=Washington, C=US"
MICROSOFT_SIGNERS = {f"CN={name}, {_MICROSOFT}" for name in (
    "Microsoft Corporation", "Microsoft Windows", "Microsoft Windows Software Compatibility Publisher")}
MICROSOFT_ROOTS = {f"CN=Microsoft Root Certificate Authority {year}, {_MICROSOFT}" for year in ("2010", "2011")}
UNINSTALL_KEY = r"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\ZhiyiIME"
# Imports that differ with the static C runtime of another MSVC version: listed, not judged.
CRT_VARIABLE_IMPORTS = {"kernel32.dll"}


class Stop(Exception):
    def __init__(self, step: int, message: str):
        super().__init__(message)
        self.step = step


def say(message: str) -> None:
    print(message, flush=True)


def run(cmd: list[str], step: int, capture: bool = False, cwd: str | None = None,
        env: dict | None = None, check: bool = True, echo: bool = True) -> subprocess.CompletedProcess:
    if echo:
        say("  $ " + subprocess.list2cmdline(cmd))
    result = subprocess.run(cmd, cwd=cwd, env=env, capture_output=capture, text=True,
                            encoding="utf-8", errors="replace")
    if check and result.returncode != 0:
        detail = ((result.stderr or "") + (result.stdout or "")).strip() if capture else ""
        raise Stop(step, f"command failed ({result.returncode}): {cmd[0]} {detail[-2000:]}")
    return result


def sha256(path: Path) -> str:
    return toolchain_info.sha256_file(path)


def tree_hashes(folder: Path) -> dict[str, str]:
    hashes = {}
    for path in sorted(folder.rglob("*")):
        if path.is_file():
            hashes[path.relative_to(folder).as_posix()] = sha256(path)
    return hashes


def read_sums(path: Path) -> dict[str, str]:
    sums = {}
    for line in path.read_text(encoding="ascii").splitlines():
        if line.strip():
            digest, name = line.split("  ", 1)
            sums[name] = digest
    return sums


def version_numeric(version: str) -> str:
    match = re.fullmatch(r"(\d+)\.(\d+)\.(\d+)(?:-[0-9A-Za-z.-]+)?", version)
    if not match:
        raise Stop(1, f"not a version: {version}")
    return ".".join(match.groups()) + ".0"


# ---------------------------------------------------------------- PE structure (step 5)

def pe_summary(path: Path) -> dict:
    """What a structural comparison of two builds of the same source looks at."""
    data = path.read_bytes()
    if data[:2] != b"MZ":
        raise ValueError("not a PE file")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("no PE header")
    machine, sections_count, _, _, _, optional_size, characteristics = struct.unpack_from("<HHIIIHH", data, pe + 4)
    optional = pe + 24
    pe32plus = struct.unpack_from("<H", data, optional)[0] == 0x20B
    subsystem, dll_characteristics = struct.unpack_from("<HH", data, optional + 68)
    directories_at = optional + (108 if pe32plus else 92)
    directory_count = struct.unpack_from("<I", data, directories_at)[0]
    directories = [struct.unpack_from("<II", data, directories_at + 4 + 8 * i) for i in range(min(directory_count, 16))]
    sections = []
    table = optional + optional_size
    for i in range(sections_count):
        name, virtual_size, address, raw_size, raw_pointer = struct.unpack_from("<8sIIII", data, table + 40 * i)
        sections.append((name.rstrip(b"\0").decode("latin-1"), address, max(virtual_size, raw_size), raw_pointer))

    def offset(rva: int) -> int | None:
        for _, address, size, raw_pointer in sections:
            if address <= rva < address + size:
                return raw_pointer + rva - address
        return None

    def c_string(rva: int) -> str:
        at = offset(rva)
        if at is None:
            return "?"
        end = data.index(b"\0", at)
        return data[at:end].decode("latin-1")

    def thunk_names(rva: int) -> list[str]:
        names, size = [], 8 if pe32plus else 4
        at = offset(rva) if rva else None
        while at is not None:
            value = struct.unpack_from("<Q" if pe32plus else "<I", data, at)[0]
            if not value:
                break
            if value >> (63 if pe32plus else 31):
                names.append(f"#{value & 0xFFFF}")
            else:
                names.append(c_string((value & 0x7FFFFFFF) + 2))
            at += size
        return names

    def imports(directory: int, entry_size: int, name_at: int, names_at: tuple[int, ...]) -> dict[str, list[str]]:
        result = {}
        if len(directories) <= directory or not directories[directory][0]:
            return result
        at = offset(directories[directory][0])
        while at is not None:
            fields = struct.unpack_from(f"<{entry_size // 4}I", data, at)
            if not any(fields):
                break
            name_rva = fields[name_at // 4]
            thunk = next((fields[n // 4] for n in names_at if fields[n // 4]), 0)
            result[c_string(name_rva).lower()] = sorted(thunk_names(thunk))
            at += entry_size
        return result

    exports = []
    if directories and directories[0][0]:
        at = offset(directories[0][0])
        if at is not None:
            count, names_rva = struct.unpack_from("<I", data, at + 24)[0], struct.unpack_from("<I", data, at + 32)[0]
            names_at = offset(names_rva)
            exports = sorted(c_string(struct.unpack_from("<I", data, names_at + 4 * i)[0]) for i in range(count)) \
                if names_at is not None else []
    debug_types = []
    pdb_paths = []
    if len(directories) > 6 and directories[6][0]:
        at = offset(directories[6][0])
        for i in range(directories[6][1] // 28 if at is not None else 0):
            # IMAGE_DEBUG_DIRECTORY: Type at +12, PointerToRawData at +24.
            entry_type = struct.unpack_from("<I", data, at + 28 * i + 12)[0]
            raw_pointer = struct.unpack_from("<I", data, at + 28 * i + 24)[0]
            debug_types.append(entry_type)
            if entry_type == 2 and data[raw_pointer:raw_pointer + 4] == b"RSDS":
                end = data.index(b"\0", raw_pointer + 24)
                pdb_paths.append(data[raw_pointer + 24:end].decode("latin-1"))
    return {
        "machine": hex(machine),
        "characteristics": hex(characteristics),
        "subsystem": subsystem,
        "dll_characteristics": hex(dll_characteristics),
        "sections": [name for name, _, _, _ in sections],
        "imports": imports(1, 20, 12, (0, 16)),
        "delay_imports": imports(13, 32, 4, (16,)),
        "exports": exports,
        "file_version": toolchain_info.file_version(path),
        "debug_types": sorted(set(debug_types)),
        "pdb_paths": pdb_paths,
    }


def contains_path(path: Path, folders: list[str]) -> list[str]:
    """The folders (a build's source root) that appear in the binary, as ASCII or UTF-16."""
    data = path.read_bytes().lower()
    found = []
    for folder in folders:
        if not folder:
            continue
        for variant in {folder, folder.replace("\\", "/")}:
            needle = variant.lower()
            if needle.encode("utf-8") in data or needle.encode("utf-16-le") in data:
                found.append(folder)
                break
    return found


def compare_structure(ci_pe: dict, local_pe: dict) -> tuple[list[str], list[str]]:
    """(differences that fail, notes) of two pe_summary() results of builds with other toolchains."""
    failures, notes = [], []
    for key in ci_pe:
        if key in ("imports", "file_version") or ci_pe[key] == local_pe[key]:
            continue
        failures.append(key)
    ci_imports, local_imports = ci_pe["imports"], local_pe["imports"]
    if set(ci_imports) != set(local_imports):
        failures.append("imported DLLs (CI only: " + ", ".join(sorted(set(ci_imports) - set(local_imports)))
                        + "; local only: " + ", ".join(sorted(set(local_imports) - set(ci_imports))) + ")")
    for dll in sorted(set(ci_imports) & set(local_imports)):
        ci_names, local_names = set(ci_imports[dll]), set(local_imports[dll])
        if ci_names == local_names:
            continue
        detail = (f"{dll} CI only: {', '.join(sorted(ci_names - local_names)) or '-'}; "
                  f"local only: {', '.join(sorted(local_names - ci_names)) or '-'}")
        (notes if dll in CRT_VARIABLE_IMPORTS else failures).append(
            ("C runtime imports differ, " if dll in CRT_VARIABLE_IMPORTS else "imports differ, ") + detail)
    if ci_pe["file_version"] != local_pe["file_version"]:
        failures.append("file_version")
    return failures, notes


def installed_location() -> Path | None:
    """The installed input method's folder (InstallLocation of its uninstall entry), or None."""
    import winreg

    try:
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, UNINSTALL_KEY, 0,
                            winreg.KEY_READ | winreg.KEY_WOW64_64KEY) as key:
            location = winreg.QueryValueEx(key, "InstallLocation")[0]
    except OSError:
        return None
    return Path(location) if location else None


def installed_differences(dist: Path, installed: Path) -> tuple[int, list[str]]:
    """(files checked, problems): every file of dist's install-manifest.json must be installed with
    exactly the dist's bytes (uninstall.exe is written by the installer and is not compared)."""
    manifest = json.loads((dist / "install-manifest.json").read_text(encoding="utf-8"))
    names = [name for name in manifest["files"] if name != "uninstall.exe"] + ["install-manifest.json"]
    problems = []
    for name in names:
        source, target = dist / name, installed / name
        if not source.is_file():
            problems.append(f"{name}: not in the CI dist")
        elif not target.is_file():
            problems.append(f"{name}: not installed")
        elif sha256(source) != sha256(target):
            problems.append(f"{name}: the installed file is not the CI dist's")
    count = len(names)
    # A clean install can omit Traditional. When installed, check the shared
    # files against the CI lock independently of the runtime's timestamp cache.
    if (dist / hant_pack.LOCK).is_file():
        try:
            lock = json.loads((dist / hant_pack.LOCK).read_bytes())
            hant_pack.verify_lock(lock)
            maintenance = installed.parent / "maintenance"
            folder = maintenance / "hant" / lock["content_id"]
            if folder.exists():
                marker = json.loads((folder / "hant-pack.lock.json").read_bytes())
                if any(marker.get(k) != lock[k] for k in ("schema", "format", "content_id", "files")):
                    problems.append("Traditional pack: installed data record differs from the CI lock")
                count += len(lock["files"])
                for entry in lock["files"]:
                    path = folder / entry["path"]
                    if not path.is_file() or sha256(path) != entry["sha256"]:
                        problems.append(f"Traditional pack: missing or different {entry['path']}")
        except (OSError, ValueError, KeyError, TypeError, AttributeError) as error:
            problems.append(f"Traditional pack: cannot check installed data: {error}")
    return count, problems


def authenticode(path: Path) -> tuple[str, str, str]:
    """(status, signer subject, root subject of the signer's chain) by Get-AuthenticodeSignature."""
    # The path goes in through the environment: with -Command, PowerShell has no $args.
    script = ("$s = Get-AuthenticodeSignature -LiteralPath $env:ZHIYI_SIGNED_FILE; $root = ''; "
              "if ($s.SignerCertificate) { $c = New-Object System.Security.Cryptography.X509Certificates.X509Chain; "
              "[void]$c.Build($s.SignerCertificate); "
              "$root = $c.ChainElements[$c.ChainElements.Count - 1].Certificate.Subject }; "
              "Write-Output ($s.Status.ToString() + '|' + $s.SignerCertificate.Subject + '|' + $root)")
    result = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", script],
                            capture_output=True, text=True, errors="replace",
                            env=dict(os.environ, ZHIYI_SIGNED_FILE=str(path)))
    status, _, rest = result.stdout.strip().partition("|")
    subject, _, root = rest.partition("|")
    return status, subject, root


# ---------------------------------------------------------------- the release steps

class Release:
    def __init__(self, args):
        self.args = args
        tag = args.tag if args.tag.startswith("v") else "v" + args.tag
        self.tag = tag
        self.version = tag[1:]
        self.version_numeric = version_numeric(self.version)
        default_work = Path(tempfile.gettempdir()) / "zhiyi-release" / tag
        self.work = Path(args.work or os.environ.get("ZHIYI_RELEASE_WORK") or default_work)
        if args.dry_run:
            self.work = self.work.with_name(self.work.name + "-dry-run")
        self.ci = self.work / "ci"
        self.local = self.work / "local"
        self.release = self.work / "release"
        self.installer_name = f"zhiyi-v{self.version}-setup.exe"
        self.dist_zip_name = f"dist-v{self.version}.zip"
        self.key = Path(args.key or os.environ.get("ZHIYI_UPDATE_KEY")
                        or Path.home() / ".zhiyi-release" / "update-signing.pem")
        self.commit = ""
        # Sign here (the fallback) or check what the release workflow signed (the default).
        self.sign_local = bool(args.sign_local or args.resign or args.upload_only)
        self.ci_manifest = False  # step 8 checks the workflow's latest.json (set in step 2)
        self.ci_info: dict = {}
        self.run_id = args.run_id
        self.source: Path | None = None
        self.worktree_added = False
        self.report: dict = {"tag": tag, "dry_run": bool(args.dry_run), "steps": {}}

    # 1
    def preflight(self) -> None:
        say(f"[1] Preflight for {self.tag} (work folder {self.work})")
        a = self.args
        if a.commit:
            self.commit = a.commit
        else:
            result = run(["git", "-C", str(ROOT), "rev-parse", f"{self.tag}^{{commit}}"], 1, capture=True, check=False)
            if result.returncode != 0:
                if not a.dry_run:
                    raise Stop(1, f"no local tag {self.tag} (git fetch --tags)")
                self.commit = run(["git", "-C", str(ROOT), "rev-parse", "HEAD"], 1, capture=True).stdout.strip()
                say(f"  dry run: no tag {self.tag}, using HEAD {self.commit}")
            else:
                self.commit = result.stdout.strip()
        if not a.dry_run:
            remote = run(["git", "-C", str(ROOT), "ls-remote", "origin", f"refs/tags/{self.tag}^{{}}",
                          f"refs/tags/{self.tag}"], 1, capture=True).stdout.split()
            remote_commits = remote[0::2]
            if not remote_commits:
                raise Stop(1, f"{self.tag} is not on origin")
            peeled = [c for c, ref in zip(remote[0::2], remote[1::2]) if ref.endswith("^{}")] or remote_commits
            if peeled[0] != self.commit:
                raise Stop(1, f"origin's {self.tag} is {peeled[0]}, the local tag is {self.commit}")
        if not a.source_dir:
            version_at = run(["git", "-C", str(ROOT), "show", f"{self.commit}:VERSION"], 1, capture=True).stdout.strip()
            if version_at != self.version:
                raise Stop(1, f"VERSION at {self.commit[:12]} is {version_at}, not {self.version}")
            for language in ("zh-CN", "en-US"):
                note = f"{self.commit}:docs/release-notes/{self.version}.{language}.md"
                if run(["git", "-C", str(ROOT), "cat-file", "-e", note], 1, capture=True, check=False).returncode:
                    message = f"no release notes docs/release-notes/{self.version}.{language}.md at the tag"
                    if not a.dry_run:
                        raise Stop(1, message)
                    say(f"  dry run: {message}")
        if not a.dry_run:
            draft = self.draft_release(1)
            names = {asset["name"] for asset in draft.get("assets", [])}
            if self.sign_local:
                say("  --sign-local: reject the pending sign run of this tag on the web first, if one is still "
                    "waiting (Review deployments -> Reject): approved later, it would sign this version again")
                if "latest.json" in names and not (a.resign or a.upload_only):
                    raise Stop(1, f"the draft {self.tag} has a latest.json already (signed by the release "
                                  "workflow: run without --sign-local to check it; --resign replaces it with a "
                                  "local signature)")
            elif a.manifest_only:
                if all(name in names for name in MANIFEST_FILES):
                    say("  the draft has latest.json + latest.json.sig already (the job sign ran): step 8 checks them")
            elif any(name in names for name in MANIFEST_FILES):
                # The job sign may be approved only after steps 1-7 of this run passed: a signature can
                # not be taken back. A manifest on the draft now means it was approved before them.
                raise Stop(1, f"the draft {self.tag} has latest.json(.sig) already, before this run's steps 1-7: "
                              "the job sign was approved before the rebuild, the comparison and the e2e tests "
                              "(wrong order; that signature exists now, whatever these steps find). Either delete "
                              f"both from the draft (gh release delete-asset {self.tag} latest.json --repo {REPO} "
                              "--yes; the same for latest.json.sig), run this script again and, when it asks for "
                              "the approval after step 7, re-run the job sign of the workflow run and approve it "
                              "then; or, only if an earlier run of this script in the same work folder passed the "
                              "e2e tests for this tag before you approved, continue from it knowingly: "
                              f"python scripts/finish_release.py {self.tag} --manifest-only")
            missing_files = [name for name in self.release_files() if name not in names]
            if missing_files:
                raise Stop(1, f"the draft {self.tag} lacks {', '.join(missing_files)}")
            if self.sign_local and not a.upload_only:
                import update_signing

                # Only the path and the PEM header: the key itself is read in step 8.
                if not self.key.is_file():
                    raise Stop(1, f"no update signing key file at {self.key}")
                if not update_signing.key_file_is_encrypted(self.key):
                    raise Stop(1, f"the update signing key {self.key} has no passphrase: step 7 installs and runs "
                                  "the CI build on this computer, so the key file must be useless without its "
                                  "passphrase. Run: python scripts/update_signing.py protect-key "
                                  "(the same key and public key)")
        if a.upload_only:
            if not (self.release / "latest.json").exists():
                raise Stop(1, f"--upload-only: nothing signed in {self.release} yet")
        elif self.sign_local and (self.release / "latest.json").exists() and not a.resign:
            if self.earlier_report().get("steps", {}).get("signed", {}).get("by") == "release workflow":
                raise Stop(1, f"{self.release / 'latest.json'} is the release workflow's, checked by an earlier "
                              "run: --sign-local would replace it with a local signature; only --resign does "
                              "that (GitHub and mirrors must then all get the new pair)")
            raise Stop(1, f"{self.release / 'latest.json'} exists: {self.version} is signed already "
                          "(--upload-only uploads it again after a failed upload; --resign makes new "
                          "signature bytes, and GitHub and mirrors must then all get the new pair)")
        self.work.mkdir(parents=True, exist_ok=True)
        self.report["commit"] = self.commit
        say(f"  commit {self.commit}")

    def earlier_report(self) -> dict:
        """finish-report.json of an earlier run in this work folder ({} when there is none)."""
        try:
            return json.loads((self.work / "finish-report.json").read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return {}

    def save_report(self) -> None:
        self.work.mkdir(parents=True, exist_ok=True)
        (self.work / "finish-report.json").write_text(json.dumps(self.report, ensure_ascii=False, indent=2) + "\n",
                                                      encoding="utf-8")

    def read_build_info(self, directory: Path, step: int) -> dict:
        try:
            info = json.loads((directory / "build-info.json").read_text(encoding="utf-8"))
            hant_pack.release_archive(info, self.version)
            return info
        except (OSError, ValueError) as error:
            raise Stop(step, f"{directory / 'build-info.json'}: {error}") from error

    def release_files(self) -> list[str]:
        names = [self.installer_name, self.dist_zip_name, "build-info.json", "SHA256SUMS"]
        if "hant" in self.ci_info:
            names.append(self.ci_info["hant"]["name"])
        return names

    def draft_release(self, step: int, echo: bool = True) -> dict:
        """The tag's release as the workflow made it: it must exist and still be a draft."""
        result = run(["gh", "release", "view", self.tag, "--repo", REPO, "--json", "isDraft,assets,tagName"],
                     step, capture=True, check=False, echo=echo)
        if result.returncode != 0:
            raise Stop(step, f"no release {self.tag} on GitHub: the release workflow's draft-release job "
                             "has not run (or failed)")
        release = json.loads(result.stdout)
        if not release.get("isDraft"):
            raise Stop(step, f"the release {self.tag} is published: a published version is never signed again")
        return release

    # 2
    def download(self) -> None:
        say("[2] Release files")
        a = self.args
        if self.ci.exists():
            shutil.rmtree(self.ci)
        if a.ci_dir:
            if not a.dry_run:
                raise Stop(2, "--ci-dir is for trials only (--dry-run)")
            source = Path(a.ci_dir)
            self.ci_info = self.read_build_info(source, 2)
            self.ci.mkdir(parents=True)
            for name in self.release_files() + list(MANIFEST_FILES):
                if (source / name).is_file():
                    shutil.copyfile(source / name, self.ci / name)
            say(f"  dry run: files from {source}")
            self.choose_manifest_mode()
            return
        if not a.dry_run:
            cmd = ["gh", "release", "download", self.tag, "--repo", REPO, "--dir", str(self.ci)]
            run(cmd + ["--pattern", "build-info.json"], 2)
            self.ci_info = self.read_build_info(self.ci, 2)
            run(cmd + [arg for name in self.release_files() if name != "build-info.json"
                       for arg in ("--pattern", name)], 2)
            say(f"  downloaded the draft release's files to {self.ci}")
            self.choose_manifest_mode()
            return
        # A trial: the artifact of a manually started run (rehearsals make no release).
        if not self.run_id:
            event = "workflow_dispatch"
            cmd = ["gh", "run", "list", "--repo", REPO, "--workflow", WORKFLOW, "--event", event,
                   "--json", "databaseId,headSha,conclusion,status,headBranch,event,createdAt", "--limit", "50"]
            runs = json.loads(run(cmd, 2, capture=True).stdout)
            good = [r for r in runs if r["conclusion"] == "success" and r["headSha"] == self.commit]
            if not good:
                raise Stop(2, f"no successful {WORKFLOW} {event} run for {self.commit[:12]} "
                              f"({len(runs)} runs listed)")
            self.run_id = str(sorted(good, key=lambda r: r["createdAt"])[-1]["databaseId"])
        view = json.loads(run(["gh", "run", "view", str(self.run_id), "--repo", REPO, "--json",
                               "headSha,conclusion,event,headBranch,workflowName"], 2, capture=True).stdout)
        # gh run view has no "path" field; the workflow is checked by its name (the workflow file's name:).
        if view["workflowName"] != WORKFLOW_NAME:
            raise Stop(2, f"run {self.run_id} is a run of {view['workflowName']!r}, not {WORKFLOW_NAME!r}")
        if view["headSha"] != self.commit or view["conclusion"] != "success":
            raise Stop(2, f"run {self.run_id}: commit {view['headSha'][:12]}, {view['conclusion']}")
        run(["gh", "run", "download", str(self.run_id), "--repo", REPO, "-n", ARTIFACT, "-D", str(self.ci)], 2)
        self.report["run_id"] = self.run_id
        self.choose_manifest_mode()

    def choose_manifest_mode(self) -> None:
        """Step 8 checks the workflow's latest.json, or (--sign-local) signs one here."""
        present = [name for name in MANIFEST_FILES if (self.ci / name).is_file()]
        if self.sign_local:
            for name in present:
                (self.ci / name).unlink()
            return
        if not self.args.dry_run:
            # The job sign runs only after the maintainer approved it, after step 7: step 8 fetches it.
            self.ci_manifest = True
            return
        if len(present) == len(MANIFEST_FILES):
            self.ci_manifest = True
            return
        # A rehearsal (Run workflow) never signs: a trial then signs with a throwaway key.
        say("  dry run: no latest.json + .sig from the workflow (a rehearsal does not sign); step 8 signs with "
            "a throwaway key instead")

    def ci_file(self, name: str) -> Path:
        path = self.ci / name
        if not path.is_file():
            raise Stop(3, f"the release files have no {name}")
        return path

    # 3
    def verify_provenance(self) -> None:
        say("[3] Provenance")
        a = self.args
        self.ci_info = self.read_build_info(self.ci, 3)
        subjects = self.release_files()
        if self.ci_manifest and a.dry_run:
            # A trial on files that hold a manifest already (--ci-dir); a release gets it in step 8.
            subjects += list(MANIFEST_FILES)
        self.attest(subjects, 3)
        work = self.work / "check"
        try:
            count = check_installer.check(self.ci_file(self.installer_name), self.ci_file(self.dist_zip_name),
                                          self.ci_file("SHA256SUMS"), work)
        except check_installer.CheckError as error:
            raise Stop(3, str(error))
        if read_sums(self.ci_file("SHA256SUMS")).get("build-info.json") != sha256(self.ci_file("build-info.json")):
            raise Stop(3, "SHA256SUMS does not match build-info.json")
        dist = work / "dist"
        shutil.rmtree(work / "installer", ignore_errors=True)
        info = self.ci_info
        # A trial on artifacts built on this computer (--ci-dir) may come from a source copy without
        # git and from other tools: there these two checks only warn.
        local_trial = bool(a.ci_dir and a.dry_run)
        if info.get("version") != self.version:
            raise Stop(3, f"build-info.json is version {info.get('version')}, not {self.version}")
        if info.get("commit") != self.commit:
            message = f"build-info.json was built from {info.get('commit')}, not {self.commit}"
            if not local_trial:
                raise Stop(3, message)
            say("  dry run (--ci-dir): " + message)
        if info.get("installer", {}).get("sha256") != sha256(self.ci_file(self.installer_name)):
            raise Stop(3, "build-info.json names another installer")
        differences = toolchain_info.check(info, self.lock_at_commit(3))
        if differences:
            message = "CI toolchain differs from scripts/toolchain.lock.json at the tag: " + "; ".join(differences)
            if not local_trial:
                raise Stop(3, message)
            say("  dry run (--ci-dir): " + message)
        self.ci_dist = dist
        say(f"  SHA256SUMS, the dist archive, the installer's {count} files and build-info.json agree")

    def attest(self, names: list[str], step: int) -> None:
        """gh attestation verify: made by this repository's release workflow on a GitHub-hosted
        runner, for the tagged commit (a release: and for the tag)."""
        a = self.args
        attestation_dir = self.work / "attestation"
        attestation_dir.mkdir(parents=True, exist_ok=True)
        if a.skip_attestation:
            if not a.dry_run:
                raise Stop(step, "--skip-attestation is for trials only (--dry-run)")
            say("  dry run: attestation NOT verified (--skip-attestation)")
            return
        for name in names:
            cmd = ["gh", "attestation", "verify", str(self.ci_file(name)), "--repo", REPO,
                   "--signer-workflow", SIGNER_WORKFLOW, "--source-digest", self.commit,
                   "--deny-self-hosted-runners", "--format", "json"]
            if not a.dry_run:
                cmd += ["--source-ref", f"refs/tags/{self.tag}"]
            result = run(cmd, step, capture=True, check=False)
            if result.returncode != 0:
                detail = ((result.stderr or "") + (result.stdout or "")).strip()[-1500:]
                if name in MANIFEST_FILES:
                    raise Stop(step, f"{name} of the draft is not attested by {WORKFLOW} for {self.commit[:12]} "
                                     f"(not made by the job sign of this tag's run): {detail}")
                raise Stop(step, f"command failed ({result.returncode}): gh attestation verify {name} {detail}")
            (attestation_dir / f"{name}.json").write_text(result.stdout, encoding="utf-8")
            say(f"  attested: {name}")

    def file_at_commit(self, name: str, step: int) -> str:
        """A file as it is in the tagged commit (a trial with --source-dir: in that tree)."""
        if self.args.source_dir:
            return (Path(self.args.source_dir) / name).read_text(encoding="utf-8")
        return run(["git", "-C", str(ROOT), "show", f"{self.commit}:{name}"], step, capture=True).stdout

    def lock_at_commit(self, step: int) -> dict:
        """scripts/toolchain.lock.json of the tag, not of this working tree (it may have moved on)."""
        try:
            return json.loads(self.file_at_commit("scripts/toolchain.lock.json", step))
        except (OSError, ValueError) as error:
            raise Stop(step, f"no readable scripts/toolchain.lock.json at {self.commit[:12]}: {error}")

    # 4
    def rebuild(self) -> None:
        say("[4] Local rebuild")
        a = self.args
        if a.source_dir:
            if not a.dry_run:
                raise Stop(4, "--source-dir is for trials only (--dry-run)")
            self.source = Path(a.source_dir)
        else:
            self.source = self.work / "src"
            if self.source.exists():
                run(["git", "-C", str(ROOT), "worktree", "remove", "--force", str(self.source)], 4, check=False)
                if self.source.exists():
                    shutil.rmtree(self.source)
            # A worktree folder deleted by hand stays registered and would block "worktree add".
            run(["git", "-C", str(ROOT), "worktree", "prune"], 4, check=False)
            run(["git", "-C", str(ROOT), "worktree", "add", "--detach", str(self.source), self.commit], 4)
            self.worktree_added = True
        if a.skip_rebuild:
            if not a.dry_run:
                raise Stop(4, "--skip-rebuild is for trials only (--dry-run)")
            say("  dry run: using the existing local build in " + str(self.local))
            return
        if self.local.exists():
            shutil.rmtree(self.local)
        env = dict(os.environ)
        env.pop("ZHIYI_OUTPUT_DIR", None)
        env["ZHIYI_OUTPUT_DIR"] = str(self.local)
        env["SOURCE_DATE_EPOCH"] = str(self.ci_info["source_date_epoch"])
        env.setdefault("ZHIYI_DEPS_CACHE", str(ROOT / "tools-cache" / "downloads"))
        redist = self.ci_info.get("vc_redist", {}).get("dir_version") or ""
        batch = self.source / "package_laya.bat"
        cmd = ["cmd", "/d", "/c", str(batch), "--archive", "--vc-redist-version", redist]
        if "hant" in self.ci_info:
            cmd.append("--split-hant")
        if a.jobs:
            cmd += ["--jobs", str(a.jobs)]
        run(cmd, 4, cwd=str(self.source), env=env)

    # 5
    def compare(self) -> None:
        say("[5] Compare CI and local")
        local_zip = self.local / self.dist_zip_name
        if not local_zip.is_file():
            raise Stop(5, f"no local {local_zip}")
        local_dist = self.local / "dist-tree"
        if local_dist.exists():
            shutil.rmtree(local_dist)
        with zipfile.ZipFile(local_zip) as archive:
            archive.extractall(local_dist)
        local_info = self.read_build_info(self.local, 5)
        ci_info = self.ci_info
        ci_files, local_files = tree_hashes(self.ci_dist), tree_hashes(local_dist)
        if local_info.get("hant") != ci_info.get("hant"):
            raise Stop(5, "the local build and CI disagree on the Traditional archive")
        if "hant" in ci_info:
            name = ci_info["hant"]["name"]
            # The ZIP is outside both dist trees. Include it in the byte-for-byte comparison.
            ci_files[name] = sha256(self.ci_file(name))
            if ci_files[name] != ci_info["hant"]["sha256"]:
                raise Stop(5, f"the checked CI archive changed: {name}")
            if (self.local / name).is_file():
                local_files[name] = sha256(self.local / name)
        roots = [ci_info.get("source_root") or "", local_info.get("source_root") or ""]
        rows, failures = [], []

        def same_toolchain(arch: str) -> tuple[bool, str]:
            ci_build = ci_info.get("builds", {}).get(arch, {})
            local_build = local_info.get("builds", {}).get(arch, {})
            keys = ("cl_version", "link_version", "windows_sdk_version", "msvc_tools_version")
            same = all(ci_build.get(k) and ci_build.get(k) == local_build.get(k) for k in keys)
            detail = ", ".join(f"{k} CI {ci_build.get(k)} / local {local_build.get(k)}" for k in keys
                               if ci_build.get(k) != local_build.get(k))
            return same, detail

        same_redist = (ci_info.get("vc_redist", {}).get("dir_version")
                       == local_info.get("vc_redist", {}).get("dir_version"))
        for name in sorted(set(ci_files) | set(local_files)):
            ci_sha, local_sha = ci_files.get(name), local_files.get(name)
            row = {"file": name, "ci_sha256": ci_sha, "local_sha256": local_sha}
            base = name.rsplit("/", 1)[-1]
            if ci_sha is None or local_sha is None:
                row.update(category="presence", result="FAIL",
                           reason="only in " + ("local" if ci_sha is None else "CI"))
            elif name in PROGRAM_FILES:
                same, detail = same_toolchain(PROGRAM_FILES[name])
                row["category"] = "program"
                if same:
                    row.update(result="OK" if ci_sha == local_sha else "FAIL",
                               reason="same toolchain: must be identical")
                else:
                    ci_pe, local_pe = pe_summary(self.ci_dist / name), pe_summary(local_dist / name)
                    differences, notes = compare_structure(ci_pe, local_pe)
                    if notes:
                        row["notes"] = notes
                    leaks = contains_path(self.ci_dist / name, roots) + contains_path(local_dist / name, roots)
                    if ci_pe["pdb_paths"] or local_pe["pdb_paths"]:
                        differences.append("debug directory names a PDB")
                    if leaks:
                        differences.append("build path inside: " + ", ".join(sorted(set(leaks))))
                    if ci_sha == local_sha:
                        row.update(result="OK", reason="identical although the toolchains differ")
                    else:
                        row.update(result="FAIL" if differences else "STRUCTURE-OK",
                                   reason=(f"toolchains differ ({detail}): code bytes not compared; "
                                           + ("structure differs: " + "; ".join(differences) if differences
                                              else "machine, subsystem, sections, imported DLLs, imports "
                                                   "other than kernel32.dll, exports and version resource "
                                                   "agree, no PDB, no build path")
                                           + ("".join(f" [{note}]" for note in notes) if notes else "")))
            elif base in VC_RUNTIME and "/" not in name:
                row["category"] = "vc-runtime"
                if same_redist or ci_sha == local_sha:
                    row.update(result="OK" if ci_sha == local_sha else "FAIL",
                               reason="same VC runtime folder: must be identical")
                else:
                    status, subject, root = authenticode(self.ci_dist / name)
                    recorded = ci_info.get("vc_redist", {}).get("dlls", {}).get(base, {})
                    version = toolchain_info.file_version(self.ci_dist / name)
                    ok = (status == "Valid" and subject in MICROSOFT_SIGNERS and root in MICROSOFT_ROOTS
                          and version == recorded.get("file_version") and ci_sha == recorded.get("sha256"))
                    row.update(result="SIGNED-OK" if ok else "FAIL",
                               reason=f"VC runtime folders differ; Authenticode {status} by {subject[:60]} "
                                      f"(root {root[:50]}), "
                                      f"version {version} (CI recorded {recorded.get('file_version')})")
            else:
                row.update(category="identical", result="OK" if ci_sha == local_sha else "FAIL",
                           reason="data, downloads, copies and generated files must be identical")
            rows.append(row)
            if row["result"] == "FAIL":
                failures.append(row)
        report = {
            "tag": self.tag, "commit": self.commit,
            "ci_toolchain": ci_info.get("builds"), "local_toolchain": local_info.get("builds"),
            "ci_vc_redist": ci_info.get("vc_redist", {}).get("dir_version"),
            "local_vc_redist": local_info.get("vc_redist", {}).get("dir_version"),
            "files": rows,
        }
        (self.work / "compare-report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n",
                                                        encoding="utf-8")
        counts: dict[str, int] = {}
        for row in rows:
            counts[row["result"]] = counts.get(row["result"], 0) + 1
        lines = [f"Comparison of {self.tag} ({self.commit[:12]}): CI run {self.run_id or '-'} and a local rebuild",
                 "Results: " + ", ".join(f"{k} {v}" for k, v in sorted(counts.items()))]
        lines += [f"  {row['result']:<12} {row['file']}: {row['reason']}" for row in rows if row["result"] != "OK"]
        (self.work / "compare-report.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
        for line in lines:
            say("  " + line)
        self.report["steps"]["compare"] = counts
        if failures:
            raise Stop(5, f"{len(failures)} file(s) differ where they must not; see {self.work / 'compare-report.txt'}")

    # 6
    def remake_installer(self) -> None:
        say("[6] makensis again on the CI dist")
        makensis = self.args.makensis or str((self.source or ROOT) / "tools-cache" / "nsis-3.13" / "makensis.exe")
        if not os.path.isfile(makensis):
            raise Stop(6, f"no {makensis} (run scripts/fetch_deps.py --group nsis)")
        remake = self.work / "remake"
        if remake.exists():
            shutil.rmtree(remake)
        shutil.copytree(self.ci_dist, remake)
        epoch = int(self.ci_info["source_date_epoch"])
        for path in remake.rglob("*"):
            if path.is_file():
                os.utime(path, (epoch, epoch))
        run([makensis, "/INPUTCHARSET", "UTF8", f"/DVERSION={self.version}",
             f"/DVERSION_NUMERIC={self.version_numeric}", str(remake / "zhiyi-setup.nsi")], 6,
            cwd=str(remake), capture=True)
        remade = remake / self.installer_name
        if sha256(remade) != sha256(self.ci_file(self.installer_name)):
            raise Stop(6, f"makensis on the CI dist made {sha256(remade)}, the CI installer is "
                          f"{sha256(self.ci_file(self.installer_name))}")
        shutil.rmtree(remake)
        say("  identical: the CI installer is exactly NSIS's output for the CI dist")

    # 7
    def e2e(self) -> None:
        say("[7] e2e and smoke tests on the CI installer")
        hooks = os.environ.get("ZHIYI_RELEASE_HOOKS")
        if self.args.no_e2e:
            if not self.args.dry_run:
                raise Stop(7, "--no-e2e is for trials only (--dry-run)")
            say("  dry run: e2e NOT run (--no-e2e)")
            self.report["steps"]["e2e"] = "not run"
            return
        if not hooks or not os.path.isfile(hooks):
            raise Stop(7, "e2e not run: set ZHIYI_RELEASE_HOOKS to the hook script (or --dry-run --no-e2e)")
        installer = self.ci_file(self.installer_name)
        # Installing replaces the installed input method and asks for elevation: the maintainer does
        # it by hand, and the hook checks that this version is the installed one.
        if not self.args.installed:
            say("  Install this installer now (it replaces the installed input method):")
            say(f"    {installer}")
            import update_signing

            if not update_signing.has_console():
                raise Stop(7, "waiting for the install, but there is no console to answer; install it, "
                              "then run again with --installed")
            try:
                answer = input("  Press Enter when it is installed (or type q to stop): ").strip().lower()
            except EOFError:
                answer = "q"
            if answer.startswith("q"):
                raise Stop(7, "stopped before the e2e tests")
        # The tests must run on this installer's files, not on a local build of the same version.
        location = installed_location()
        if location is None or not location.is_dir():
            raise Stop(7, f"no installed Zhiyi IME found (InstallLocation of HKLM\\{UNINSTALL_KEY})")
        count, problems = installed_differences(self.ci_dist, location)
        if problems:
            raise Stop(7, f"the installed files in {location} are not the CI installer's ({len(problems)} of "
                          f"{count}): " + "; ".join(problems[:8]) + f". Install {installer} and run again.")
        say(f"  installed in {location}: all {count} files are the CI dist's")
        self.report["steps"]["installed_files"] = {"location": str(location), "checked": count}
        run(["cmd", "/d", "/c", hooks, "e2e", str(installer)], 7)
        self.report["steps"]["e2e"] = "passed"
        self.report["ci_files"] = {name: sha256(self.ci_file(name)) for name in self.release_files()}
        self.save_report()  # --manifest-only continues from here

    # 8
    def public_key_inc(self, step: int) -> Path:
        """The public key the tagged program is built with (a trial may name another one)."""
        if self.args.public_key_inc:
            if not self.args.dry_run:
                raise Stop(step, "--public-key-inc is for trials only (--dry-run)")
            return Path(self.args.public_key_inc)
        return (self.source or ROOT) / "update" / "src" / "update_public_key.inc"

    def manifest_problems(self, public_key_inc: Path) -> list[str]:
        """update_signing.check_manifest on <work>/release/latest.json(.sig) for the CI installer."""
        import update_signing

        epoch = int(self.ci_info["source_date_epoch"])
        built = datetime.datetime.fromtimestamp(epoch, tz=datetime.timezone.utc).date()
        return update_signing.check_manifest(
            (self.release / "latest.json").read_bytes(),
            (self.release / "latest.json.sig").read_text(encoding="ascii"),
            self.release / self.installer_name, self.version,
            (self.source or ROOT) / "docs" / "release-notes", public_key_inc,
            earliest=built - datetime.timedelta(days=1))

    def release_run(self) -> dict | None:
        """The workflow run that built this tag (pushed tag, this commit), newest first."""
        cmd = ["gh", "run", "list", "--repo", REPO, "--workflow", WORKFLOW, "--event", "push", "--json",
               "databaseId,headSha,headBranch,status,conclusion,url,createdAt", "--limit", "50"]
        result = run(cmd, 8, capture=True, check=False)
        if result.returncode != 0:
            return None
        runs = [r for r in json.loads(result.stdout or "[]")
                if r.get("headBranch") == self.tag and r.get("headSha") == self.commit]
        return sorted(runs, key=lambda r: r.get("createdAt", ""))[-1] if runs else None

    def run_state(self, run_id) -> dict:
        result = run(["gh", "run", "view", str(run_id), "--repo", REPO, "--json", "status,conclusion"], 8,
                     capture=True, check=False, echo=False)
        return json.loads(result.stdout) if result.returncode == 0 and result.stdout.strip() else {}

    def wait_for_manifest(self) -> None:
        """Step 8, a release: the job sign signs only after the maintainer approved it, which the
        maintainer does now that steps 1-7 passed. Waits until the draft holds both files."""
        draft = self.draft_release(8)
        names = {asset["name"] for asset in draft.get("assets", [])}
        if all(name in names for name in MANIFEST_FILES):
            return
        workflow_run = self.release_run()
        where = workflow_run["url"] if workflow_run else (f"https://github.com/{REPO}/actions/workflows/{WORKFLOW} "
                                                           f"(the run of {self.tag})")
        say("  Steps 1-7 passed. Now approve the signing in the browser:")
        say(f"    {where}")
        say(f"    Review deployments -> release -> Approve and deploy (check first: tag {self.tag}, "
            f"commit {self.commit[:12]})")
        say("  The job sign then signs latest.json for this installer, add-manifest adds it to the draft.")
        wait = max(0, int(self.args.wait))
        resume = f"python scripts/finish_release.py {self.tag} --manifest-only"
        local = (f"to sign here instead, reject the waiting job sign on the web first (Review deployments -> "
                 f"Reject), then: python scripts/finish_release.py {self.tag} --sign-local")
        say("  GitHub keeps the approval open for at most 30 days; then the job sign fails (Re-run it, or sign "
            "here with --sign-local).")
        if wait == 0:
            raise Stop(8, f"not waiting (--wait 0); after the approval: {resume}; {local}")
        say(f"  waiting up to {wait} min for latest.json + latest.json.sig in the draft (Ctrl+C stops; "
            f"later: {resume})")
        deadline = time.monotonic() + wait * 60
        try:
            while True:
                time.sleep(POLL_SECONDS)
                # The run's state first, then the draft: a run that had finished before the draft was
                # looked at has added the manifest already (add-manifest is its last job).
                state = self.run_state(workflow_run["databaseId"]) if workflow_run else {}
                draft = self.draft_release(8, echo=False)
                names = {asset["name"] for asset in draft.get("assets", [])}
                if all(name in names for name in MANIFEST_FILES):
                    say("  the draft has latest.json + latest.json.sig")
                    return
                if state.get("status") == "completed":
                    raise Stop(8, f"the workflow run finished ({state.get('conclusion')}) and the draft has no "
                                  "latest.json(.sig): the signing was rejected or failed (secrets of the environment "
                                  f"release?). Fix it and re-run the failed jobs, then: {resume}; or sign here "
                                  f"(no job sign of this tag may still be waiting for approval: reject it on the "
                                  f"web first): python scripts/finish_release.py {self.tag} --sign-local")
                if time.monotonic() >= deadline:
                    raise Stop(8, f"no latest.json(.sig) in the draft after {wait} min; after the approval: "
                                  f"{resume}; {local}")
        except KeyboardInterrupt:
            raise Stop(8, f"stopped waiting; after the approval: {resume}; {local}")

    def fetch_ci_manifest(self) -> None:
        """Step 8, a release: wait for the workflow's latest.json(.sig), download and attest them."""
        self.wait_for_manifest()
        for name in MANIFEST_FILES:
            (self.ci / name).unlink(missing_ok=True)
        cmd = ["gh", "release", "download", self.tag, "--repo", REPO, "--dir", str(self.ci)]
        for name in MANIFEST_FILES:
            cmd += ["--pattern", name]
        run(cmd, 8)
        # Made by this tag's run of the workflow (the job attest-manifest), not uploaded by anyone
        # else who holds the key.
        self.attest(list(MANIFEST_FILES), 8)

    def resume_after_e2e(self) -> None:
        """--manifest-only: an earlier run of this tag passed steps 1-7 in this work folder."""
        say("[2-7] From the earlier run (--manifest-only)")
        report = self.earlier_report()
        report_path = self.work / "finish-report.json"
        if not report:
            raise Stop(8, f"no {report_path}: run without --manifest-only first")
        if report.get("commit") != self.commit or report.get("tag") != self.tag or report.get("dry_run"):
            raise Stop(8, f"{report_path} is for {report.get('tag')} {str(report.get('commit'))[:12]}"
                          f"{' (a trial)' if report.get('dry_run') else ''}")
        if report.get("steps", {}).get("e2e") != "passed":
            raise Stop(8, f"{report_path}: the e2e tests did not pass in the earlier run")
        self.check_recorded_files(report)
        # The release notes and the public key as they are in the tagged commit.
        tag_files = self.work / "tag-files"
        shutil.rmtree(tag_files, ignore_errors=True)
        for name in ("update/src/update_public_key.inc",
                     f"docs/release-notes/{self.version}.zh-CN.md", f"docs/release-notes/{self.version}.en-US.md"):
            (tag_files / name).parent.mkdir(parents=True, exist_ok=True)
            (tag_files / name).write_bytes(self.file_at_commit(name, 8).encode("utf-8"))
        self.source = tag_files
        self.report = report
        self.report.setdefault("steps", {}).pop("signed", None)
        self.ci_manifest = True
        say(f"  {report_path}: e2e passed for the same {len(self.release_files())} build files")

    def check_recorded_files(self, report: dict) -> None:
        self.ci_info = self.read_build_info(self.ci, 8)
        recorded = report.get("ci_files") or {}
        for name in self.release_files():
            path = self.ci / name
            if not path.is_file() or recorded.get(name) != sha256(path):
                raise Stop(8, f"{path} is not the file the earlier run checked")

    def check_ci_manifest(self) -> None:
        say("[8] Check the latest.json the release workflow signed")
        if not self.args.dry_run:
            self.fetch_ci_manifest()
        self.release.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(self.ci_file(self.installer_name), self.release / self.installer_name)
        for name in MANIFEST_FILES:
            shutil.copyfile(self.ci_file(name), self.release / name)
        public_key_inc = self.public_key_inc(8)
        problems = self.manifest_problems(public_key_inc)
        if problems:
            raise Stop(8, "the draft's latest.json is not good: " + "; ".join(problems))
        data = json.loads((self.release / "latest.json").read_text(encoding="utf-8"))
        say(f"  latest.json.sig verifies with {public_key_inc}; latest.json is exactly the manifest of "
            f"{self.installer_name} (published {data['published']}, signed by the workflow)")
        self.report["steps"]["signed"] = {"by": "release workflow", "public_key": str(public_key_inc),
                                          "published": data["published"],
                                          "latest_json_sha256": sha256(self.release / "latest.json"),
                                          "latest_json_sig_sha256": sha256(self.release / "latest.json.sig")}

    def sign(self) -> None:
        say("[8] Sign latest.json")
        import update_signing

        self.release.mkdir(parents=True, exist_ok=True)
        installer = self.release / self.installer_name
        shutil.copyfile(self.ci_file(self.installer_name), installer)
        source = self.source or ROOT
        public_key_inc = self.public_key_inc(8)
        key = self.key
        if self.args.dry_run:
            # A trial never touches the release key: a throwaway key in the work folder, and its own
            # public key to check the result. Such a latest.json is useless for a release.
            from cryptography.hazmat.primitives import serialization
            from cryptography.hazmat.primitives.asymmetric import ec

            throwaway = self.work / "dry-run-key"
            throwaway.mkdir(exist_ok=True)
            private_key = ec.generate_private_key(ec.SECP256R1())
            key = throwaway / "throwaway.pem"
            # Encrypted like the release key, so a trial takes the same path through update_signing.
            passphrase = secrets.token_urlsafe(24).encode("ascii")
            key.write_bytes(private_key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                                      serialization.BestAvailableEncryption(passphrase)))
            public_key_inc = throwaway / "throwaway_public_key.inc"
            public_key_inc.write_text(f'"{update_signing.public_key_base64(private_key)}"\n', encoding="utf-8")
            say(f"  dry run: signing with a throwaway key ({key}), not the release key")
        else:
            passphrase = None  # update_signing asks for it (or ZHIYI_UPDATE_KEY_PASSPHRASE)
        manifest = update_signing.write_manifest(installer, self.version, self.release, key,
                                                 public_key_inc=public_key_inc,
                                                 notes_dir=source / "docs" / "release-notes",
                                                 passphrase=passphrase)
        # The same check as for the workflow's manifest (step 8 without --sign-local).
        problems = self.manifest_problems(public_key_inc)
        if problems:
            raise Stop(8, "; ".join(problems))
        say(f"  {manifest} + .sig, checked with {public_key_inc}")
        self.report["steps"]["signed"] = {"by": "local key", "public_key": str(public_key_inc),
                                          "latest_json_sha256": sha256(manifest)}

    # 9 again (--upload-only)
    def recheck_signed(self) -> None:
        """After a failed upload: the earlier run of this tag got through step 8; check its files."""
        import update_signing

        say("[8] Files signed by the earlier run (--upload-only)")
        report_path = self.work / "finish-report.json"
        if not report_path.is_file():
            raise Stop(8, f"no {report_path}: the earlier run did not reach step 9")
        report = json.loads(report_path.read_text(encoding="utf-8"))
        if report.get("commit") != self.commit or report.get("tag") != self.tag:
            raise Stop(8, f"{report_path} is for {report.get('tag')} {str(report.get('commit'))[:12]}")
        if bool(report.get("dry_run")) != bool(self.args.dry_run):
            raise Stop(8, f"{report_path} is from a {'trial' if report.get('dry_run') else 'release'} run")
        steps = report.get("steps", {})
        if not self.args.dry_run and steps.get("e2e") != "passed":
            raise Stop(8, f"{report_path}: the e2e tests did not pass in the earlier run")
        if not self.args.dry_run or report.get("ci_files"):
            self.check_recorded_files(report)
        else:
            self.ci_info = self.read_build_info(self.ci, 8)
        signed = steps.get("signed", {})
        if signed.get("by") == "release workflow":
            raise Stop(8, f"{report_path}: the earlier run checked the release workflow's latest.json; there is "
                          "nothing of this computer's to upload")
        if signed.get("latest_json_sha256") != sha256(self.release / "latest.json"):
            raise Stop(8, f"{self.release / 'latest.json'} is not the one the earlier run signed")
        if self.args.dry_run:
            public_key_inc = Path(signed.get("public_key", ""))
        else:
            # The public key the tagged program is built with, not this working tree's.
            public_key_inc = self.work / "update_public_key.inc"
            public_key_inc.write_text(self.file_at_commit("update/src/update_public_key.inc", 8), encoding="utf-8")
        if not public_key_inc.is_file() or not update_signing.verify_file(
                self.release / "latest.json", self.release / "latest.json.sig", public_key_inc):
            raise Stop(8, "latest.json.sig does not verify with the tag's public key")
        installer = self.ci_file(self.installer_name)
        data = json.loads((self.release / "latest.json").read_text(encoding="utf-8"))
        expected_url = f"{update_signing.DOWNLOAD_PREFIX}{self.tag}/{self.installer_name}"
        if data.get("sha256") != sha256(installer) or data.get("url") != expected_url:
            raise Stop(8, f"latest.json names {data.get('url')} / {data.get('sha256')}")
        self.report = report
        say("  latest.json and latest.json.sig verify and name the CI installer")

    def stage_release_files(self) -> list[str]:
        """Keep the dist and the ZIP together for offline verification of a split installer."""
        names = self.release_files()
        if "hant" not in self.ci_info:
            names.remove(self.dist_zip_name)  # keep the bundled release folder as before
        self.release.mkdir(parents=True, exist_ok=True)
        for name in names:
            source = self.ci_file(name)
            if name != self.installer_name or not (self.release / name).exists():
                shutil.copyfile(source, self.release / name)
            if self.report.get("ci_files") and sha256(self.release / name) != self.report["ci_files"].get(name):
                raise Stop(9, f"{name} changed after the e2e tests")
        return names

    # 9
    def upload(self) -> None:
        say("[9] Add the update manifest to the draft release")
        names = self.stage_release_files()
        for name in (self.installer_name, "latest.json", "latest.json.sig"):
            if not (self.release / name).is_file():
                raise Stop(9, f"{name} missing in {self.release}")
        installer_sha = sha256(self.ci_file(self.installer_name))
        if sha256(self.release / self.installer_name) != installer_sha:
            raise Stop(9, "the installer in the release folder is not the CI installer")
        (self.work / "finish-report.json").write_text(json.dumps(self.report, ensure_ascii=False, indent=2) + "\n",
                                                      encoding="utf-8")
        if self.ci_manifest:
            if self.args.dry_run:
                say("  dry run: the workflow's latest.json + .sig checked; nothing to upload")
                return
            # The draft must still be a draft and still hold exactly the files checked above.
            draft = self.draft_release(9)
            for name in names + list(MANIFEST_FILES):
                self.check_draft_asset(draft, name)
            say(f"  the draft {self.tag} holds the checked installer, latest.json and latest.json.sig; "
                "nothing uploaded")
            self.next_steps()
            return
        manifest = [str(self.release / "latest.json"), str(self.release / "latest.json.sig")]
        upload = ["gh", "release", "upload", self.tag, "--repo", REPO, "--clobber"] + manifest
        if self.args.dry_run:
            say("  dry run: nothing is uploaded (throwaway signature); a release would run:")
            say("    " + subprocess.list2cmdline(upload))
            return
        # The draft must still be a draft and still hold the very installer checked above.
        draft = self.draft_release(9)
        for name in names:
            self.check_draft_asset(draft, name)
        if self.args.no_upload:
            say("  not uploaded (--no-upload); to add the manifest to the draft:")
            say("    " + subprocess.list2cmdline(upload))
        else:
            run(upload, 9)
            say(f"  latest.json and latest.json.sig added to the draft {self.tag}")
        self.next_steps()

    def check_draft_asset(self, draft: dict, name: str) -> None:
        """The draft's asset name is the file checked in <work>/release (SHA-256, or the size when
        gh reports no digest)."""
        path = self.release / name
        asset = next((x for x in draft.get("assets", []) if x.get("name") == name), None)
        if asset is None:
            raise Stop(9, f"the draft {self.tag} has no {name} any more")
        checked = sha256(path)
        digest = (asset.get("digest") or "").removeprefix("sha256:")
        if digest and digest != checked:
            raise Stop(9, f"the draft's {name} is {digest}, the checked one is {checked}")
        if not digest and asset.get("size") != path.stat().st_size:
            raise Stop(9, f"the draft's {name} has another size than the checked one")

    def next_steps(self) -> None:
        say("  next, by hand, in the order of the maintainer's release checklist (mirror files first,")
        say("  then publish the draft, then the mirror's manifest):")
        say(f"    gh release view {self.tag} --repo {REPO}")
        say(f"    gh release edit {self.tag} --repo {REPO} --draft=false --latest")

    def cleanup(self) -> None:
        if self.worktree_added and self.source is not None and not self.args.keep_worktree:
            run(["git", "-C", str(ROOT), "worktree", "remove", "--force", str(self.source)], 10, check=False)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("tag", help="v<version>, e.g. v1.8.0")
    parser.add_argument("--work", help="work folder (default: ZHIYI_RELEASE_WORK or %%TEMP%%\\zhiyi-release\\<tag>)")
    parser.add_argument("--key", help="update signing key (default: ZHIYI_UPDATE_KEY or the usual path)")
    parser.add_argument("--run-id", help="trials: the manually started run (default: the newest successful one)")
    parser.add_argument("--makensis", help="makensis.exe for step 6 (default: NSIS from fetch_deps.py)")
    parser.add_argument("--jobs", type=int, help="build jobs for the local rebuild")
    parser.add_argument("--installed", action="store_true",
                        help="step 7: the CI installer is installed already (no question)")
    parser.add_argument("--no-upload", action="store_true",
                        help="step 9: only print the gh release upload command")
    parser.add_argument("--wait", type=int, default=120, metavar="MINUTES",
                        help="step 8: how long to wait for the approved job sign (default 120; 0: do not wait)")
    parser.add_argument("--manifest-only", action="store_true",
                        help="steps 8 and 9 only: an earlier run in the same work folder passed the e2e tests "
                             "and stopped while waiting for the approval of the job sign")
    parser.add_argument("--sign-local", action="store_true",
                        help="fallback for a draft that gets no latest.json from the workflow (1.8.0, or the job "
                             "sign failed or was rejected): step 8 signs with the local update key, step 9 uploads "
                             "latest.json(.sig). Reject the pending sign run on the web first (Review deployments "
                             "-> Reject), so that no second signature is made for this version later")
    parser.add_argument("--resign", action="store_true",
                        help="--sign-local although latest.json exists (on the draft or in the work folder); "
                             "replaces it with new signature bytes")
    parser.add_argument("--upload-only", action="store_true",
                        help="after a failed --sign-local upload: re-check what the earlier run signed (work "
                             "folder) and upload it; nothing is rebuilt or signed again")
    parser.add_argument("--keep-worktree", action="store_true", help="keep the rebuild's git worktree")
    trial = parser.add_argument_group("trials (only with --dry-run; the result can never be released)")
    trial.add_argument("--dry-run", action="store_true",
                       help="accept a manually started run; check its latest.json(.sig) if it has them, else "
                            "sign with a throwaway key; upload nothing")
    trial.add_argument("--no-e2e", action="store_true", help="skip the e2e hook")
    trial.add_argument("--skip-attestation", action="store_true", help="artifacts not from GitHub")
    trial.add_argument("--ci-dir", help="the release files on disk, including any ZIP named by build-info.hant")
    trial.add_argument("--source-dir", help="a source tree to rebuild in instead of a git worktree")
    trial.add_argument("--commit", help="commit the artifacts are for (default: the tag's)")
    trial.add_argument("--skip-rebuild", action="store_true", help="compare with an earlier rebuild in <work>/local")
    trial.add_argument("--public-key-inc", help="step 8: check with this public key file instead of the tag's")
    args = parser.parse_args(argv)
    if args.upload_only and args.resign:
        parser.error("--upload-only uploads what is signed; --resign signs again: not both")
    if args.manifest_only and (args.sign_local or args.resign or args.upload_only or args.dry_run):
        parser.error("--manifest-only checks the workflow's latest.json of a release: not with --sign-local, "
                     "--resign, --upload-only or --dry-run")
    release = Release(args)
    started = datetime.datetime.now()
    try:
        release.preflight()
        if args.upload_only:
            release.recheck_signed()
        elif args.manifest_only:
            release.resume_after_e2e()
            release.check_ci_manifest()
        else:
            release.download()
            release.verify_provenance()
            release.rebuild()
            release.compare()
            release.remake_installer()
            release.e2e()
            if release.ci_manifest:
                release.check_ci_manifest()
            else:
                release.sign()
        release.upload()
    except Stop as stop:
        say(f"\nSTOPPED at step {stop.step}: {stop}")
        return stop.step
    finally:
        release.cleanup()
    say(f"\n{'Trial finished' if args.dry_run else 'Draft ready to publish'}: {release.release} "
        f"({(datetime.datetime.now() - started).seconds // 60} min)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
