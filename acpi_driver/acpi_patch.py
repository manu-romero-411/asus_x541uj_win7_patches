#!/usr/bin/env python3
"""Patch and test-sign two exact Windows 7 SP1 ACPI driver builds.

This tool does not install a driver, modify BCD, download binaries, or upload files.
It is for isolated testing only; see README.md for the limitations.
"""

import argparse
import hashlib
import json
import os
import secrets
import shutil
import struct
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path
from typing import Optional


VERSION = "1.0.0"


class PatchError(Exception):
    """An expected failure that is safe to display to the user."""


@dataclass(frozen=True)
class Profile:
    arch: str
    machine: int
    magic: int
    size: int
    original_sha256: str
    patched_sha256: str
    stripped_sha256: str
    original_checksum: int
    patched_checksum: int
    stripped_checksum: int
    patch_offset: int
    pattern_offset: int
    pattern: bytes
    signature_offset: int
    signature_size: int
    function_rva: int
    loader_rva: int
    call_rva: int
    test_rva: int
    branch_rva: int
    branch_opcode: str
    known_signed_sha256: Optional[str] = None


PROFILES = (
    Profile(
        arch="x64", machine=0x8664, magic=0x20B, size=334208,
        original_sha256="fdaab7e23012b4d31537c5bdef245bb0a12fa060a072c250e21c68e18b22e002",
        patched_sha256="f736781b3dc81c70a9436253b67fe23eadd72e6e84066e27e3eab22c6926f82d",
        stripped_sha256="87765bf6d392eab82bc71cdafd7ef360e420acd74fb7448bbb9ccd104b20f8f4",
        original_checksum=0x5ACF6, patched_checksum=0x5ACA2, stripped_checksum=0x5626E,
        patch_offset=0x3847C, pattern_offset=0x38474,
        pattern=bytes.fromhex("48 8B CF E8 6C E3 FD FF 85 C0 78 2E 48 8B 44"),
        signature_offset=327168, signature_size=7040,
        function_rva=0x4D1F4, loader_rva=0x2B5E8, call_rva=0x4D277,
        test_rva=0x4D27C, branch_rva=0x4D27E, branch_opcode="78 2E (js)",
        known_signed_sha256="2a25eff479729289f8acfb679daf5905ad0cea100ed4af8eda59957008df9319",
    ),
    Profile(
        arch="x86", machine=0x14C, magic=0x10B, size=274304,
        original_sha256="ae69c142dc2210a4ae657c23cea4a6e7cb32c4f4eba039414123cac52157509b",
        patched_sha256="21abbfe727225f5298add321591f99731d4b0e5a8c506ffcd8b493a61b1fafbe",
        stripped_sha256="a469982b504c0b66cb721e65482628db8addd30bd769df3322990a36d71806d0",
        original_checksum=0x4F583, patched_checksum=0x4A183, stripped_checksum=0x4E1C4,
        patch_offset=0x29F43, pattern_offset=0x29F37,
        pattern=bytes.fromhex("8D 45 08 50 56 E8 CE 79 FE FF 59 59 85 C0 7D 08 FF 76 20 56 6A 08 EB DB"),
        signature_offset=267264, signature_size=7040,
        function_rva=0x2E562, loader_rva=0x15F0F, call_rva=0x2E53C,
        test_rva=0x2E543, branch_rva=0x2E545, branch_opcode="7D 08 (jge)",
    ),
)


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


@dataclass(frozen=True)
class PE:
    machine: int
    magic: int
    arch: str
    pe_offset: int
    optional_offset: int
    checksum_field: int
    security_field: int
    checksum: int
    security_offset: int
    security_size: int
    size: int


