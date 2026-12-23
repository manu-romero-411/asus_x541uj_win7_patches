import contextlib
import hashlib
import io
import json
import os
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
from dataclasses import replace
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

import acpi_patch as tool


def reference_checksum(data, field):
    total = 0
    for pos in range(0, len(data), 2):
        for index in (pos, pos + 1):
            if index < len(data) and not field <= index < field + 4:
                total += data[index] << (8 * (index - pos))
    while total >> 16:
        total = (total & 0xFFFF) + (total >> 16)
    return (total + len(data)) & 0xFFFFFFFF


def synthetic_pe(profile, signature=True):
    cert_offset = profile.signature_offset
    size = cert_offset + (8 if signature else 0)
    data = bytearray(size)
    data[:2] = b"MZ"
    pe = 0xE8
    struct.pack_into("<I", data, 0x3C, pe)
    data[pe:pe + 4] = b"PE\0\0"
    struct.pack_into("<H", data, pe + 4, profile.machine)
    struct.pack_into("<H", data, pe + 6, 1)
    optional = pe + 24
    optional_size = 0xF0 if profile.arch == "x64" else 0xE0
    struct.pack_into("<H", data, pe + 20, optional_size)
    struct.pack_into("<H", data, pe + 22, 0x102 if profile.arch == "x86" else 0x22)
    struct.pack_into("<H", data, optional, profile.magic)
    struct.pack_into("<I", data, optional + 4, cert_offset - 0x400)
    struct.pack_into("<I", data, optional + 16, 0x1000)
    struct.pack_into("<I", data, optional + 20, 0x1000)
    if profile.arch == "x86":
        struct.pack_into("<I", data, optional + 24, 0x1000)
        struct.pack_into("<I", data, optional + 28, 0x10000)
    else:
        struct.pack_into("<Q", data, optional + 24, 0x10000)
    struct.pack_into("<I", data, optional + 32, 0x1000)
    struct.pack_into("<I", data, optional + 36, 0x200)
    struct.pack_into("<HH", data, optional + 40, 6, 1)
    struct.pack_into("<HH", data, optional + 48, 6, 1)
    struct.pack_into("<I", data, optional + 56, ((0x1000 + cert_offset - 0x400 + 0xFFF) // 0x1000) * 0x1000)
    struct.pack_into("<I", data, optional + 60, 0x400)
    struct.pack_into("<H", data, optional + 68, 1)
    base = 112 if profile.arch == "x64" else 96
    struct.pack_into("<I", data, optional + base - 4, 16)
    if signature:
        struct.pack_into("<II", data, optional + base + 4 * 8, cert_offset, 8)
        data[cert_offset:cert_offset + 8] = b"TESTCERT"
    section = optional + optional_size
    data[section:section + 8] = b".text\0\0\0"
    struct.pack_into("<IIII", data, section + 8, cert_offset - 0x400, 0x1000, cert_offset - 0x400, 0x400)
    struct.pack_into("<I", data, section + 36, 0x60000020)
    data[profile.pattern_offset:profile.pattern_offset + len(profile.pattern)] = profile.pattern
    field = optional + 64
    struct.pack_into("<I", data, field, reference_checksum(data, field))
    return bytes(data)


def synthetic_profile(profile):
    data = synthetic_pe(profile)
    pe = tool.parse_pe(data)
    patched = bytearray(data)
    patched[profile.patch_offset] = 0x31
    struct.pack_into("<I", patched, pe.checksum_field, reference_checksum(patched, pe.checksum_field))
    stripped = bytearray(patched[:profile.signature_offset])
    struct.pack_into("<II", stripped, pe.security_field, 0, 0)
    struct.pack_into("<I", stripped, pe.checksum_field, reference_checksum(stripped, pe.checksum_field))
    custom = replace(
        profile, size=len(data), signature_size=8,
        original_sha256=hashlib.sha256(data).hexdigest(),
        patched_sha256=hashlib.sha256(patched).hexdigest(),
        stripped_sha256=hashlib.sha256(stripped).hexdigest(),
        original_checksum=pe.checksum,
        patched_checksum=struct.unpack_from("<I", patched, pe.checksum_field)[0],
        stripped_checksum=struct.unpack_from("<I", stripped, pe.checksum_field)[0],
    )
    return custom, data, bytes(patched), bytes(stripped)


def external(name, env):
    override = os.environ.get(env)
    if override:
        return override if Path(override).is_file() or shutil.which(override) else None
    return shutil.which(name)


class PatchTests(unittest.TestCase):
    def test_profiles_and_patterns(self):
        self.assertEqual({p.arch for p in tool.PROFILES}, {"x86", "x64"})
        for profile in tool.PROFILES:
            index = profile.patch_offset - profile.pattern_offset
            self.assertEqual(profile.pattern[index:index + 2], b"\x85\xC0")
            self.assertEqual(len(profile.original_sha256), 64)
            self.assertEqual(len(profile.patched_sha256), 64)
            self.assertEqual(len(profile.stripped_sha256), 64)

    def test_checksum_skips_four_bytes_even_at_odd_field(self):
        data = bytes(range(32))
        for field in (4, 5, 14):
            self.assertEqual(tool.pe_checksum(data, field), reference_checksum(data, field))

    def test_parse_and_inspect_synthetic(self):
        for profile in tool.PROFILES:
            data = synthetic_pe(profile)
            pe = tool.parse_pe(data)
            self.assertEqual(pe.arch, profile.arch)
            self.assertEqual(pe.security_offset, profile.signature_offset)
            self.assertEqual(pe.security_size, 8)
            self.assertTrue(pe.checksum == reference_checksum(data, pe.checksum_field))
            info = tool.inspect_image(data)
            self.assertEqual(info["state"], "unknown")
            self.assertEqual(info["patch_site"], "original")
            self.assertTrue(info["signature_present"])
            self.assertIsNone(info["signature_verified"])

    def test_patch_and_strip_for_both_architectures(self):
        for profile in tool.PROFILES:
            custom, data, expected_keep, expected_stripped = synthetic_profile(profile)
            with self.subTest(arch=profile.arch):
                original = data
                self.assertEqual(tool.patch_image(data, custom, keep_signature=True), expected_keep)
                self.assertEqual(tool.patch_image(data, custom), expected_stripped)
                self.assertEqual(data, original)
                self.assertEqual(tool.patch_image(expected_keep, custom), expected_stripped)
                self.assertEqual(tool.patch_image(expected_stripped, custom), expected_stripped)
                pe = tool.parse_pe(expected_stripped)
                self.assertEqual(pe.security_size, 0)
                self.assertEqual(pe.security_offset, 0)
                self.assertEqual(pe.checksum, reference_checksum(expected_stripped, pe.checksum_field))
                with self.assertRaises(tool.PatchError):
                    tool.patch_image(expected_stripped, custom, keep_signature=True)

    def test_unknown_input_is_refused(self):
        for profile in tool.PROFILES:
            custom, data, _, _ = synthetic_profile(profile)
            changed = bytearray(data)
            changed[0x800] ^= 0xFF
            with self.assertRaisesRegex(tool.PatchError, "unsupported input"):
                tool.patch_image(bytes(changed), custom)

    def test_input_and_output_cannot_match(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "same.sys"
            path.write_bytes(b"example")
            with self.assertRaisesRegex(tool.PatchError, "output must not"):
                tool.protect_input(path, (path,))
            with self.assertRaisesRegex(tool.PatchError, "output already exists"):
                tool.atomic_write(path, b"replacement")
            self.assertEqual(path.read_bytes(), b"example")

    def test_manifest(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            output = directory / "signed.sys"
            output.write_bytes(b"signed")
            manifest = directory / "SHA256SUMS"
            tool.write_manifest(manifest, output, False)
            self.assertEqual(manifest.read_text(), hashlib.sha256(b"signed").hexdigest() + "  signed.sys\n")

    def test_cli_inspect_and_unknown_patch(self):
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            source = directory / "input.sys"
            source.write_bytes(synthetic_pe(tool.PROFILES[0]))
            result = subprocess.run([sys.executable, str(ROOT / "acpi_patch.py"), "inspect", str(source), "--json"], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(json.loads(result.stdout)["state"], "unknown")
            output = directory / "output.sys"
            result = subprocess.run([sys.executable, str(ROOT / "acpi_patch.py"), "patch", "--input", str(source), "--output", str(output)], capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(output.exists())


class OptionalIntegrationTests(unittest.TestCase):
    def test_real_originals_when_supplied(self):
        found = False
        for profile in tool.PROFILES:
            env = "ACPI_TEST_ORIGINAL_" + profile.arch.upper()
            source = os.environ.get(env)
            if not source:
                continue
            found = True
            data = Path(source).read_bytes()
            with self.subTest(arch=profile.arch):
                self.assertEqual(hashlib.sha256(data).hexdigest(), profile.original_sha256)
                self.assertEqual(tool.state_for(data, profile), "original")
                keep = tool.patch_image(data, profile, keep_signature=True)
                stripped = tool.patch_image(data, profile)
                self.assertEqual(hashlib.sha256(keep).hexdigest(), profile.patched_sha256)
                self.assertEqual(hashlib.sha256(stripped).hexdigest(), profile.stripped_sha256)
                self.assertEqual(tool.parse_pe(keep).checksum, profile.patched_checksum)
                self.assertEqual(tool.parse_pe(stripped).checksum, profile.stripped_checksum)
                self.assertEqual(tool.patch_image(keep, profile), stripped)
        if not found:
            self.skipTest("set ACPI_TEST_ORIGINAL_X86 / ACPI_TEST_ORIGINAL_X64 to local originals")

    def test_known_x64_signed_variant_when_supplied(self):
        source = os.environ.get("ACPI_TEST_SIGNED_X64")
        if not source:
            self.skipTest("set ACPI_TEST_SIGNED_X64 to the previously known signed x64 file")
        data = Path(source).read_bytes()
        profile = tool.profile_for_arch("x64")
        self.assertEqual(tool.state_for(data, profile), "known-test-signed")
        self.assertEqual(hashlib.sha256(tool.patch_image(data, profile)).hexdigest(), profile.stripped_sha256)

    def test_certificate_and_signing_smoke_when_tools_available(self):
        openssl = external("openssl", "ACPI_TEST_OPENSSL")
        osslsigncode = external("osslsigncode", "ACPI_TEST_OSSLSIGNCODE")
        if not openssl or not osslsigncode:
            self.skipTest("OpenSSL and osslsigncode are required for signing smoke tests")
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            for digest in ("sha1", "sha256"):
                cert_dir = directory / digest
                cert, key, der = tool.generate_certificate(cert_dir, openssl, days=365, digest=digest)
                self.assertTrue(cert.is_file() and key.is_file() and der.is_file())
                self.assertTrue(der.read_bytes().startswith(b"\x30"))
                if os.name != "nt":
                    self.assertEqual(stat.S_IMODE(key.stat().st_mode), 0o600)
                unsigned = directory / (digest + "-unsigned.sys")
                signed = directory / (digest + "-signed.sys")
                unsigned.write_bytes(tool.strip_signature(synthetic_pe(tool.PROFILES[0])))
                tool.sign_file(unsigned, signed, cert, key, osslsigncode, digest)
                self.assertTrue(tool.parse_pe(signed.read_bytes()).security_size)
                self.assertEqual(tool.strip_signature(signed.read_bytes()), unsigned.read_bytes())
                self.assertIn("Signature verification", tool.verify_file(signed, cert, osslsigncode, openssl))
                self.assertIn("Signature verification", tool.verify_file(signed, der, osslsigncode, openssl))

    def test_real_build_when_inputs_and_tools_available(self):
        openssl = external("openssl", "ACPI_TEST_OPENSSL")
        osslsigncode = external("osslsigncode", "ACPI_TEST_OSSLSIGNCODE")
        if not openssl or not osslsigncode:
            self.skipTest("OpenSSL and osslsigncode are required for real build tests")
        found = False
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            cert_dir = directory / "private"
            for profile in tool.PROFILES:
                source = os.environ.get("ACPI_TEST_ORIGINAL_" + profile.arch.upper())
                if not source:
                    continue
                found = True
                source = Path(source)
                original = source.read_bytes()
                output = directory / (profile.arch + ".sys")
                manifest = directory / ("SHA256SUMS-" + profile.arch)
                args = ["build", "--arch", profile.arch, "--input", str(source), "--output", str(output),
                        "--cert-dir", str(cert_dir), "--manifest", str(manifest),
                        "--osslsigncode", osslsigncode, "--openssl", openssl]
                with contextlib.redirect_stdout(io.StringIO()):
                    self.assertEqual(tool.main(args), 0)
                signed = output.read_bytes()
                self.assertEqual(source.read_bytes(), original)
                self.assertTrue(tool.parse_pe(signed).security_size)
                self.assertEqual(hashlib.sha256(tool.strip_signature(signed)).hexdigest(), profile.stripped_sha256)
                self.assertIn("Signature verification", tool.verify_file(output, cert_dir / "test-cert.pem", osslsigncode, openssl))
                self.assertEqual(manifest.read_text(), hashlib.sha256(signed).hexdigest() + "  " + output.name + "\n")
        if not found:
            self.skipTest("set ACPI_TEST_ORIGINAL_X86 / ACPI_TEST_ORIGINAL_X64 to local originals")


class WindowsInstallerTests(unittest.TestCase):
    """windows/acpi-install.ps1 repeats what it needs to recognise the patched build."""

    def test_constants_match_the_profile(self):
        script = (ROOT / "windows" / "acpi-install.ps1").read_text(encoding="ascii")
        profile = tool.profile_for_arch("x64")
        for name, value in (("PatchOffset", f"0x{profile.patch_offset:X}"),
                            ("CodeSize", str(profile.signature_offset)),
                            ("CheckSum", f"0x{profile.stripped_checksum:X}"),
                            ("PatchedSha256", f"'{profile.stripped_sha256}'")):
            self.assertRegex(script, rf"(?m)^\${name}\s*= {value}$")


if __name__ == "__main__":
    unittest.main()
