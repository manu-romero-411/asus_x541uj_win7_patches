# Signing and trust

## What the tool does

`build` patches a known input, strips the old Microsoft signature, invokes `osslsigncode sign` to add an embedded Authenticode signature, verifies that stripping the new signature reproduces the known patched image, and verifies the new signature against the supplied certificate. It does not install a driver or modify boot configuration. The output is test-signed, not production-signed.

```bash
python3 acpi_patch.py build --arch x64 --input inputs/acpi-x64.sys \
  --output dist/acpi-x64.sys --cert-dir private
python3 acpi_patch.py verify dist/acpi-x64.sys --cert private/test-cert.pem
```

If you already have a certificate and unencrypted PEM private key:

```bash
python3 acpi_patch.py build --arch x86 --input inputs/acpi-x86.sys \
  --output dist/acpi-x86.sys --cert private/test-cert.pem --key private/test-key.pem
```

The tool accepts PEM or DER public certificates. DER is converted to PEM with OpenSSL. It does not accept PFX/P12 or password-protected private keys directly; convert/export them yourself only if you understand the security implications, or use your own signing workflow. Never upload a private key, PFX, or password. The generated key is unencrypted and is set to mode `0600` on POSIX; protect it with appropriate ACLs on Windows and preferably keep it outside the repository.

## Certificate generation

`cert` and `build --cert-dir` generate RSA-2048, a self-signed certificate with code-signing EKU, and a public DER copy. The default subject is `ACPI DDB Patch TEST ONLY`, and the default lifetime is 3650 days from generation. The default certificate and file digest is SHA-1 for compatibility with legacy Windows 7 test systems without KB3033929; this is not suitable as a modern production recommendation. Use `--hash sha256` for the file and new certificate when the target supports SHA-2 Authenticode. An existing certificate set is reused unchanged when `--cert-dir` is supplied. The tool does not add a timestamp by default; a timestamp is not a substitute for a trusted production signing chain.

```bash
python3 acpi_patch.py cert --out-dir private --subject "My ACPI Test" --days 3650
```

On an isolated Windows 7 test machine, import only the **public** `.cer` into Local Machine Trusted Root if you choose to trust that test certificate. From an elevated command prompt (example drive letter):

```cmd
certutil -addstore -f Root E:\test-cert.cer
```

If working with a separately supplied PnP package, Microsoft’s test-signing workflow also documents `TrustedPublisher`; this project does not generate an INF/CAT package. Do not install an unknown certificate. Do not use the project’s generated certificate as a general-purpose trusted root on a production machine.

## x64 versus x86

- **x64:** Microsoft documents an embedded signature for kernel-mode boot-start drivers; a catalog alone is not enough. Test Mode permits a test signature, but it does not make a completely unsigned driver acceptable. The x64 variant was reported to boot without F8 with Test Mode enabled and the certificate installed; normal policy was not tested.
- **x86:** Microsoft documents that an embedded signature is optional for 32-bit boot-start drivers in general; other signing policy and installation rules may still apply. This project embeds a signature on both architectures for consistency. The x86 variant has not been boot-tested. Do not assume that a 32-bit system will accept a modified in-box driver merely because it is 32-bit.

## Verification limitations

`verify` uses `osslsigncode verify -CAfile <cert> -ignore-timestamp -ignore-cdp -verbose`, plus `-ignore-crl` where that option exists. It checks the embedded signature/digest against the supplied certificate, but deliberately avoids network lookups and does not validate timestamp/CRL/CDP information. Without `--cert`, it uses system roots and a self-signed test certificate will normally fail. The tool does not claim that Windows will load the driver or that Microsoft trusts it. The x64 test result is a user-reported boot result, not a certification result.

## Why normal policy is not guaranteed

A self-signed test certificate is not a Microsoft production signature. On x64, turning off `testsigning` may produce `0xc0000428` or another signature failure. Microsoft documents that most cross-certificates expired in July 2021 and that new kernel-mode signatures cannot rely on expired cross-certificates. The Microsoft Hardware Dev Center/compatibility process is the documented production route; this project cannot guarantee that a modified Microsoft in-box driver is eligible. Do not attempt to bypass integrity checks with `nointegritychecks` on Windows 7; Microsoft documents that it is ignored on Windows 7/8.

## References

- [Microsoft: Kernel-mode code signing requirements](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/kernel-mode-code-signing-requirements--windows-vista-and-later)
- [Microsoft: Test-signing a driver through an embedded signature](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/test-signing-a-driver-through-an-embedded-signature)
- [Microsoft: How to install a test-signed driver for setup and boot](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/how-to-install-test-signed-driver-for-setup-and-boot)
- [Microsoft: Creating test certificates](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/creating-test-certificates)
- [Microsoft: Certificate deprecation](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/deprecation-of-software-publisher-certificates-and-commercial-release-certificates)
- [Microsoft: SHA-2 support (KB3033929)](https://learn.microsoft.com/en-us/security-updates/securityadvisories/2015/3033929)
