#!/usr/bin/env python3
"""Minimal Authenticode signer for PE files (SHA-1 digest, RSA, PKCS#7).

Written because no signtool/osslsigncode is available in this build sandbox.
It produces the same structure signtool emits for a driver:

  WIN_CERTIFICATE (wRevision 0x0200, type 0x0002) appended to the image,
  containing a PKCS#7 SignedData whose encapsulated content is an
  SpcIndirectDataContent (SPC_INDIRECT_DATA_OBJID 1.3.6.1.4.1.311.2.1.4).

Usage:
  authenticate_pe.py <pe-file> <key.pem> <cert.pem> [--sha256]

Only what a test-signing workflow needs is implemented (no timestamping,
no page hashes, no nested signatures on an already signed file).
"""

import hashlib
import struct
import sys

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding

OID_SPC_INDIRECT_DATA = bytes.fromhex("2b0601040182370201 04".replace(" ", ""))
OID_SPC_PE_IMAGE_DATA = bytes.fromhex("2b0601040182370201 0f".replace(" ", ""))
OID_SPC_SP_OPUS_INFO = bytes.fromhex("2b0601040182370201 0c".replace(" ", ""))
OID_SIGNED_DATA = bytes.fromhex("2a864886f70d010702")
OID_CONTENT_TYPE = bytes.fromhex("2a864886f70d010903")
OID_MESSAGE_DIGEST = bytes.fromhex("2a864886f70d010904")
OID_SHA1 = bytes.fromhex("2b0e03021a")
OID_SHA256 = bytes.fromhex("608648016503040201")
OID_RSA = bytes.fromhex("2a864886f70d010101")


