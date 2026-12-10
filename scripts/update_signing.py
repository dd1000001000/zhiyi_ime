#!/usr/bin/env python3
# Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
"""Signing key and update manifest for Settings > Updates (update/include/cxxime/update.h).

  genkey      create the private key (once, on the release machine), protected by a passphrase,
              and write its public key into update/src/update_public_key.inc
  protect-key protect an existing key file that has no passphrase yet (same key, same public key)
  pubkey      write the public key of an existing private key into update_public_key.inc
  manifest    write latest.json and latest.json.sig for an installer WITHOUT any of the release
              checks; refused unless --unchecked is given. Releases are signed by the job "sign"
              of .github/workflows/release-installer.yml (ci-sign below), or, as a fallback, by
              scripts/finish_release.py --sign-local after it checked the installer.
  ci-sign     the release workflow's signing step: checks the verified installer against
              SHA256SUMS, build-info.json, the tag and the release notes, signs latest.json, and
              checks the result with the public key of the checked-out source (runs only in
              GitHub Actions, for a pushed tag v<version>)
  check       check a release's latest.json + .sig against its installer: the signature with the
              public key the program ships, and every byte of the manifest against the one this
              script makes for that installer (finish_release.py step 8 does the same)
  sign        write <file>.sig for a file as it is
  verify-pub  check a signature with the public key the program ships (update_public_key.inc):
              no private key needed, for anyone who wants to check a release's latest.json

  python scripts/update_signing.py verify-pub latest.json latest.json.sig
  python scripts/update_signing.py check --installer zhiyi-v1.8.1-setup.exe --version 1.8.1 latest.json

The private key (default %USERPROFILE%\\.zhiyi-release\\update-signing.pem, or the
ZHIYI_UPDATE_KEY variable) is never in the repository. From 1.8.1 on, the release workflow signs
with it: the key file (encrypted with a passphrase) and the passphrase are the secrets
ZHIYI_UPDATE_KEY_PEM and ZHIYI_UPDATE_KEY_PASSPHRASE of the GitHub environment "release", which
needs the maintainer's approval for every run and accepts only v* tags; the maintainer approves only
after finish_release.py rebuilt, compared and tested the installer (a signature can not be taken
back). Only the signing step gets them, and the key file is deleted when the job ends. The passphrase is asked for when the key is
used, or taken from ZHIYI_UPDATE_KEY_PASSPHRASE. Keep a backup; without it, users can only move to
a new key by installing a release by hand.
"""

from __future__ import annotations

import argparse
import base64
import datetime
import getpass
import hashlib
import json
import os
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PUBLIC_KEY_INC = ROOT / "update" / "src" / "update_public_key.inc"
DOWNLOAD_PREFIX = "https://github.com/dd1000001000/zhiyi_ime/releases/download/"
LANGUAGES = ("zh-CN", "en-US")


def default_key_path() -> Path:
    configured = os.environ.get("ZHIYI_UPDATE_KEY")
    if configured:
        return Path(configured)
    return Path.home() / ".zhiyi-release" / "update-signing.pem"


def crypto():
    try:
        from cryptography.hazmat.primitives import hashes, serialization
        from cryptography.hazmat.primitives.asymmetric import ec, utils
    except ImportError:  # pragma: no cover - reported to the release manager
        sys.exit("update_signing.py needs the Python 'cryptography' package")
    return hashes, serialization, ec, utils


PASSPHRASE_VARIABLE = "ZHIYI_UPDATE_KEY_PASSPHRASE"
MIN_PASSPHRASE = 12


def pem_is_encrypted(data: bytes) -> bool:
    """A PEM private key protected by a passphrase (PKCS#8 or the old OpenSSL format)."""
    # (spelled apart, so that the repository's private-key scan does not take this line for a key)
    return b"-----BEGIN ENCRYPTED PRIVATE " + b"KEY-----" in data or b"Proc-Type: 4,ENCRYPTED" in data