def parse_pe(data: bytes) -> PE:
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise PatchError("not an MZ/PE file")
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if pe + 24 > len(data) or data[pe:pe + 4] != b"PE\0\0":
        raise PatchError("invalid PE header")
    machine = struct.unpack_from("<H", data, pe + 4)[0]
    optional_size = struct.unpack_from("<H", data, pe + 20)[0]
    optional = pe + 24
    if optional_size < 2 or optional + optional_size > len(data):
        raise PatchError("invalid or truncated optional PE header")
    magic = struct.unpack_from("<H", data, optional)[0]
    if machine == 0x14C and magic == 0x10B:
        arch, directory_base = "x86", 96
    elif machine == 0x8664 and magic == 0x20B:
        arch, directory_base = "x64", 112
    else:
        raise PatchError("unsupported architecture: expected PE32 x86 or PE32+ x64")
    if optional_size < directory_base + 4:
        raise PatchError("optional header has no data-directory count")
    count = struct.unpack_from("<I", data, optional + directory_base - 4)[0]
    if count < 5 or optional_size < directory_base + 5 * 8:
        raise PatchError("optional header has no security data directory")
    security_field = optional + directory_base + 4 * 8
    security_offset, security_size = struct.unpack_from("<II", data, security_field)
    if bool(security_offset) != bool(security_size):
        raise PatchError("inconsistent PE security directory")
    if security_size and (security_offset + security_size > len(data) or security_offset < optional + optional_size):
        raise PatchError("security directory is outside the file or overlaps headers")
    return PE(
        machine=machine, magic=magic, arch=arch, pe_offset=pe, optional_offset=optional,
        checksum_field=optional + 64, security_field=security_field,
        checksum=struct.unpack_from("<I", data, optional + 64)[0],
        security_offset=security_offset, security_size=security_size, size=len(data),
    )


def pe_checksum(data: bytes, field: int) -> int:
    """PE checksum: 16-bit folded sum, excluding the four-byte checksum field."""
    total = 0
    for pos in range(0, len(data), 2):
        word = 0
        for index in (pos, pos + 1):
            if index < len(data) and not field <= index < field + 4:
                word |= data[index] << (8 * (index - pos))
        total += word
        total = (total & 0xFFFF) + (total >> 16)
    total = (total & 0xFFFF) + (total >> 16)
    total = (total & 0xFFFF) + (total >> 16)
    return (total + len(data)) & 0xFFFFFFFF


def update_checksum(data: bytearray, pe: PE) -> int:
    checksum = pe_checksum(data, pe.checksum_field)
    struct.pack_into("<I", data, pe.checksum_field, checksum)
    return checksum


def strip_signature(data: bytes) -> bytes:
    pe = parse_pe(data)
    if not pe.security_size:
        return data
    if pe.security_offset + pe.security_size != len(data):
        raise PatchError("refusing to strip a signature with trailing overlay data")
    out = bytearray(data[:pe.security_offset])
    struct.pack_into("<II", out, pe.security_field, 0, 0)
    update_checksum(out, pe)
    return bytes(out)


def profile_for_arch(arch: str) -> Profile:
    for profile in PROFILES:
        if profile.arch == arch:
            return profile
    raise PatchError("unsupported architecture: choose x86 or x64")


def state_for(data: bytes, profile: Profile) -> str:
    digest = sha256(data)
    if digest == profile.original_sha256:
        return "original"
    if digest == profile.patched_sha256:
        return "patched-stale-signature"
    if digest == profile.stripped_sha256:
        return "patched-unsigned"
    if profile.known_signed_sha256 and digest == profile.known_signed_sha256:
        return "known-test-signed"
    return "unknown"


def code_state(data: bytes, profile: Profile) -> str:
    start = profile.pattern_offset
    length = len(profile.pattern)
    if start + length > len(data):
        return "out-of-range"
    actual = data[start:start + length]
    index = profile.patch_offset - start
    patched = bytearray(profile.pattern)
    patched[index] = 0x31
    if actual == profile.pattern:
        return "original"
    if actual == bytes(patched):
        return "patched"
    return "unexpected"


def validate_profile(data: bytes, profile: Profile, state: str) -> None:
    pe = parse_pe(data)
    if pe.arch != profile.arch or pe.machine != profile.machine or pe.magic != profile.magic:
        raise PatchError("PE architecture does not match the selected profile")
    if state == "original":
        if len(data) != profile.size or pe.checksum != profile.original_checksum:
            raise PatchError("original size or PE checksum does not match the profile")
        if (pe.security_offset, pe.security_size) != (profile.signature_offset, profile.signature_size):
            raise PatchError("original certificate table does not match the profile")
        if pe.security_offset + pe.security_size != len(data):
            raise PatchError("unexpected trailing data after the original certificate")
    if state in ("original", "patched-stale-signature", "patched-unsigned", "known-test-signed"):
        expected = "original" if state == "original" else "patched"
        if code_state(data, profile) != expected:
            raise PatchError("the patch-site pattern does not match the known build")
    if state == "original" and pe_checksum(data, pe.checksum_field) != profile.original_checksum:
        raise PatchError("original PE checksum is invalid")


