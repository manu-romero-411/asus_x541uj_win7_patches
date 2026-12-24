# Windows 7 ACPI DDB patch (x86 / x64)

A small, auditable tool to patch the exact Windows 7 SP1 `acpi.sys` 6.1.7601.17514 builds and optionally create an **embedded Authenticode test signature**. It targets only the `0xA5 (0x11, 0x08)` ACPI DDB-load failure. It does **not** fix firmware, AML, or all ACPI bugchecks. Use on an isolated test machine only; a modified kernel driver can prevent Windows from booting.

This component lives in `acpi_driver/` in the ASUS X541UJ / F541UJ repository. Run the commands below from that directory (`cd acpi_driver` from the repository root).

> **Status:** The x64 patch and a separately generated x64 test signature were used on an ASUS F541UJ (i7-7500U, 16 GB) running Windows 7 x64; the user reported that it booted without F8 with `testsigning` enabled and the certificate installed. Booting with `testsigning off` was not tested. The x86 patch site was independently located in an official Microsoft symbol-server binary and the patch/signing tool was exercised offline, but **x86 has not been boot-tested**. Neither variant is production-signed. The project is not affiliated with Microsoft or ASUS.

## What is included

- `acpi_patch.py`: standard-library-only Python CLI; SHA-256 allowlist for two exact input builds; PE checksum correction; old-signature removal; embedded signing and verification via `osslsigncode`.
- `windows/`: scripts that make Windows load a patched file you already have; see [Installing](#installing).
- `tests/`: offline unit tests and optional real-binary/signing integration tests. No Microsoft binaries or private keys are included.
- `docs/TECHNICAL.md`: exact hashes, offsets, disassembly, and why the patch is limited.
- `docs/SIGNING.md`: certificate generation, signing, verification, and Windows 7 SHA-1/SHA-256 considerations.
- `docs/RECOVERY.md`: Test Mode, BCD rollback, DriverStore/WinSxS, and offline recovery.

This component does **not** include `acpi.sys`, a signed driver, a private key, an INF/CAT package, an ISO, or any automatic changes to BCD/DriverStore/WinSxS. It does not download or upload anything. It produces a signed file locally from an input you supply. Do not redistribute Microsoft binaries or modified derivatives unless you have the necessary rights. The project’s own tooling and documentation are MIT-licensed; that license does not cover Microsoft files.

## Quick start

### 1. Get the correct input

Use a legitimate copy from your own Windows 7 SP1 media or installation. The supported builds are:

| Architecture | Version | File size | SHA-256 of the original Microsoft-signed file |
| --- | --- | ---: | --- |
| x86 | 6.1.7601.17514 | 274,304 | `ae69c142dc2210a4ae657c23cea4a6e7cb32c4f4eba039414123cac52157509b` |
| x64 | 6.1.7601.17514 | 334,208 | `fdaab7e23012b4d31537c5bdef245bb0a12fa060a072c250e21c68e18b22e002` |

The tool refuses unknown builds, including different service packs, cumulative updates, and files with unexpected signatures. It also recognizes the exact known patched/unsigned variants and the previously known x64 test-signed file. Do not rename an x86 binary to x64 or vice versa. The `--arch` option is an extra guard. The official Microsoft symbol-server URLs and PDB identifiers are listed in [TECHNICAL.md](docs/TECHNICAL.md); downloading is optional and not performed by the tool.

### 2. Install host dependencies

- Python 3.9 or newer. Python 3.9 is the last Python line that supported Windows 7; a current Windows/Linux host is recommended for generating files for an offline Windows 7 target.
- [osslsigncode](https://github.com/mtrojnar/osslsigncode) 2.x on `PATH` (or pass `--osslsigncode`). Tested with 2.9-2.
- OpenSSL on `PATH` (or pass `--openssl`) if generating a certificate or converting DER to PEM. Tested with OpenSSL 3.5.10.

On Debian/Ubuntu: `sudo apt-get install python3 openssl osslsigncode`. On Windows, use Python and an `osslsigncode.exe`/`openssl.exe` you trust; WSL2 is another option. The `patch` and `inspect` commands do not need external tools. The `build` command needs `osslsigncode`; it needs OpenSSL only when generating a certificate or converting DER.

### 3. Inspect and generate a signed file

Linux/macOS/WSL:

```bash
python3 acpi_patch.py inspect inputs/acpi-x64.sys
python3 acpi_patch.py build --arch x64 \
  --input inputs/acpi-x64.sys --output dist/acpi-x64.sys \
  --cert-dir private --manifest dist/SHA256SUMS
```

Windows Command Prompt / PowerShell (use `py -3` if available):

```cmd
py -3 acpi_patch.py inspect inputs\acpi-x86.sys
py -3 acpi_patch.py build --arch x86 --input inputs\acpi-x86.sys --output dist\acpi-x86.sys --cert-dir private --manifest dist\SHA256SUMS-x86
```

Use a separate output/manifest for each architecture; do not overwrite a manifest for the other architecture. The `private/` directory is ignored by Git. Prefer keeping it outside the repository entirely. `build --cert-dir private` generates a certificate/key only if that directory has no certificate files; it reuses a complete set and refuses a partial set. `--force` never replaces an existing key in `build`.

If you already have your own test certificate and unencrypted PEM private key:

```bash
python3 acpi_patch.py build --arch x64 --input inputs/acpi-x64.sys \
  --output dist/acpi-x64.sys --cert private/test-cert.pem --key private/test-key.pem
```

A generated set contains:

| File | Purpose |
| --- | --- |
| `test-cert.pem` | Public certificate, PEM; used by `osslsigncode` |
| `test-cert.cer` | Public certificate, DER; can be imported on the test PC |
| `test-key.pem` | **Private key; never upload, share, or commit it** |

The default file and certificate digest is SHA-1 for legacy Windows 7 testing without KB3033929. This is not a modern production recommendation. Use `--hash sha256` only if the target supports SHA-2 Authenticode (e.g. with the relevant update); see [SIGNING.md](docs/SIGNING.md). `--hash` applies to the file and to a newly generated certificate; an existing certificate is reused unchanged. No timestamp is added by default. The tool verifies the embedded signature against the supplied certificate before publishing the output locally; this is not proof of Microsoft/production trust or of boot compatibility.

### 4. Verify locally

```bash
python3 acpi_patch.py inspect dist/acpi-x64.sys
python3 acpi_patch.py verify dist/acpi-x64.sys --cert private/test-cert.pem
sha256sum -c dist/SHA256SUMS
```

`inspect` reports whether a certificate table exists; it does **not** verify a signature. `verify` verifies the embedded signature and digest against the supplied certificate; it ignores timestamp/CRL/CDP checks for offline use. To verify a pre-existing test certificate on Windows, import only the public `.cer` on the isolated test machine; never import or distribute the private key.

## Installing

Only x64, on the laptop itself, as administrator. Working on the F541UJ: it boots from the renamed copy.

1. Copy the `windows/` folder to the laptop. If its `acpi.sys` is not patched yet, put the signed output of `build` in that folder as `acpi-x64.sys`.
2. Run `INSTALL.bat` and restart.
3. Run `STATUS.bat`. *Loaded now* has to say `acpi-x541uj.sys`.

The script does not replace `acpi.sys`. It leaves the patched copy next to it, as `acpi-x541uj.sys`, and points the `ImagePath` of the ACPI service to that file, so a repair of the original does not affect the boot. It refuses any file that is not the exact known patched build, or whose signature does not match its contents.

If Windows does not start, press F8 and choose *Last Known Good Configuration*: it brings back the previous `ImagePath`. That is only a way back while `acpi.sys` is a patched one too, so do not restore the original. `UNINSTALL.bat` checks the same thing before it goes back.

An in-place repair of Windows, or reinstalling the ACPI device, sets the original path again.

## Test Mode and DriverStore: short answer

- **Can Test Mode be disabled?** The BCD flag can be disabled, but a self-test-signed x64 driver should not be expected to load under normal policy; `0xc0000428` is a possible outcome. The x64 machine was not tested with it off. Keep `testsigning on` for the working setup unless you deliberately test a rollback plan. The flag is persistent; F8 is only for one boot. See [RECOVERY.md](docs/RECOVERY.md).
- **Is DriverStore required?** Not for the already-working boot if the active ACPI service loads `System32\drivers\acpi.sys`. DriverStore is a separate staging/reinstallation/repair source and is not a substitute for the embedded boot-start signature. If a repair/reinstall restores the original file, investigate the package source and servicing behavior. Do not manually overwrite DriverStore/WinSxS; Microsoft documents that staged files should not be changed outside the staging process. See [RECOVERY.md](docs/RECOVERY.md).
- **Production signing?** This project cannot create a Microsoft-approved signature or guarantee that a modified Microsoft driver is eligible for production signing. Most cross-certificates expired in July 2021; do not rely on buying a new cross-signing certificate for Windows 7. See [SIGNING.md](docs/SIGNING.md).

## Other commands

```bash
# Unsigned patched copy (old signature removed; do not deploy on x64 without signing)
python3 acpi_patch.py patch --arch x64 --input inputs/acpi-x64.sys --output dist/acpi-x64-unsigned.sys

# Research only: retain the original Microsoft signature (INVALID after patching)
python3 acpi_patch.py patch --arch x64 --input inputs/acpi-x64.sys --output dist/acpi-x64-stale.sys --keep-signature

# Generate a certificate separately (never overwrite an existing key by default)
python3 acpi_patch.py cert --out-dir private --subject "My ACPI Test" --days 3650

# Run tests (no Microsoft binaries required)
python3 -m unittest discover -s tests -v
```

All output files are created separately; input files are never modified. Existing outputs are refused unless `--force` is explicit. The tool refuses to patch an unknown input even if the byte pattern happens to match. It does not modify BCD, firmware, partitions, DriverStore, WinSxS, or the live `System32\drivers` directory; only the scripts in `windows/` touch the installed system.

## Repository layout and GitHub CI

All ACPI sources, documentation, and tests live under `acpi_driver/`. The active GitHub Actions workflow is at `.github/workflows/acpi-driver-tests.yml` in the repository root because GitHub only discovers workflows there; it runs commands with `acpi_driver` as the working directory. The original standalone workflow is also retained at `acpi_driver/.github/workflows/tests.yml` for use if this directory is copied as a separate repository.

The tests use synthetic PE fixtures and optional real-binary integration tests. To run the latter locally, set `ACPI_TEST_ORIGINAL_X64` and/or `ACPI_TEST_ORIGINAL_X86` to your own input files, and set `ACPI_TEST_OSSLSIGNCODE`/`ACPI_TEST_OPENSSL` if those tools are not on `PATH`. The repository contains no fixture binaries. The workflow runs the offline tests and skips unavailable integrations.

Do not commit `inputs/`, `private/`, `dist/`, or any `.sys`; the nested `.gitignore` excludes them by default. The tool does not use GitHub credentials or publish remotely. Nothing here stages a package in DriverStore.

## References

- [Microsoft: ACPI_BIOS_ERROR 0xA5](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/bug-check-0xa5--acpi-bios-error)
- [Microsoft: Kernel-mode code signing requirements](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/kernel-mode-code-signing-requirements--windows-vista-and-later)
- [Microsoft: Test-signing a driver through an embedded signature](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/test-signing-a-driver-through-an-embedded-signature)
- [Microsoft: Enable loading of test-signed drivers](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/the-testsigning-boot-configuration-option)
- [Microsoft: How to install a test-signed driver for setup and boot](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/how-to-install-test-signed-driver-for-setup-and-boot)
- [Microsoft: Driver Store](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/driver-store)
- [Microsoft: Certificate deprecation](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/deprecation-of-software-publisher-certificates-and-commercial-release-certificates)