def key_file_is_encrypted(path: Path) -> bool:
    """Looks only at the PEM header lines of the key file (not at the key)."""
    with path.open("rb") as stream:
        return pem_is_encrypted(stream.read(256))


def has_console() -> bool:
    """A person can type here. On Windows isatty() is also true for NUL, and getpass then waits on
    the console forever: the input handle must be a real console."""
    try:
        if not sys.stdin or not sys.stdin.isatty():
            return False
    except (AttributeError, ValueError):
        return False
    if os.name != "nt":
        return True
    import ctypes
    import msvcrt

    mode = ctypes.c_uint32()
    try:
        handle = msvcrt.get_osfhandle(sys.stdin.fileno())
    except OSError:
        return False
    return bool(ctypes.windll.kernel32.GetConsoleMode(ctypes.c_void_p(handle), ctypes.byref(mode)))


def ask_passphrase(prompt: str) -> bytes:
    configured = os.environ.get(PASSPHRASE_VARIABLE)
    if configured:
        return configured.encode("utf-8")
    if not has_console():
        raise SystemExit(f"the key needs its passphrase: no console to ask on, and {PASSPHRASE_VARIABLE} "
                         "is not set")
    return getpass.getpass(prompt).encode("utf-8")


def ask_new_passphrase() -> bytes:
    configured = os.environ.get(PASSPHRASE_VARIABLE)
    if configured:
        passphrase = configured
    elif not has_console():
        raise SystemExit(f"no console to ask for the new passphrase on, and {PASSPHRASE_VARIABLE} is not set")
    else:
        passphrase = getpass.getpass("New passphrase for the update key: ")
        if getpass.getpass("The same passphrase again: ") != passphrase:
            raise SystemExit("the two passphrases differ; nothing written")
    if len(passphrase) < MIN_PASSPHRASE:
        raise SystemExit(f"a passphrase of at least {MIN_PASSPHRASE} characters, please; nothing written")
    return passphrase.encode("utf-8")


def load_private_key(path: Path, passphrase: bytes | None = None):
    """The key in path; a passphrase-protected one asks for its passphrase (or uses passphrase)."""
    _, serialization, _, _ = crypto()
    if not path.is_file():
        raise SystemExit(f"no update signing key at {path} (run: update_signing.py genkey)")
    data = path.read_bytes()
    password = None
    if pem_is_encrypted(data):
        password = passphrase if passphrase is not None else ask_passphrase(f"Passphrase for {path}: ")
    try:
        return serialization.load_pem_private_key(data, password=password)
    except (TypeError, ValueError):
        raise SystemExit(f"cannot open the key {path}: wrong passphrase, or not a PEM private key") from None


def encrypted_pem(private_key, passphrase: bytes) -> bytes:
    _, serialization, _, _ = crypto()
    return private_key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                     serialization.BestAvailableEncryption(passphrase))


def public_key_base64(private_key) -> str:
    numbers = private_key.public_key().public_numbers()
    raw = numbers.x.to_bytes(32, "big") + numbers.y.to_bytes(32, "big")
    return base64.b64encode(raw).decode("ascii")


def write_public_key_inc(private_key) -> None:
    PUBLIC_KEY_INC.write_text(
        "// Generated by scripts/update_signing.py: the public half of the update signing key\n"
        "// (ECDSA P-256, X || Y, base64). Replace only together with a release installed by hand.\n"
        f'"{public_key_base64(private_key)}"\n',
        encoding="utf-8",
        newline="\r\n",
    )
    print(f"public key written to {PUBLIC_KEY_INC.relative_to(ROOT)}")


def sign(private_key, data: bytes) -> str:
    hashes, _, ec, utils = crypto()
    der = private_key.sign(data, ec.ECDSA(hashes.SHA256()))
    r, s = utils.decode_dss_signature(der)
    return base64.b64encode(r.to_bytes(32, "big") + s.to_bytes(32, "big")).decode("ascii")