def patch_image(data: bytes, profile: Optional[Profile] = None, keep_signature: bool = False) -> bytes:
    pe = parse_pe(data)
    if profile is None:
        profile = profile_for_arch(pe.arch)
    if pe.arch != profile.arch:
        raise PatchError("input architecture does not match --arch")
    state = state_for(data, profile)
    if state == "unknown":
        raise PatchError(
            "unsupported input: SHA-256 does not match the exact Windows 7 SP1 6.1.7601.17514 "
            + profile.arch + " build or one of its known patched variants; no file was written"
        )
    validate_profile(data, profile, state)
    if keep_signature and state not in ("original", "patched-stale-signature"):
        raise PatchError("--keep-signature is only available for the original or its known stale-signature variant")
    out = bytearray(data)
    if state == "original":
        if out[profile.patch_offset:profile.patch_offset + 2] != b"\x85\xC0":
            raise PatchError("expected test eax,eax (85 C0) at the patch offset")
        out[profile.patch_offset] = 0x31
    if not keep_signature:
        out = bytearray(strip_signature(bytes(out)))
    result_pe = parse_pe(out)
    expected_checksum = profile.patched_checksum if keep_signature else profile.stripped_checksum
    if update_checksum(out, result_pe) != expected_checksum:
        raise PatchError("patched PE checksum does not match the expected profile checksum")
    expected_hash = profile.patched_sha256 if keep_signature else profile.stripped_sha256
    if sha256(out) != expected_hash:
        raise PatchError("patched SHA-256 does not match the expected profile hash")
    return bytes(out)


def inspect_image(data: bytes) -> dict:
    pe = parse_pe(data)
    profile = profile_for_arch(pe.arch)
    state = state_for(data, profile)
    return {
        "architecture": pe.arch,
        "size": pe.size,
        "sha256": sha256(data),
        "pe_checksum": "0x%08X" % pe.checksum,
        "pe_checksum_valid": pe_checksum(data, pe.checksum_field) == pe.checksum,
        "security_table": {"offset": pe.security_offset, "size": pe.security_size},
        "profile": "Windows 7 SP1 6.1.7601.17514 " + profile.arch if state != "unknown" else None,
        "state": state,
        "patch_site": code_state(data, profile),
        "signature_present": bool(pe.security_size),
        "signature_verified": None,
        "signature_verification": "not performed; use verify",
    }


def ensure_output(path: Path, force: bool = False) -> None:
    if path.is_symlink():
        raise PatchError("refusing to overwrite a symbolic link: " + str(path))
    if path.exists() and not force:
        raise PatchError("output already exists (use --force to replace it): " + str(path))
    if path.exists() and not path.is_file():
        raise PatchError("output exists and is not a regular file: " + str(path))


def protect_input(source: Path, targets) -> None:
    source = source.resolve()
    for target in targets:
        if target is None:
            continue
        if target.resolve() == source or (target.exists() and source.exists() and os.path.samefile(source, target)):
            raise PatchError("output must not be the input file")


def atomic_write(path: Path, data: bytes, force: bool = False, mode: Optional[int] = None) -> None:
    ensure_output(path, force)
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, temp_name = tempfile.mkstemp(prefix=".acpi-patch-", dir=str(path.parent))
    try:
        with os.fdopen(fd, "wb") as handle:
            handle.write(data)
            handle.flush()
            os.fsync(handle.fileno())
        if mode is not None:
            os.chmod(temp_name, mode)
        elif os.name != "nt":
            os.chmod(temp_name, 0o644)
        os.replace(temp_name, path)
    finally:
        if os.path.exists(temp_name):
            os.unlink(temp_name)


def tool_path(name: str, override: Optional[str]) -> str:
    if override:
        path = Path(override).expanduser()
        if path.is_file():
            return str(path.resolve())
        found = shutil.which(override)
        if found:
            return found
        raise PatchError("executable not found: " + override)
    found = shutil.which(name)
    if not found:
        raise PatchError(name + " was not found on PATH; install it or use the corresponding --" + name + " option")
    return found


def run_tool(command) -> str:
    try:
        result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, errors="replace", check=False)
    except OSError as exc:
        raise PatchError("could not run external tool: " + str(exc)) from exc
    output = (result.stdout or "") + (result.stderr or "")
    if result.returncode:
        raise PatchError("external command failed (exit %s):\n%s" % (result.returncode, output.strip()))
    return output.strip()


