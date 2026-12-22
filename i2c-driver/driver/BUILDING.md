# Building `elan1200.sys`

Three ways to get a `.sys` out of this folder. Short version:

| Path | Where you build | Effort | Status |
|---|---|---|---|
| **A** | Windows 7 itself, with WDK 7.1 | 20 min, one download | documented, not run here (no Windows host) |
| **B** | Windows 7/10 VM on the Linux box, WDK 7.1 | 40 min | documented, not run here |
| **C** | Linux, zig (clang + lld-link) + WDK 7.1 headers | ~10 min once the headers are extracted | **verified: produces a valid x64 driver** |

A Windows kernel driver cannot be built with a plain Linux C compiler: it needs the WDK
headers (`ntddk.h`, `wdm.h`), the kernel import libraries (`ntoskrnl.lib`, `hal.lib`) and a
PE linker that understands `/DRIVER` and `SUBSYSTEM:NATIVE`. Path C supplies all three
without Windows (see below); the *result* still has to be signed and loaded on the target
machine, so Windows is still in the loop for testing.

---

## Path A — WDK 7.1 on Windows 7 (recommended)

WDK 7.1 is the toolchain that matches this target: it produces drivers for Windows 7 x64,
ships its own compiler (no Visual Studio needed) and installs **WinDbg** and **devcon**,
both of which you want.

### 1. Get the ISO

`en_windows_driver_kit_version_7.1.0_x86_x64_ia64_dvd_496758` (620 MB) from the Internet
Archive:

```
https://archive.org/download/en_windows_driver_kit_version_7.1.0_x86_x64_ia64_dvd_496758/en_windows_driver_kit_version_7.1.0_x86_x64_ia64_dvd_496758.iso
```

Burn it, mount it, or unpack it with 7-Zip on Windows.

### 2. Install

Run `KitSetup.exe` from the ISO root. Interactive install is fine; pick the
**full WDK** (not just the samples). If the installer complains about .NET, install
`Redist\Net2.0\dotnetfx.exe` first, or run the kit setup in Windows Vista compatibility
mode.

Default install path: `C:\WinDDK\7600.16385.1`.

### 3. Build

Open **Start → Windows Driver Kits → WDK 7600.16385.1 → Build Environments → Windows 7
(x64) Free Build Environment**, then:

```bat
cd <repo>\i2c-driver\driver
build
```

If you prefer the command line from any shell:

```bat
C:\WinDDK\7600.16385.1\bin\setenv.bat C:\WinDDK\7600.16385.1 fre x64 WNET
cd <repo>\i2c-driver\driver
build
```

Output: `objfre_win7_amd64\amd64\elan1200.sys`

The `sources` file sets no target version, so the build stamps for Vista/2008/Win7 —
irrelevant for this driver. Add `_NT_TARGET_VERSION=0x0601` to `sources` if you want the
loader to see an explicit Windows 7 target.

### 4. Sign it (test signature, no money needed)

```bat
cd objfre_win7_amd64\amd64

rem once: create a self-signed test certificate
makecert -r -pe -ss PrivateCertStore -n "CN=ELAN1200 test" elan1200test.cer

rem sign the driver
signtool sign /v /s PrivateCertStore /n "ELAN1200 test" elan1200.sys
```

Then enable test signing on the test machine and reboot:

```bat
bcdedit /set testsigning on
bcdedit /set nointegritychecks on
shutdown /r /t 0
```

The desktop shows the "Test Mode" watermark — that is expected and required.

### 5. Install the driver

```bat
rem devcon ships with the WDK
"C:\WinDDK\7600.16385.1\tools\devcon\amd64\devcon.exe" update elan1200.inf ACPI\ELAN1200
```

Or Device Manager → the unknown `ELAN1200` device → Update driver → browse to
`i2c-driver\driver` (the folder with the `.inf` and the built `.sys`).

### 6. Watch the log

Either:
* **DebugView** (Sysinternals, `dbgview.exe`) run as admin with *Capture → Capture Kernel*.
* **WinDbg** (`C:\WinDDK\7600.16385.1\Debuggers`), which needs:

```bat
bcdedit /debug on
bcdedit /dbgsettings serial debugport:1 baudrate:115200
```

A serial/null-modem USB adapter is the least painful way; a second machine or a VM runs
WinDbg side by side.