def verify(private_key, data: bytes, signature: str) -> None:
    verify_with_public_key(private_key.public_key(), data, signature)


def verify_with_public_key(public_key, data: bytes, signature: str) -> None:
    """Raises cryptography's InvalidSignature (or ValueError for a malformed one) when it does not match."""
    hashes, _, ec, utils = crypto()
    raw = base64.b64decode(signature.strip(), validate=True)
    if len(raw) != 64:
        raise ValueError(f"a signature is 64 bytes (r || s), this one is {len(raw)}")
    der = utils.encode_dss_signature(int.from_bytes(raw[:32], "big"), int.from_bytes(raw[32:], "big"))
    public_key.verify(der, data, ec.ECDSA(hashes.SHA256()))


def load_public_key(inc: Path = PUBLIC_KEY_INC):
    """The public key in update_public_key.inc (the base64 X || Y string the program is built with)."""
    _, _, ec, _ = crypto()
    match = re.search(r'"([A-Za-z0-9+/=]+)"', inc.read_text(encoding="utf-8"))
    if not match:
        raise SystemExit(f"no public key string in {inc}")
    raw = base64.b64decode(match.group(1))
    if len(raw) != 64:
        raise SystemExit(f"{inc}: the public key is 64 bytes (X || Y), this one is {len(raw)}")
    return ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), b"\x04" + raw)


def verify_file(data_path: Path, signature_path: Path, inc: Path = PUBLIC_KEY_INC) -> bool:
    """True when signature_path is a valid signature of data_path by the key in inc."""
    from cryptography.exceptions import InvalidSignature

    try:
        verify_with_public_key(load_public_key(inc), data_path.read_bytes(),
                               signature_path.read_text(encoding="ascii"))
    except (InvalidSignature, ValueError):
        return False
    return True


def genkey(args) -> int:
    _, _, ec, _ = crypto()
    path = Path(args.key)
    if path.exists():
        raise SystemExit(f"{path} already exists; not overwritten")
    passphrase = ask_new_passphrase()
    path.parent.mkdir(parents=True, exist_ok=True)
    private_key = ec.generate_private_key(ec.SECP256R1())
    path.write_bytes(encrypted_pem(private_key, passphrase))
    print(f"private key written to {path}, protected by the passphrase (back up both; never commit it)")
    write_public_key_inc(private_key)
    return 0


def protect_key(args) -> int:
    """Rewrites a key file without a passphrase as an encrypted one: the same key and public key."""
    path = Path(args.key)
    if not path.is_file():
        raise SystemExit(f"no key file at {path}")
    if key_file_is_encrypted(path):
        print(f"{path} is protected by a passphrase already; nothing changed")
        return 0
    private_key = load_private_key(path)
    passphrase = ask_new_passphrase()
    data = encrypted_pem(private_key, passphrase)
    if public_key_base64(load_pem(data, passphrase)) != public_key_base64(private_key):
        raise SystemExit("the encrypted copy does not hold the same key; nothing changed")
    staged = path.with_name(path.name + ".new")
    staged.write_bytes(data)
    os.replace(staged, path)
    print(f"{path} is now protected by the passphrase (public key unchanged: "
          f"{public_key_base64(private_key)[:16]}...). Replace your backup copies with this file too.")
    return 0


def load_pem(data: bytes, passphrase: bytes | None):
    _, serialization, _, _ = crypto()
    return serialization.load_pem_private_key(data, password=passphrase)


def pubkey(args) -> int:
    write_public_key_inc(load_private_key(Path(args.key)))
    return 0


def read_notes(version: str, directory: Path) -> dict[str, str]:
    """docs/release-notes/<version>.<language>.md, when present."""
    notes = {}
    for language in LANGUAGES:
        path = directory / f"{version}.{language}.md"
        if path.is_file():
            notes[language] = path.read_text(encoding="utf-8").strip()
    return notes


