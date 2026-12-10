#!/usr/bin/env python3
# Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
"""Signing key and update manifest for Settings > Updates (update/include/cxxime/update.h).

  genkey      create the private key (once, on the release machine), protected by a passphrase,
              and write its public key into update/src/update_public_key.inc
  protect-key protect an existing key file that has no passphrase yet (same key, same public key)
  pubkey      write the public key of an existing private key into update_public_key.inc
  manifest    write latest.json and latest.json.sig for an installer WITHOUT any of the release
              checks; refused unless --unchecked is given. Releases are signed only by
              scripts/finish_release.py, after it checked the release workflow's installer.
  sign        write <file>.sig for a file as it is
  verify-pub  check a signature with the public key the program ships (update_public_key.inc):
              no private key needed, for anyone who wants to check a release's latest.json

  python scripts/update_signing.py verify-pub latest.json latest.json.sig

The private key (default %USERPROFILE%\\.zhiyi-release\\update-signing.pem, or the
ZHIYI_UPDATE_KEY variable) stays on the maintainer's computer: it is not in the repository and not
in GitHub's secrets, because whoever holds it can ship updates. The file is encrypted with a
passphrase (asked for when the key is used, or taken from ZHIYI_UPDATE_KEY_PASSPHRASE), so a
program that reads the file cannot sign with it. Keep a backup; without it, users can only move to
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


def build_manifest(installer: Path, version: str, base: str, notes: dict[str, str]) -> bytes:
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.-]+)?", version):
        raise SystemExit(f"invalid version {version!r}")
    digest = hashlib.sha256()
    with installer.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    manifest = {
        "version": version,
        "file": installer.name,
        "url": f"{base}v{version}/{installer.name}",
        "size": installer.stat().st_size,
        "sha256": digest.hexdigest(),
        "published": datetime.date.today().isoformat(),
        "notes": notes,
    }
    return (json.dumps(manifest, ensure_ascii=False, indent=2) + "\n").encode("utf-8")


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
        raise SystemExit("a release's latest.json is signed by scripts/finish_release.py, after it checked "
                         "the installer (attestation, rebuild, e2e). This command checks nothing; it runs "
                         "only with --unchecked (tests, a local update server).")
    path = write_manifest(Path(args.installer), args.version, Path(args.out), Path(args.key),
                          args.base, public_key_inc=Path(args.public_key_inc))
    print(f"wrote {path} and {path.name}.sig (checked with {args.public_key_inc})")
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