CERT_CONFIG = """[req]
distinguished_name = dn
prompt = no
[dn]
CN = ACPI DDB Patch TEST ONLY
[cert]
basicConstraints = critical, CA:TRUE
keyUsage = critical, digitalSignature, keyCertSign, cRLSign
extendedKeyUsage = codeSigning
subjectKeyIdentifier = hash
authorityKeyIdentifier = keyid:always
"""


def certificate_paths(directory: Path):
    return directory / "test-cert.pem", directory / "test-key.pem", directory / "test-cert.cer"


def validate_subject(subject: str) -> None:
    if not subject or len(subject) > 100 or any(not (c.isascii() and (c.isalnum() or c in " ._-()")) for c in subject):
        raise PatchError("certificate subject must be 1-100 ASCII letters, digits, spaces, dots, underscores, hyphens or parentheses")


def generate_certificate(directory: Path, openssl: Optional[str] = None, subject: str = "ACPI DDB Patch TEST ONLY", days: int = 3650, digest: str = "sha1", force: bool = False):
    validate_subject(subject)
    if days < 1 or days > 36500:
        raise PatchError("certificate lifetime must be between 1 and 36500 days")
    if digest not in ("sha1", "sha256"):
        raise PatchError("certificate digest must be sha1 or sha256")
    cert, key, der = certificate_paths(directory)
    if not force and any(path.exists() or path.is_symlink() for path in (cert, key, der)):
        raise PatchError("certificate output already exists; refusing to overwrite it: " + str(directory))
    for path in (cert, key, der):
        ensure_output(path, force)
    openssl_exe = tool_path("openssl", openssl)
    directory.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="acpi-cert-") as temp:
        temp_dir = Path(temp)
        config = temp_dir / "certificate.cnf"
        config.write_text(CERT_CONFIG, encoding="ascii")
        temp_cert, temp_key, temp_der = (temp_dir / "test-cert.pem", temp_dir / "test-key.pem", temp_dir / "test-cert.cer")
        command = [openssl_exe, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-" + digest,
                   "-days", str(days), "-set_serial", "0x%X" % (secrets.randbits(120) | 1),
                   "-subj", "/CN=" + subject, "-config", str(config), "-extensions", "cert",
                   "-keyout", str(temp_key), "-out", str(temp_cert)]
        run_tool(command)
        run_tool([openssl_exe, "x509", "-in", str(temp_cert), "-outform", "DER", "-out", str(temp_der)])
        if not temp_cert.is_file() or not temp_key.is_file() or not temp_der.is_file():
            raise PatchError("OpenSSL did not produce all expected certificate files")
        atomic_write(cert, temp_cert.read_bytes(), force)
        atomic_write(key, temp_key.read_bytes(), force, mode=0o600 if os.name != "nt" else None)
        atomic_write(der, temp_der.read_bytes(), force)
    return cert, key, der


def reuse_or_generate_certificate(directory: Path, openssl: Optional[str], subject: str, days: int, digest: str):
    cert, key, der = certificate_paths(directory)
    existing = [path.exists() or path.is_symlink() for path in (cert, key, der)]
    if all(existing):
        if not all(path.is_file() and not path.is_symlink() for path in (cert, key, der)):
            raise PatchError("certificate paths must be regular files, not symbolic links")
        return cert, key, der
    if any(existing):
        raise PatchError("incomplete certificate directory; refusing to overwrite a partial certificate set: " + str(directory))
    return generate_certificate(directory, openssl, subject, days, digest)


def pem_certificate(cert: Path, openssl: Optional[str], temp_dir: Path) -> Path:
    if not cert.is_file():
        raise PatchError("certificate file does not exist: " + str(cert))
    content = cert.read_bytes()
    if b"-----BEGIN CERTIFICATE-----" in content:
        return cert
    if content.startswith(b"\x30"):
        output = temp_dir / "certificate.pem"
        run_tool([tool_path("openssl", openssl), "x509", "-inform", "DER", "-in", str(cert), "-outform", "PEM", "-out", str(output)])
        return output
    raise PatchError("certificate must be PEM or DER X.509: " + str(cert))


def sign_file(unsigned: Path, output: Path, cert: Path, key: Path, osslsigncode: Optional[str], digest: str = "sha1") -> None:
    if digest not in ("sha1", "sha256"):
        raise PatchError("file digest must be sha1 or sha256")
    if not key.is_file():
        raise PatchError("private key file does not exist: " + str(key))
    command = [tool_path("osslsigncode", osslsigncode), "sign", "-certs", str(cert), "-key", str(key),
               "-h", digest, "-n", "ACPI DDB patch - TEST ONLY", "-in", str(unsigned), "-out", str(output)]
    run_tool(command)
    if not output.is_file():
        raise PatchError("osslsigncode did not produce a signed output")
    pe = parse_pe(output.read_bytes())
    if not pe.security_size:
        raise PatchError("osslsigncode output has no embedded signature")


