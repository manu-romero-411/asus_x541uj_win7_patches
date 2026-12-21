# Building `elan1200.sys`

Three ways to get a `.sys` out of this folder. Short version:

| Path | Where you build | Effort | Recommendation |
|---|---|---|---|
| **A** | Windows 7 itself, with WDK 7.1 | 20 min, one download | **recommended** |
| **B** | Windows 7/10 VM on the Linux box, WDK 7.1 | 40 min | good if you want the test machine clean |
| **C** | Linux, clang-cl + lld + WDK headers | hours, experimental | only if you enjoy it |

A Windows kernel driver cannot be built with the plain Linux toolchain: it needs the WDK
headers (`ntddk.h`, `wdm.h`), the kernel import libraries (`ntoskrnl.lib`, `hal.lib`) and a
PE linker that understands `/DRIVER` and `SUBSYSTEM:NATIVE`. You also need Windows anyway
to load, sign and debug the result, so path A is the shortest route.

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

## Path C — Linux cross-build (experimental)

Possible, because a driver is just a PE/COFF image. It needs:

1. **WDK 7.1 headers and import libraries.** They live inside the ISO as MSI + CAB pairs:

   * `WDK\headers.msi` + `WDK\headers_cab001.cab`
   * `WDK\libs_x64fre.msi` + `WDK\libs_x64fre_cab001.cab`
   * `WDK\buildtools_x64fre.msi` (optional: `stampinf`, `inf2cat`)

   Extract without Windows:

   ```bash
   pip install pycdlib cabarchive
   # pull the .cab files out of the ISO
   python3 - <<'EOF'
   import pycdlib
   iso = pycdlib.PyCdlib(); iso.open("wdk71.iso")
   for f in ("headers_cab001.cab", "libs_x64fre_cab001.cab"):
       iso.get_file_from_iso(open(f, "wb"), iso_path="/WDK/" + f)
   iso.close()
   EOF
   cabarchive -x headers_cab001.cab -d wdk/inc
   cabarchive -x libs_x64fre_cab001.cab -d wdk/lib
   ```

   You should end up with `wdk/inc/ntddk.h`, `wdk/inc/wdm.h` and
   `wdk/lib/win7/amd64/ntoskrnl.lib`.

2. **clang + lld** (clang-cl mode). Any recent LLVM works:

   ```bash
   clang-cl --target=x86_64-pc-windows-msvc /kernel /GS- /Gs- /c \
       /I wdk/inc /I wdk/inc/ddk /I ../include \
       /Foelan1200.obj elan1200.c
   ```

3. **Link** with `lld-link`:

   ```bash
   lld-link /DRIVER /SUBSYSTEM:NATIVE /ENTRY:DriverEntry /MACHINE:X64 \
       /NODEFAULTLIB /OUT:elan1200.sys \
       elan1200.obj dwi2c.obj \
       wdk/lib/win7/amd64/ntoskrnl.lib wdk/lib/win7/amd64/hal.lib \
       wdk/lib/win7/amd64/bufferoverflowk.lib
   ```

4. **Sign** from Linux with `osslsigncode` (SHA-1 keeps Windows 7 happy):

   ```bash
   openssl req -x509 -newkey rsa:2048 -keyout test.key -out test.crt -days 3650 \
       -subj "/CN=ELAN1200 test" -nodes
   osslsigncode sign -certs test.crt -key test.key -n "ELAN1200 test" \
       -in elan1200.sys -out elan1200.signed.sys
   cp elan1200.signed.sys elan1200.sys
   ```

Honest caveats:

* `/ENTRY:DriverEntry` skips the compiler's GS entry stub; `/GS-` makes that consistent.
  Some builds prefer `GsDriverEntry` + `bufferoverflowk.lib`.
* Expect a session of header and linker flag fighting: mixing a 2009 SDK with a 2024
  clang works, but the odd `#pragma` may need `-Wno-` flags.
* The signed driver still has to be tested with `testsigning on` on Windows, so you never
  escape Windows entirely.
* This pipeline is **not verified in this repository**. Path A is.

---

## Troubleshooting

| Symptom | Cause |
|---|---|
| `build` says `BUILD: Compile errors: not linking` | normal first time, read the errors |
| device shows Code 39 | signature rejected: check `testsigning on` and that the .sys was signed |
| device shows Code 10 / driver not started | check DbgPrint output; the controller type check probably failed |
| no DbgPrint output at all | DebugView without *Capture Kernel*, or the driver never started |
| instant blue screen on start | most likely the interrupt: check that the DPC reads the input register |