VERSION_PATTERN = r"[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?"


def file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def build_manifest(installer: Path, version: str, base: str, notes: dict[str, str],
                   published: str | None = None) -> bytes:
    """The bytes of latest.json for installer. published is the signing day (default: today, by
    this computer's clock); a check of an existing manifest passes the day written in it."""
    if not re.fullmatch(VERSION_PATTERN, version):
        raise SystemExit(f"invalid version {version!r}")
    manifest = {
        "version": version,
        "file": installer.name,
        "url": f"{base}v{version}/{installer.name}",
        "size": installer.stat().st_size,
        "sha256": file_sha256(installer),
        "published": published or datetime.date.today().isoformat(),
        "notes": notes,
    }
    return (json.dumps(manifest, ensure_ascii=False, indent=2) + "\n").encode("utf-8")


def check_manifest(data: bytes, signature: str, installer: Path, version: str, notes_dir: Path,
                   public_key_inc: Path = PUBLIC_KEY_INC, base: str = DOWNLOAD_PREFIX,
                   earliest: datetime.date | None = None) -> list[str]:
    """Problems of a signed latest.json (empty: it is good). The signature must verify with the
    public key in public_key_inc, and the manifest must be exactly the bytes write_manifest makes
    for this installer, version and release notes (notes_dir: docs/release-notes of the tagged
    source), with the "published" day written in it. That day must be a real date, not after
    tomorrow (UTC runners and local clocks) and, when earliest is given, not before it."""
    from cryptography.exceptions import InvalidSignature

    problems = []
    try:
        verify_with_public_key(load_public_key(public_key_inc), data, signature)
    except (InvalidSignature, ValueError) as error:
        problems.append(f"the signature does not verify with the public key in {public_key_inc}"
                        + (f" ({error})" if str(error) else ""))
    try:
        manifest = json.loads(data.decode("utf-8"))
    except (UnicodeDecodeError, ValueError) as error:
        return problems + [f"latest.json is not JSON: {error}"]
    if not isinstance(manifest, dict):
        return problems + ["latest.json is not a JSON object"]
    published = manifest.get("published")
    try:
        day = datetime.date.fromisoformat(published) if isinstance(published, str) and \
            re.fullmatch(r"\d{4}-\d{2}-\d{2}", published) else None
    except ValueError:
        day = None
    if day is None:
        problems.append(f"published is not a date: {published!r}")
        published = None
    else:
        if day > datetime.date.today() + datetime.timedelta(days=1):
            problems.append(f"published {published} is in the future")
        if earliest is not None and day < earliest:
            problems.append(f"published {published} is before {earliest.isoformat()} (the build)")
    expected = build_manifest(installer, version, base, read_notes(version, notes_dir), published)
    if data != expected:
        wanted = json.loads(expected.decode("utf-8"))
        fields = sorted(name for name in set(wanted) | set(manifest) if wanted.get(name) != manifest.get(name))
        if published is None:
            fields = [name for name in fields if name != "published"]
        detail = "; ".join(f"{name}: {manifest.get(name)!r} instead of {wanted.get(name)!r}"
                           for name in fields if name != "notes")
        if "notes" in fields:
            detail += ("; " if detail else "") + f"notes differ from {notes_dir}"
        problems.append("latest.json is not the manifest of this installer"
                        + (f" ({detail})" if detail else " (the same fields, other bytes)"))
    return problems