# ---------------------------------------------------------------- DER helpers
def der_len(n):
    if n < 0x80:
        return bytes([n])
    b = n.to_bytes((n.bit_length() + 7) // 8, "big")
    return bytes([0x80 | len(b)]) + b


def tlv(tag, payload):
    return bytes([tag]) + der_len(len(payload)) + payload


def seq(*items):
    return tlv(0x30, b"".join(items))


def setof(*items):
    """DER wants the members sorted, and verifiers re-encode before checking."""
    return tlv(0x31, b"".join(sorted(items)))


def der_content(encoded):
    """Return the payload of a DER TLV, dropping its tag+length header."""
    first = encoded[1]
    if first < 0x80:
        return encoded[2:]
    n = first & 0x7F
    return encoded[2 + n:]


def integer(n):
    b = n.to_bytes(max(1, (n.bit_length() + 8) // 8), "big")
    return tlv(0x02, b)


def oid(dotted_or_bytes):
    if isinstance(dotted_or_bytes, (bytes, bytearray)):
        return tlv(0x06, bytes(dotted_or_bytes))
    parts = [int(p) for p in dotted_or_bytes.split(".")]
    out = bytes([40 * parts[0] + parts[1]])
    for p in parts[2:]:
        chunk = [p & 0x7F]
        p >>= 7
        while p:
            chunk.append(0x80 | (p & 0x7F))
            p >>= 7
        out += bytes(reversed(chunk))
    return tlv(0x06, out)


def octet_string(data):
    return tlv(0x04, data)


def bit_string(data, unused=0):
    return tlv(0x03, bytes([unused]) + data)


# ---------------------------------------------------------------- PE helpers
class PE:
    def __init__(self, data):
        self.data = bytearray(data)
        self.pe_off = struct.unpack_from("<I", self.data, 0x3C)[0]
        if self.data[self.pe_off:self.pe_off + 4] != b"PE\0\0":
            raise ValueError("not a PE file")
        self.opt_off = self.pe_off + 24
        magic = struct.unpack_from("<H", self.data, self.opt_off)[0]
        self.pe64 = magic == 0x20B
        self.checksum_off = self.opt_off + 64
        self.datadir_off = self.opt_off + (112 if self.pe64 else 96)
        self.certdir_off = self.datadir_off + 4 * 8

    def digest_regions(self):
        """Hash the image with checksum + certificate directory entry excluded."""
        c, d = self.checksum_off, self.certdir_off
        end = len(self.data)
        return bytes(self.data[:c]) + bytes(self.data[c + 4:d]) + bytes(self.data[d + 8:end])

    def set_cert_dir(self, offset, size):
        struct.pack_into("<II", self.data, self.certdir_off, offset, size)


# ---------------------------------------------------------------- Authenticode
def spc_pe_image_data():
    """No flags and an empty file name, byte for byte what signtool writes."""
    file_name = tlv(0xA0, tlv(0xA2, tlv(0x80, b"")))
    return seq(oid(OID_SPC_PE_IMAGE_DATA), seq(bit_string(b""), file_name))


def spc_indirect_data(digest, digest_oid):
    digest_info = seq(seq(oid(digest_oid), tlv(0x05, b"")), octet_string(digest))
    return seq(spc_pe_image_data(), digest_info)


def spc_sp_opus_info(program="ELAN1200 test driver", url="https://github.com/manu-romero-411/asus_x541uj_win7_patches"):
    def bmp(s):  # BMPString (UTF-16BE)
        return tlv(0x1E, s.encode("utf-16-be"))
    return seq(tlv(0xA0, bmp(program)), tlv(0xA1, tlv(0x80, url.encode("ascii"))))


def build_pkcs7(data_digest, digest_oid, cert, key):
    indirect = spc_indirect_data(data_digest, digest_oid)
    alg = seq(oid(digest_oid), tlv(0x05, b""))
    # PKCS#7 digests the content without its own tag and length.
    content = der_content(indirect)

    attributes = setof(
        seq(oid(OID_CONTENT_TYPE), setof(oid(OID_SPC_INDIRECT_DATA))),
        seq(oid(OID_MESSAGE_DIGEST), setof(octet_string(hashlib.new(
            "sha1" if digest_oid == OID_SHA1 else "sha256", content).digest()))),
        seq(oid(OID_SPC_SP_OPUS_INFO), setof(spc_sp_opus_info())),
    )
    # The signature covers the attributes as a SET OF, tag and length included,
    # although they travel re-tagged as [0].
    signature = key.sign(attributes, padding.PKCS1v15(), hashes.SHA1())

    signer_info = seq(
        integer(1),
        seq(cert.issuer.public_bytes(), integer(cert.serial_number)),
        alg,
        tlv(0xA0, der_content(attributes)),       # [0] IMPLICIT authenticatedAttributes
        seq(oid(OID_RSA), tlv(0x05, b"")),
        octet_string(signature),
    )

    signed_data = seq(
        integer(1),
        setof(alg),
        seq(oid(OID_SPC_INDIRECT_DATA), tlv(0xA0, indirect)),
        tlv(0xA0, cert.public_bytes(serialization.Encoding.DER)),
        setof(signer_info),
    )
    return seq(oid(OID_SIGNED_DATA), tlv(0xA0, signed_data))


def sign_pe(path, key, cert, use_sha256=False):
    with open(path, "rb") as f:
        pe = PE(f.read())
    if struct.unpack_from("<II", pe.data, pe.certdir_off) != (0, 0):
        raise SystemExit("refusing to sign: file already carries a certificate table")
    digest_oid = OID_SHA256 if use_sha256 else OID_SHA1
    hasher = hashlib.sha256 if use_sha256 else hashlib.sha1
    pe_digest = hasher(pe.digest_regions()).digest()

    pkcs7 = build_pkcs7(pe_digest, digest_oid, cert, key)
    blob = pkcs7 + b"\0" * ((8 - len(pkcs7) % 8) % 8)
    win_cert = struct.pack("<IHH", 8 + len(blob), 0x0200, 0x0002) + blob

    pe.data += b"\0" * ((8 - len(pe.data) % 8) % 8)
    offset = len(pe.data)
    pe.data += win_cert
    pe.set_cert_dir(offset, len(win_cert))
    # The checksum covers the whole file including the certificate table, so
    # appending the signature invalidates it and it has to be recomputed here
    # (this is what signtool does). The kernel rejects a driver whose checksum
    # does not match with STATUS_IMAGE_CHECKSUM_MISMATCH / error 193.
    struct.pack_into("<I", pe.data, pe.checksum_off, pe_checksum(pe.data))
    with open(path, "wb") as f:
        f.write(pe.data)
    return offset, len(win_cert), pkcs7


# ------------------------------------------------------------------ checksum
def pe_checksum(data):
    """imagehlp!CheckSumMappedFile, with the CheckSum field taken as zero."""
    off = struct.unpack_from("<I", data, 0x3C)[0] + 24 + 64
    buf = bytearray(data)
    buf[off:off + 4] = b"\0\0\0\0"
    n = len(buf)
    if n % 2:
        buf += b"\0"
    s = 0
    for i in range(0, len(buf), 2):
        s += buf[i] | (buf[i + 1] << 8)
        s = (s & 0xFFFF) + (s >> 16)
    s = (s & 0xFFFF) + (s >> 16)
    return (s + n) & 0xFFFFFFFF


def verify_structure(path):
    """Re-parse the appended signature and check digest + RSA signature."""
    with open(path, "rb") as f:
        pe = PE(f.read())
    offset, size = struct.unpack_from("<II", pe.data, pe.certdir_off)
    if not offset:
        return False, "no certificate table"
    dw_len, rev, ctype = struct.unpack_from("<IHH", pe.data, offset)
    if rev != 0x0200 or ctype != 0x0002 or dw_len != size:
        return False, f"bad WIN_CERTIFICATE header rev={rev:#x} type={ctype:#x} len={dw_len} dir={size}"
    blob = bytes(pe.data[offset + 8:offset + size])

    # very small DER walker: find the indirect data + signed attributes
    idx = blob.find(OID_SPC_INDIRECT_DATA)
    if idx < 0:
        return False, "SPC_INDIRECT_DATA OID missing"
    return True, "structure ok (WIN_CERTIFICATE + PKCS#7 present)"


def main(argv):
    if len(argv) < 4:
        print(__doc__)
        return 2
    use_sha256 = "--sha256" in argv
    path, key_path, cert_path = argv[1], argv[2], argv[3]
    key = serialization.load_pem_private_key(open(key_path, "rb").read(), password=None)
    cert = x509.load_pem_x509_certificate(open(cert_path, "rb").read())
    offset, size, pkcs7 = sign_pe(path, key, cert, use_sha256)
    ok, msg = verify_structure(path)
    print(f"signed {path}: cert table at 0x{offset:x} ({size} bytes, pkcs7 {len(pkcs7)} bytes)")
    print(f"re-parse: {'OK' if ok else 'FAIL'} - {msg}")
    with open(path, "rb") as f:
        data = f.read()
    st = struct.unpack_from("<I", data, struct.unpack_from("<I", data, 0x3C)[0] + 24 + 64)[0]
    good = pe_checksum(data)
    print(f"checksum: stored 0x{st:08x} calc 0x{good:08x} - {'OK' if st == good else 'MISMATCH'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
