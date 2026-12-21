# Technical notes

## Scope

The reported bugcheck was `0x000000A5 (0x0000000000000011, 0x0000000000000008, 0xFFFFFA800D69D028, 0x0000000020160422)`. Microsoft documents `0x11` as an ACPI initialization failure and `0x08` as a DDB load failure. Parameter 3 is a pointer to the ACPI table; parameter 4 is the creator revision. `0x20160422` does not identify a DSDT/SSDT by itself. No specific firmware table was identified or repaired.

This patch changes one instruction in the DDB initialization path: `test eax,eax` (`85 C0`) becomes `xor eax,eax` (`31 C0`). It clears EAX and the sign flag so the following failure branch is not taken. It does not correct the AML parser result or the firmware table. The function still attempts to load the DDB; a failed load can leave functionality unavailable or cause later instability. The patch is deliberately narrow and is not a general ACPI fix.

## Exact builds and provenance

Both inputs are `6.1.7601.17514 (win7sp1_rtm.101119-1850)`. The x64 input was also compared byte-for-byte with the file provided by the user. The x86 input was obtained from Microsoft’s symbol server; the PDB GUID/age and MD5 were corroborated independently, but no x86 machine boot was tested.

| | x86 | x64 |
| --- | --- | --- |
| PE type | PE32 / machine `0x014C` | PE32+ / machine `0x8664` |
| Original size | 274,304 | 334,208 |
| Original SHA-256 | `ae69c142dc2210a4ae657c23cea4a6e7cb32c4f4eba039414123cac52157509b` | `fdaab7e23012b4d31537c5bdef245bb0a12fa060a072c250e21c68e18b22e002` |
| Original PE checksum | `0x4F583` | `0x5ACF6` |
| Original security table | `(267264, 7040)` | `(327168, 7040)` |
| `ACPIInitializeDDBs` RVA | `0x2E562` | `0x4D1F4` |
| `AMLILoadDDB` RVA | `0x15F0F` | `0x2B5E8` |
| Call to `AMLILoadDDB` RVA | `0x2E53C` | `0x4D277` |
| `test eax,eax` RVA | `0x2E543` | `0x4D27C` |
| Failure branch RVA | `0x2E545` | `0x4D27E` |
| Patch file offset | `0x29F43` | `0x3847C` |
| Branch instruction | `7D 08` (`jge`, target `0x2E54F`) | `78 2E` (`js`, target `0x4D2AE`) |
| Patched checksum, stale signature retained | `0x4A183` | `0x5ACA2` |
| Patched SHA-256, stale signature retained | `21abbfe727225f5298add321591f99731d4b0e5a8c506ffcd8b493a61b1fafbe` | `f736781b3dc81c70a9436253b67fe23eadd72e6e84066e27e3eab22c6926f82d` |
| Patched checksum, signature stripped | `0x4E1C4` | `0x5626E` |
| Patched SHA-256, signature stripped | `a469982b504c0b66cb721e65482628db8addd30bd769df3322990a36d71806d0` | `87765bf6d392eab82bc71cdafd7ef360e420acd74fb7448bbb9ccd104b20f8f4` |

The x86 `ACPIInitializeDDB` helper starts at RVA `0x2E50A` (PDB section 4, offset `0x450A`). The x86 `ACPIInitializeDDBs` symbol is section 4, offset `0x4562`. The x86 `AMLILoadDDB` symbol is section 1, offset `0x14F0F`. The x86 `objdump` display in this investigation included the image base `0x10000`; RVAs in the table are relative to the image base. The x86 patch offset `0x29F43` is odd; the changed byte is the high byte of a 16-bit word, so the checksum delta is `0x5400`, not `0x54`.

### x86 disassembly excerpt

```text
2e53c: e8 ce 79 fe ff    call  0x15f0f  ; AMLILoadDDB
2e541: 59                pop   ecx
2e542: 59                pop   ecx
2e543: 85 c0             test  eax,eax  ; patched to 31 c0
2e545: 7d 08             jge   0x2e54f
2e547: ff 76 20          push  DWORD PTR [esi+0x20]
2e54a: 56                push  esi
2e54b: 6a 08             push  8
2e54d: eb db             jmp   0x2e52a  ; shared 0xA5/0x11 path
2e54f: 8b 45 08          mov   eax,DWORD PTR [ebp+8]
```

### x64 disassembly excerpt

```text
4d277: e8 6c e3 fd ff    call  0x2b5e8  ; AMLILoadDDB
4d27c: 85 c0             test  eax,eax  ; patched to 31 c0
4d27e: 78 2e             js    0x4d2ae
4d280: 48 8b 44 24 40    mov   rax,QWORD PTR [rsp+0x40]
4d285: 48 89 46 10       mov   QWORD PTR [rsi+0x10],rax
4d2ae: 8b 47 20          mov   eax,DWORD PTR [rdi+0x20]
4d2b1: ba 11 00 00 00    mov   edx,0x11
4d2b6: 4c 8b cf          mov   r9,rdi
4d2b9: 44 8d 42 f7       lea   r8d,[rdx-0x9]  ; 8
4d2bd: b9 a5 00 00 00    mov   ecx,0xa5
```

## PE checksum and Authenticode

The tool recalculates the PE checksum after patching and after removing the old certificate table. It folds 16-bit words, excludes all four bytes of the checksum field, and adds the full file length. The security directory is not zeroed for checksum calculation; it is included like any other data. The original and known patched checksums above are verified against the files.

The original Microsoft signature becomes invalid when code changes. Keeping it (`--keep-signature`) is for byte-for-byte research only; `patch` strips it by default. `build` strips it and creates a new embedded signature. The certificate table offset/size and PE checksum are updated by `osslsigncode`. The tool verifies that stripping the new signature reproduces the exact known unsigned patched image before writing the output.

A prior x64 test-signed file has SHA-256 `2a25eff479729289f8acfb679daf5905ad0cea100ed4af8eda59957008df9319`. It was reported to boot without F8 in Test Mode. Its public test certificate DER SHA-256 is `dbbcacb9867155eb6e53e531d46b7fe88b09a336245a23df007878d59168311d`. The private key was deliberately deleted and is not available; the project generates a new local certificate instead. New signatures are not byte-for-byte identical to that prior file.

## Official symbol-server provenance

The tool never downloads these automatically. They are listed for provenance; do not redistribute the binaries without appropriate rights.

- x86 binary: `https://msdl.microsoft.com/download/symbols/ACPI.sys/4CE788E048000/ACPI.sys`
- x86 PDB: `https://msdl.microsoft.com/download/symbols/acpi.pdb/E7300A0CC3524834A4E1E55773C1901E1/acpi.pdb`; SHA-256 `180a7debbbd860c28820bec6a80b1fc82058d16e26bdc284a8a0079301932aac` (535,552 bytes).
- x64 binary: `https://msdl.microsoft.com/download/symbols/ACPI.sys/4CE7929457000/ACPI.sys`
- x64 PDB: `https://msdl.microsoft.com/download/symbols/acpi.pdb/4CCAFC55779D45F49D63AD1C8D245D701/acpi.pdb`; SHA-256 `209161aaf1567a74cc1ce88604a90417eda333b03d30cf33f8f485b0bb5d5d9f` (445,440 bytes).

See also [Microsoft: ACPI_BIOS_ERROR](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/bug-check-0xa5--acpi-bios-error).