def write_manifest(installer: Path, version: str, out: Path, key: Path,
                   base: str = DOWNLOAD_PREFIX, notes: dict[str, str] | None = None,
                   public_key_inc: Path | None = PUBLIC_KEY_INC,
                   notes_dir: Path | None = None, passphrase: bytes | None = None) -> Path:
    """latest.json + latest.json.sig in out; checked afterwards with the public key the program
    ships (public_key_inc), so a key that does not match the release can never sign it."""
    private_key = load_private_key(key, passphrase)
    if notes is None:
        notes = read_notes(version, notes_dir or ROOT / "docs" / "release-notes")
    data = build_manifest(installer, version, base, notes)
    signature = sign(private_key, data)
    verify(private_key, data, signature)
    if public_key_inc is not None:
        # Checked before anything is written: a wrong key leaves no latest.json behind.
        from cryptography.exceptions import InvalidSignature

        try:
            verify_with_public_key(load_public_key(public_key_inc), data, signature)
        except (InvalidSignature, ValueError):
            raise SystemExit(f"the signing key {key} is not the key in {public_key_inc}; nothing written")
    out.mkdir(parents=True, exist_ok=True)
    manifest_path = out / "latest.json"
    manifest_path.write_bytes(data)
    (out / "latest.json.sig").write_text(signature + "\n", encoding="ascii")
    if public_key_inc is not None and not verify_file(manifest_path, out / "latest.json.sig", public_key_inc):
        raise SystemExit(f"latest.json as written does not verify with {public_key_inc}")
    return manifest_path


def manifest(args) -> int:
    if not args.unchecked:
        raise SystemExit("a release's latest.json is signed by the release workflow (ci-sign), or by "
                         "scripts/finish_release.py --sign-local after it checked the installer. This command "
                         "checks nothing; it runs only with --unchecked (tests, a local update server).")
    path = write_manifest(Path(args.installer), args.version, Path(args.out), Path(args.key),
                          args.base, public_key_inc=Path(args.public_key_inc))
    print(f"wrote {path} and {path.name}.sig (checked with {args.public_key_inc})")
    return 0


def ci_release_problems(installer: Path, version: str, sums: Path, build_info: Path, notes_dir: Path,
                        environ: dict | None = None) -> list[str]:
    """What the release workflow's signing step checks before it opens the key: that it runs for
    the pushed tag v<version> in GitHub Actions, and that the installer is the one SHA256SUMS and
    build-info.json of this run name, built from this commit, with both release notes. (The
    attestations and the installer's contents were checked by the job verify; the local rebuild
    and the e2e tests on the maintainer's computer come before the maintainer approves this job.)
    Every check fails closed: a missing file is a problem, never a skipped check."""
    environ = os.environ if environ is None else environ
    problems = []
    if environ.get("GITHUB_ACTIONS") != "true":
        problems.append("ci-sign runs only in GitHub Actions (the release workflow's job sign)")
    if environ.get("GITHUB_EVENT_NAME") != "push" or environ.get("GITHUB_REF") != f"refs/tags/v{version}":
        problems.append(f"ci-sign signs only for a pushed tag v{version} (event {environ.get('GITHUB_EVENT_NAME')}, "
                        f"ref {environ.get('GITHUB_REF')})")
    if not re.fullmatch(VERSION_PATTERN, version):
        return problems + [f"invalid version {version!r}"]
    if installer.name != f"zhiyi-v{version}-setup.exe" or not installer.is_file():
        return problems + [f"no installer zhiyi-v{version}-setup.exe at {installer}"]
    version_file = ROOT / "VERSION"
    if not version_file.is_file():
        problems.append(f"no VERSION file at {version_file} (the checkout of the tag)")
    elif version_file.read_text(encoding="utf-8").strip() != version:
        problems.append(f"VERSION of the checked-out source is not {version}")
    digest = file_sha256(installer)
    listed = {}
    try:
        sums_text = sums.read_text(encoding="ascii")
    except (OSError, UnicodeDecodeError) as error:
        problems.append(f"no readable SHA256SUMS at {sums} ({error})")
        sums_text = None
    for line in (sums_text or "").splitlines():
        if line.strip():
            value, _, name = line.partition("  ")
            listed[name.strip()] = value.strip()
    if sums_text is not None and listed.get(installer.name) != digest:
        problems.append(f"SHA256SUMS does not list {installer.name} with its SHA-256 {digest}")
    try:
        info = json.loads(build_info.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, ValueError) as error:
        problems.append(f"no readable build-info.json at {build_info} ({error})")
        info = None
    if not isinstance(info, dict):
        if info is not None:
            problems.append(f"build-info.json at {build_info} is not a JSON object")
        for language in LANGUAGES:
            if not (notes_dir / f"{version}.{language}.md").is_file():
                problems.append(f"no release notes {version}.{language}.md in {notes_dir}")
        return problems
    if info.get("version") != version:
        problems.append(f"build-info.json is version {info.get('version')}, not {version}")
    if sums_text is not None and listed.get(build_info.name) != file_sha256(build_info):
        problems.append(f"SHA256SUMS does not list {build_info.name} with its SHA-256")
    commit = environ.get("GITHUB_SHA")
    if not commit or info.get("commit") != commit:
        problems.append(f"build-info.json was built from {info.get('commit')}, the run is for {commit}")
    installer_info = info.get("installer")
    if not isinstance(installer_info, dict) or installer_info.get("sha256") != digest:
        problems.append("build-info.json names another installer")
    for language in LANGUAGES:
        if not (notes_dir / f"{version}.{language}.md").is_file():
            problems.append(f"no release notes {version}.{language}.md in {notes_dir}")
    return problems