def verify_file(path: Path, cert: Optional[Path], osslsigncode: Optional[str], openssl: Optional[str] = None) -> str:
    if not path.is_file():
        raise PatchError("file does not exist: " + str(path))
    pe = parse_pe(path.read_bytes())
    if not pe.security_size:
        raise PatchError("file has no embedded signature")
    signer = tool_path("osslsigncode", osslsigncode)
    command = [signer, "verify"]
    with tempfile.TemporaryDirectory(prefix="acpi-verify-") as temp:
        if cert is not None:
            command.extend(["-CAfile", str(pem_certificate(cert, openssl, Path(temp)))])
        command.extend(["-ignore-timestamp", "-ignore-cdp", "-verbose", "-in", str(path)])
        # osslsigncode 2.8, the one of Ubuntu 24.04, rejects this one. Its help also
        # exits with an error, so run_tool is no use here.
        usage = subprocess.run([signer, "verify", "--help"], stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, errors="replace", check=False)
        if "-ignore-crl" in usage.stdout:
            command.append("-ignore-crl")
        return run_tool(command)


def read_input(path: Path) -> bytes:
    if not path.is_file():
        raise PatchError("input file does not exist: " + str(path))
    return path.read_bytes()


def write_manifest(path: Path, output: Path, force: bool) -> None:
    relative = os.path.relpath(output.resolve(), path.parent.resolve()).replace("\\", "/")
    if "\n" in relative or "\r" in relative:
        raise PatchError("manifest filenames cannot contain line breaks")
    content = "%s  %s\n" % (sha256(output.read_bytes()), relative)
    atomic_write(path, content.encode("utf-8"), force)


def add_arch(parser) -> None:
    parser.add_argument("--arch", choices=("x86", "x64"), help="optional architecture guard")


def add_tools(parser) -> None:
    parser.add_argument("--osslsigncode", help="path/name of osslsigncode (default: PATH)")
    parser.add_argument("--openssl", help="path/name of OpenSSL (default: PATH)")


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", action="version", version=VERSION)
    sub = parser.add_subparsers(dest="command", required=True)

    inspect = sub.add_parser("inspect", help="show PE metadata and known patch state; does not verify a signature")
    inspect.add_argument("input", type=Path)
    inspect.add_argument("--json", action="store_true")

    patch = sub.add_parser("patch", help="patch an exact input; strips the old signature by default")
    patch.add_argument("--input", "-i", type=Path, required=True)
    patch.add_argument("--output", "-o", type=Path, required=True)
    patch.add_argument("--keep-signature", action="store_true", help="retain the invalid Microsoft signature for byte-for-byte research only")
    patch.add_argument("--force", action="store_true", help="replace an existing output")
    add_arch(patch)

    cert = sub.add_parser("cert", help="generate a local test certificate and private key")
    cert.add_argument("--out-dir", type=Path, required=True)
    cert.add_argument("--subject", default="ACPI DDB Patch TEST ONLY", help="certificate common name")
    cert.add_argument("--days", type=int, default=3650)
    cert.add_argument("--hash", choices=("sha1", "sha256"), default="sha1", help="certificate signature digest (default: sha1 for legacy testing)")
    cert.add_argument("--openssl", help="path/name of OpenSSL (default: PATH)")
    cert.add_argument("--force", action="store_true", help="replace an existing certificate/key set; unsafe unless intentional")

    build = sub.add_parser("build", help="patch, strip, embed-sign and verify a driver")
    build.add_argument("--input", "-i", type=Path, required=True)
    build.add_argument("--output", "-o", type=Path, required=True)
    build.add_argument("--cert", type=Path, help="PEM/DER certificate (requires --key)")
    build.add_argument("--key", type=Path, help="unencrypted PEM private key (requires --cert)")
    build.add_argument("--cert-dir", type=Path, help="generate or reuse a local test certificate/key set")
    build.add_argument("--subject", default="ACPI DDB Patch TEST ONLY", help="common name when generating a certificate")
    build.add_argument("--days", type=int, default=3650, help="certificate lifetime when generating")
    build.add_argument("--hash", choices=("sha1", "sha256"), default="sha1", help="file and new certificate digest (default: sha1 for legacy testing)")
    build.add_argument("--manifest", type=Path, help="optional SHA256SUMS-style file for the signed output")
    build.add_argument("--force", action="store_true", help="replace an existing output/manifest; never replaces existing keys")
    add_arch(build)
    add_tools(build)

    verify = sub.add_parser("verify", help="verify an embedded Authenticode signature with osslsigncode")
    verify.add_argument("input", type=Path)
    verify.add_argument("--cert", type=Path, help="PEM/DER trusted certificate; omit for system roots")
    add_tools(verify)
    return parser