Expected output is documented in [README.md](README.md#expected-output).

### Uninstall / recover

```bat
devcon remove ACPI\ELAN1200
```

If the driver blue-screens on load, boot with **F8 → Disable driver signature enforcement**
(does not help) or better: **F8 → Last Known Good Configuration**, or delete
`C:\Windows\System32\drivers\elan1200.sys` from a Linux live stick (the service will fail
to start and the device stays unknown).

---

## Path B — Windows VM on the Linux box

Same as path A inside a VM (VirtualBox/VMware/qemu with 7 or 10). Advantages: snapshots
before every risky build, and your physical machine never sees the buggy driver.

Workflow:

```bash
# on Linux
VBoxManage sharedfolder add "Win7-build" --name repo --hostpath ~/Escritorio/asus_x541uj_win7_patches
```

Build in the VM, copy `elan1200.sys` + `elan1200.inf` back to the host, then install and
test on the physical machine. Signing still happens in the VM (makecert/signtool are
there).

Note: a Windows 10 VM with **WDK 10 + Visual Studio** also works and targets Windows 7
(`/target win7`); it is a much bigger install than WDK 7.1.

---

## Path C — Linux cross-build (verified)

A Windows kernel driver is just a PE32+ image, so it can be produced on Linux. This
path is **verified with this exact source tree**: it produces a 11,776-byte
`elan1200.sys` (13,392 bytes once signed) whose PE header reads *machine x86_64,
PE32+, subsystem NATIVE*, three sections (`.text`, `.rdata`, `.pdata`) and whose
import table contains only `ntoskrnl.exe` and `HAL.dll`.

Toolchain: **zig 0.17** (bundles clang 22 and `lld-link`) plus the WDK 7.1
headers/libraries from the ISO. No Windows, no Visual Studio, no LLVM install.

### 1. Extract the WDK 7.1 headers and libraries (once)

The payload is inside MSI→CAB pairs that use **LZX** compression, so `cabarchive`
cannot read them; 7-Zip 23 can.

```bash
mkdir -p ~/wdk71 && cd ~/wdk71
pip install --no-cache-dir pycdlib
curl -sLO https://www.7-zip.org/a/7z2301-linux-x64.tar.xz
tar xf 7z2301-linux-x64.tar.xz           # unpacks the "7zz" binary
./7zz x -y en_windows_driver_kit_version_7.1.0_x86_x64_ia64_dvd_496758.iso WDK/headers_cab001.cab WDK/libs_x64fre_cab001.cab

mkdir -p inc lib
./7zz x -y -oinc WDK/headers_cab001.cab
./7zz x -y -olib WDK/libs_x64fre_cab001.cab
```

The CABs store mangled names (`_ntddk.h_00357`). Restore them:

```bash
python3 - <<'EOF'
import os, re, collections
pat = re.compile(r"^_(.+)_\d{5}$")
for d in ("inc", "lib"):
    seen = collections.Counter()
    for f in os.listdir(d):
        m = pat.match(f)
        if not m:
            continue
        name = m.group(1)
        seen[name] += 1
        if seen[name] > 1:                      # collisions get a ~N suffix
            stem, dot, ext = name.partition(".")
            name = f"{stem}~{seen[name]}{dot}{ext}"
        os.rename(os.path.join(d, f), os.path.join(d, name))
    print(d, len(os.listdir(d)), "files")
EOF
```

You must end up with `inc/ntddk.h`, `inc/wdm.h`, `inc/ntstatus.h`, `lib/ntoskrnl.lib`,
`lib/hal.lib` and `lib/BufferOverflowK.lib`.

### 2. Build

```bash
pip install --no-cache-dir ziglang
export WDK_INC=~/wdk71/inc WDK_LIB=~/wdk71/lib
./build-linux.sh ~/build            # add --sign key.pem cert.pem to also sign
```

`build-linux.sh` does four things: creates the lowercase include aliases Windows
takes for granted, compiles both `.c` files with `zig clang`, links with
`zig lld-link`, and re-parses the resulting PE to check it is a native x64 driver.
The equivalent hand-typed command is:

```bash
Z=$(python3 -c 'import ziglang,os;print(os.path.join(os.path.dirname(ziglang.__file__),"zig"))')
"$Z" clang -target x86_64-pc-windows-msvc -c -o elan1200.obj \
    -ffreestanding -fno-builtin -fno-stack-protector -mno-red-zone -fms-extensions \
    -D_AMD64_ -DAMD64 -D_WIN64 -D_WIN32 -I ~/wdk71/inc elan1200.c
"$Z" lld-link /NODEFAULTLIB /DRIVER /SUBSYSTEM:NATIVE /ENTRY:DriverEntry /MACHINE:X64 \
    /DYNAMICBASE:NO /NXCOMPAT:NO /HIGHENTROPYVA:NO /OPT:REF /RELEASE \
    /OUT:elan1200.sys elan1200.obj dwi2c.obj \
    ~/wdk71/lib/ntoskrnl.lib ~/wdk71/lib/hal.lib ~/wdk71/lib/BufferOverflowK.lib
```

### 3. Two incompatibilities this path exposes (already handled in `elan1200.h`)

* **WDK 7.1 ships SAL 1.0.** Only `__in`/`__out`/`__inout` exist, so `_In_`,
  `_Inout_`, `_In_reads_bytes_`… are undefined. `elan1200.h` defines them as
  no-ops when they are missing, which keeps the source identical for WDK 7.1
  and for a modern WDK.
* **`STATUS_DEVICE_HARDWARE_ERROR` does not exist in 7.1.** The same value
  (`0xC0000185`) is called `STATUS_IO_DEVICE_ERROR` there; the header aliases it.

### 4. Sign it from Linux

`tools/authenticode_sign.py` builds the Authenticode blob itself (SHA-1 file
digest, RSA PKCS#1 v1.5, `SpcIndirectDataContent`), because neither `signtool`
nor `osslsigncode` is available here:

```bash
pip install --no-cache-dir cryptography
openssl req -x509 -newkey rsa:2048 -nodes -keyout test.key -out test.crt \
    -days 3650 -subj "/CN=ELAN1200 test"
./build-linux.sh ~/build --sign test.key test.crt
```

Then, on the Windows 7 machine: double-click `test.crt` → *Install Certificate* →
*Trusted Root Certification Authorities* (and *Trusted Publishers*), reboot with
`testsigning on`. `certutil -verify -urlfetch elan1200.sys` shows what Windows thinks.

If you do have `osslsigncode`, it works too and is simpler to trust:
`osslsigncode sign -certs test.crt -key test.key -h sha1 -in elan1200.sys -out out.sys`.

### Honest caveats

* `/ENTRY:DriverEntry` skips the compiler's GS stub; we compile with
  `-fno-stack-protector` so that no `__security_cookie` reference is emitted.
  Path A uses `GsDriverEntry` + `bufferoverflowk.lib` instead.
* Relocations are stripped (drivers are mapped at their preferred base) — that is
  what `/DRIVER` does, and the PE has no `.reloc` section by design.
* A test signature is not a production signature: Windows 7 boots with driver
  signature enforcement on, so the target machine needs `testsigning on` for this
  cross-built binary, exactly like a WDK 7.1 build would.
* Only `elan1200.sys` is cross-built. A `.cat` catalog (`inf2cat`) still needs
  `buildtools_x64fre.msi` and Windows; the INF therefore ships without one and
  relies on the embedded signature of the `.sys`.

---

## Troubleshooting

| Symptom | Cause |
|---|---|
| `build` says `BUILD: Compile errors: not linking` | normal first time, read the errors |
| device shows Code 39 | signature rejected: check `testsigning on` and that the .sys was signed |
| device shows Code 10 / driver not started | check DbgPrint output; the controller type check probably failed |
| no DbgPrint output at all | DebugView without *Capture Kernel*, or the driver never started |
| instant blue screen on start | most likely the interrupt: check that the DPC reads the input register |

## Why the link line carries `/DLL`

A native image without the `IMAGE_FILE_DLL` bit is rejected by the kernel
image loader with `STATUS_INVALID_IMAGE_FORMAT`; `sc start` then reports
**error 193** and not a single instruction of `DriverEntry` runs (DebugView
stays empty). Every real Windows 7 x64 driver carries `Characteristics 0x2022`
and `ImageBase 0x180000000`; building with `/DLL /DRIVER /SUBSYSTEM:NATIVE`
and without `:NO` overrides on `DYNAMICBASE`/`NXCOMPAT`/`HIGHENTROPYVA`
produces exactly those values.

Code alone is position independent on x64, so the linker would leave the
relocation table empty, and the kernel — which loads the image at a free range
rather than at its preferred base — needs to be able to move it. That is why
`elan1200.c` keeps `g_ElanUnloadRoutine` in `.data` and assigns it to
`DriverObject->DriverUnload`: one absolute pointer is enough to make the linker
emit a non-empty `.reloc`.

Reference values to check any candidate image against a known-good driver
(`FileHeader.Characteristics 0x2022`, `DllCharacteristics 0x41e0`,
`ImageBase 0x180000000`, `.pdata` and `.reloc` present, `SizeOfHeaders`
0x400).

## The PE checksum is not optional

`NtLoadDriver` verifies `OptionalHeader.CheckSum` and refuses the image with
**STATUS_IMAGE_CHECKSUM_MISMATCH** (`0xC0000221`), which the service manager
reports as **error 193** - the same code as a corrupt or wrong-architecture
image - before any of the driver runs. A checksum of 0 is not "no checksum":
it is a mismatch.

Two consequences for this build:

* `lld-link` computes the checksum for the image it emits, but
  `tools/authenticode_sign.py` appends the certificate table afterwards, and
  the checksum covers the whole file including that table. The signer now
  recomputes it; `tools/pe_checksum.py --check` gates the build.
* Any post-processing of an image (patching, re-packing, signing by hand)
  invalidates it. Reference values: Sysmon 0x3edd8, NotMyFault 0x1289e, and
  the check must pass for the two of them with the same algorithm, otherwise
  the algorithm is wrong.

## PCI configuration space on x64

`HalGetBusDataByOffset` is not supported on 64-bit Windows: on the target it
returned a short count (2 bytes) and no access took place, so the legacy path
never learned which device was at `00:15.1` nor where BAR0 was. Configuration
mechanism #1 (`0xCF8` address / `0xCFC` data) answers for bus 0 on every Intel
chipset, which is where the LPSS I2C controllers live.

clang does not inline `__inl`/`__outl` for the Windows x64 target - it emits
calls to compiler-rt helpers (`__inl`, `__outl`) that a freestanding driver
does not link against - so `pio_x64.s` spells the two instructions out. The
MSVC/WDK path uses the `__indword`/`__outdword` intrinsics instead.

The driver also sets the memory-decode bit of the PCI command register before
touching BAR0, because a BIOS that left it clear makes every read return all
ones.