def ci_sign(args) -> int:
    installer, out, key = Path(args.installer), Path(args.out), Path(args.key)
    notes_dir = Path(args.notes_dir)
    public_key_inc = Path(args.public_key_inc)
    problems = ci_release_problems(installer, args.version, Path(args.sums), Path(args.build_info), notes_dir)
    if not key.is_file():
        problems.append("no key file (the secret ZHIYI_UPDATE_KEY_PEM of the environment release)")
    elif not key_file_is_encrypted(key):
        problems.append("the key in ZHIYI_UPDATE_KEY_PEM has no passphrase: store the passphrase-protected "
                        "key file (update_signing.py protect-key), as it is on disk")
    if not os.environ.get(PASSPHRASE_VARIABLE):
        problems.append(f"no passphrase ({PASSPHRASE_VARIABLE}, the secret of the environment release)")
    if problems:
        for problem in problems:
            print(f"ci-sign: {problem}", file=sys.stderr)
        print("ci-sign: nothing signed", file=sys.stderr)
        return 1
    manifest_path = write_manifest(installer, args.version, out, key, public_key_inc=public_key_inc,
                                   notes_dir=notes_dir)
    signature_path = out / "latest.json.sig"
    problems = check_manifest(manifest_path.read_bytes(), signature_path.read_text(encoding="ascii"), installer,
                              args.version, notes_dir, public_key_inc)
    if problems:
        manifest_path.unlink()
        signature_path.unlink()
        for problem in problems:
            print(f"ci-sign: {problem}", file=sys.stderr)
        return 1
    print(f"signed {manifest_path} for {installer.name} ({file_sha256(installer)}); checked with "
          f"{public_key_inc}")
    print(f"latest.json SHA-256 {file_sha256(manifest_path)}")
    return 0


def check_command(args) -> int:
    manifest_path = Path(args.file)
    signature_path = Path(args.signature or args.file + ".sig")
    installer, public_key_inc = Path(args.installer), Path(args.public_key_inc)
    problems = []
    try:
        data = manifest_path.read_bytes()
    except OSError as error:
        problems.append(f"no readable manifest at {manifest_path} ({error})")
    try:
        signature = signature_path.read_text(encoding="ascii")
    except (OSError, UnicodeDecodeError) as error:
        problems.append(f"no readable signature at {signature_path} ({error})")
    if not installer.is_file():
        problems.append(f"no installer at {installer}")
    if not public_key_inc.is_file():
        problems.append(f"no public key file at {public_key_inc}")
    if not problems:
        problems = check_manifest(data, signature, installer, args.version, Path(args.notes_dir), public_key_inc)
    if problems:
        for problem in problems:
            print(f"FAILED: {problem}", file=sys.stderr)
        return 1
    print(f"OK: {manifest_path} is signed with the program's key and is exactly the manifest of {args.installer}")
    return 0