def main(argv=None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        if args.command == "inspect":
            info = inspect_image(read_input(args.input))
            if args.json:
                print(json.dumps(info, indent=2))
            else:
                for key, value in info.items():
                    print("%s: %s" % (key, value))
            return 0
        if args.command == "patch":
            protect_input(args.input, (args.output,))
            ensure_output(args.output, args.force)
            data = read_input(args.input)
            profile = profile_for_arch(args.arch) if args.arch else None
            output = patch_image(data, profile, args.keep_signature)
            atomic_write(args.output, output, args.force)
            print("Patched: %s" % args.output)
            print("SHA-256: %s" % sha256(output))
            print("WARNING: old Microsoft signature retained but INVALID" if args.keep_signature else "Unsigned: old signature removed; do not use on x64 without signing and Test Mode")
            return 0
        if args.command == "cert":
            cert, key, der = generate_certificate(args.out_dir, args.openssl, args.subject, args.days, args.hash, args.force)
            print("Certificate (PEM): %s" % cert)
            print("Public certificate (DER): %s" % der)
            print("Private key (NEVER SHARE): %s" % key)
            print("Certificate SHA-256: %s" % sha256(der.read_bytes()))
            return 0
        if args.command == "verify":
            print(verify_file(args.input, args.cert, args.osslsigncode, args.openssl))
            return 0
        if args.command == "build":
            if args.cert_dir and (args.cert or args.key):
                raise PatchError("choose either --cert-dir or --cert plus --key, not both")
            if bool(args.cert) != bool(args.key):
                raise PatchError("--cert and --key must be supplied together")
            if not args.cert_dir and not args.cert:
                raise PatchError("provide --cert-dir or both --cert and --key")
            signer = tool_path("osslsigncode", args.osslsigncode)
            protect_input(args.input, (args.output, args.manifest))
            ensure_output(args.output, args.force)
            if args.manifest:
                protect_input(args.output, (args.manifest,))
                ensure_output(args.manifest, args.force)
            data = read_input(args.input)
            profile = profile_for_arch(args.arch) if args.arch else None
            unsigned = patch_image(data, profile)
            if args.cert_dir:
                planned = certificate_paths(args.cert_dir)
                for planned_path in planned:
                    protect_input(planned_path, (args.input, args.output, args.manifest))
                cert, key, der = reuse_or_generate_certificate(args.cert_dir, args.openssl, args.subject, args.days, args.hash)
            else:
                cert, key, der = args.cert, args.key, None
            protect_input(cert, (args.input, args.output, args.manifest))
            protect_input(key, (args.input, args.output, args.manifest))
            if der:
                protect_input(der, (args.output, args.manifest))
            args.output.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.TemporaryDirectory(prefix="acpi-build-") as temp:
                temp_dir = Path(temp)
                unsigned_path = temp_dir / "unsigned.sys"
                signed_path = temp_dir / "signed.sys"
                unsigned_path.write_bytes(unsigned)
                pem = pem_certificate(cert, args.openssl, temp_dir)
                sign_file(unsigned_path, signed_path, pem, key, signer, args.hash)
                signed = signed_path.read_bytes()
                if strip_signature(signed) != unsigned:
                    raise PatchError("signed output does not match the expected patched image after stripping its signature")
                verify_file(signed_path, pem, signer, args.openssl)
                atomic_write(args.output, signed, args.force)
            if args.manifest:
                write_manifest(args.manifest, args.output, args.force)
            print("Signed: %s" % args.output)
            print("SHA-256: %s" % sha256(args.output.read_bytes()))
            print("Embedded signature: verified against the supplied certificate (not a production trust check)")
            if der:
                print("Public certificate: %s" % der)
            if args.manifest:
                print("Manifest: %s" % args.manifest)
            return 0
    except (PatchError, OSError) as exc:
        print("error: %s" % exc, file=sys.stderr)
        return 1
    return 1


if __name__ == "__main__":
    sys.exit(main())