def verify_pub(args) -> int:
    data, signature = Path(args.file), Path(args.signature or args.file + ".sig")
    if verify_file(data, signature, Path(args.public_key_inc)):
        print(f"OK: {signature} is a valid signature of {data}")
        return 0
    print(f"FAILED: {signature} is not a valid signature of {data} by the key in {args.public_key_inc}",
          file=sys.stderr)
    return 1


def sign_file(args) -> int:
    """Signs a file as it is (glossary.json): writes <file>.sig and checks it."""
    path = Path(args.file)
    private_key = load_private_key(Path(args.key))
    data = path.read_bytes()
    signature = sign(private_key, data)
    verify(private_key, data, signature)
    signature_path = path.with_name(path.name + ".sig")
    signature_path.write_text(signature + "\n", encoding="ascii", newline="\n")
    print(f"wrote {signature_path}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--key", default=str(default_key_path()), help="private key (PEM)")
    parser.add_argument("--public-key-inc", default=str(PUBLIC_KEY_INC),
                        help="the public key file (default: update/src/update_public_key.inc)")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("genkey").set_defaults(run=genkey)
    commands.add_parser("protect-key", help="add a passphrase to a key file that has none").set_defaults(
        run=protect_key)
    commands.add_parser("pubkey").set_defaults(run=pubkey)
    manifest_parser = commands.add_parser("manifest", aliases=["write-manifest"],
                                          help="sign an installer without the release checks (--unchecked)")
    manifest_parser.add_argument("--unchecked", action="store_true",
                                 help="required: this signs whatever installer it is given")
    manifest_parser.add_argument("--installer", required=True)
    manifest_parser.add_argument("--version", required=True)
    manifest_parser.add_argument("--out", required=True)
    manifest_parser.add_argument("--base", default=DOWNLOAD_PREFIX,
                                 help="URL the release folders v<version>/ are under")
    manifest_parser.set_defaults(run=manifest)
    default_notes = str(ROOT / "docs" / "release-notes")
    ci_parser = commands.add_parser("ci-sign", help="the release workflow's signing step (GitHub Actions, tag only)")
    ci_parser.add_argument("--installer", required=True, help="the verified zhiyi-v<version>-setup.exe")
    ci_parser.add_argument("--version", required=True)
    ci_parser.add_argument("--sums", required=True, help="the run's SHA256SUMS")
    ci_parser.add_argument("--build-info", required=True, help="the run's build-info.json")
    ci_parser.add_argument("--out", required=True, help="folder for latest.json and latest.json.sig")
    ci_parser.add_argument("--notes-dir", default=default_notes, help="docs/release-notes of the tag")
    ci_parser.set_defaults(run=ci_sign)
    check_parser = commands.add_parser("check", help="check latest.json(.sig) against its installer")
    check_parser.add_argument("file", help="latest.json")
    check_parser.add_argument("signature", nargs="?", help="default: <file>.sig")
    check_parser.add_argument("--installer", required=True)
    check_parser.add_argument("--version", required=True)
    check_parser.add_argument("--notes-dir", default=default_notes, help="docs/release-notes of the tag")
    check_parser.set_defaults(run=check_command)
    sign_parser = commands.add_parser("sign")
    sign_parser.add_argument("file")
    sign_parser.set_defaults(run=sign_file)
    verify_parser = commands.add_parser("verify-pub", help="check a signature with the public key only")
    verify_parser.add_argument("file")
    verify_parser.add_argument("signature", nargs="?", help="default: <file>.sig")
    verify_parser.set_defaults(run=verify_pub)
    args = parser.parse_args()
    return args.run(args)


if __name__ == "__main__":
    sys.exit(main())
