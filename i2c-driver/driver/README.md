# elan1200.sys — M0 skeleton

Windows 7 WDM driver skeleton for the ELAN1200 I²C-HID touchpad. It does **not** create a
HID device yet (that is M4); it proves the hardware path end to end and logs everything it
finds.

## Binding model (M0b)

The driver installs on the **LPSS I²C controller** (`PCI\VEN_8086&DEV_9D61`), not on the
ACPI touchpad node. On a stock Windows 7 `ACPI\ELAN1200` never appears: the ACPI children
of the controller are enumerated by Intel's Serial IO driver, which does not support this
chip, so there is no device to bind to (verified on the reference machine: 23 ACPI nodes,
none of them the touchpad, `iaLPSS2i_I2C` absent). Owning the controller also avoids the
other dead end: Intel's Windows 7 driver exposes no public I²C interface (no SpbCx).

Consequences of this model: BAR0 comes from the translated resources of the PCI function,
and the pad's data-ready line is a GPIO, not one of our interrupts, so reports are read by
polling at 100 Hz until M5 wires up the GPIO line.

The older ACPI-child mode is still compiled in (bind `ACPI\ELAN1200` and use its
`Interrupt()` resource); the INF is what decides.

### M0c — legacy service mode

Getting the PnP routes to bind proved to be the actual obstacle on the reference machine:
`pnputil` stores the INF and never binds it, and neither the ACPI touchpad node nor its
parent's children ever get enumerated. The driver can therefore also run as a plain kernel
service, without INF, without PnP and without Device Manager:

```bat
copy elan1200.sys %SystemRoot%\System32\drivers\
sc create elan1200 type= kernel start= demand binPath= %SystemRoot%\System32\drivers\elan1200.sys
reg add HKLM\SYSTEM\CurrentControlSet\Services\elan1200 /v LegacyMode /t REG_DWORD /d 1 /f
sc start elan1200
```

With `LegacyMode = 1` in its service key, `DriverEntry` takes the controller by PCI address
(00:15.1 first, then 00:15.0), maps it, and runs the same bring-up as the PnP path. This
turns a silent PnP failure into an explicit `sc start` error code, which is what makes the
hardware path debuggable at all. For a production driver the controller would be claimed
through PnP; for proving the silicon, this is the shortest route.

## What it does on start

1. Reads the hardware id of the PDO, maps the controller's memory window and checks
   `IC_COMP_TYPE == 0x44570140`.
2. Initialises the DesignWare controller for 400 kHz / 120 MHz and logs the Intel LPSS
   private registers (`0x200`, `0x204`) that a BIOS can leave in a bad state.
3. Probes `0x15` and `0x2C` for the pad; on the one that answers, reads the 30-byte HID
   descriptor from register `0x0001` and validates `0x1E 0x00`.
4. Reads the first bytes of the report descriptor from register `0x0002`
   (expects `05 01 09 02 a1 01`).
5. Sends `SET_POWER(ON)` and `RESET`.
6. In controller mode, reads 16 bytes from register `0x0003` from a 10 ms polling timer (the
   DPC runs the transfer at DISPATCH_LEVEL: ~2 % of one core). In ACPI-child mode it
   connects the interrupt from the translated resource instead.
7. Logs every 50th report, including report ID and the first bytes.

## Layout

| File | Contents |
|---|---|
| `elan1200.c` | `DriverEntry`, `AddDevice`, PnP/power dispatch, ISR, DPC, report read, polling fallback |
| `elan1200.h` | device context, register map, constants, prototypes |
| `dwi2c.c` | DesignWare register access, controller init, polled transfers, HID-over-I²C register and command helpers |
| `elan1200.inf` | installs on `ACPI\ELAN1200` |
| `sources`, `makefile` | WDK 7.1 build files |
| `build-linux.sh` | cross-build + optional signing from Linux (verified, path C) |
| `BUILDING.md` | how to compile, sign and install it |

## Building

Full instructions for all three routes (Windows + WDK 7.1, Windows VM, Linux
cross-build) are in [BUILDING.md](BUILDING.md). Short version:

```bat
cd i2c-driver\driver
<path>\WinDDK\7600.16385.1\bin\setenv.bat <path>\WinDDK\7600.16385.1 fre x64 wnet
build
```

From Linux, with the WDK 7.1 headers extracted once (no Windows needed to *build*):

```bash
pip install --no-cache-dir ziglang
WDK_INC=~/wdk71/inc WDK_LIB=~/wdk71/lib ./build-linux.sh ~/build --sign test.key test.crt
```

Or from a Visual Studio + WDK 10 setup, target Windows 7 x64 and build the same sources.

The machine must be prepared for test signing:

```bat
bcdedit /set testsigning on
bcdedit /set nointegritychecks on
```

Then install with the device manager (update driver → browse to the folder with the
`.inf`) or:

```bat
devcon update elan1200.inf ACPI\ELAN1200
```

## Watching the log

Use DebugView (Sysinternals) with *Capture Kernel* enabled, or WinDbg:

```bat
bcdedit /debug on
bcdedit /dbgsettings serial debugport:1 baudrate:115200
```

## Expected output

```
ELAN1200: DriverEntry
ELAN1200: PDO hardware id PCI\VEN_8086&DEV_9D61&SUBSYS_18D01043&REV_21
ELAN1200: controller 8086:9d61 (I2C1, the one with the pad)
ELAN1200: AddDevice, PDO 86xxxxxx lower 87xxxxxx
ELAN1200: resource memory 0xf7... length 0x1000
ELAN1200: mode controller (PCI)
ELAN1200: BAR0 0xf7... (4096 bytes) mapped at FExxxxxx [from PnP]
ELAN1200: device answers at 0x15 (1e 00 .. ..)
ELAN1200: DesignWare type 0x44570140 version 0x3131312a param 0x00xxxxxx (tx fifo .., rx fifo ..)
ELAN1200: HID descriptor ok: report desc 356 bytes at 0x0002, input 0x0003, max input 16, cmd 0x0005, data 0x0006, vid 04f3 pid 3045 ver 0011
ELAN1200: report descriptor starts 05 01 09 02 a1 01 (expect 05 01 09 02 a1 01)
ELAN1200: polling every 10 ms (controller mode)
ELAN1200: started
ELAN1200: irq=51 reports=51 id=0x04 len=16 data=04 03 d7 ...
```

## Caveats

* **Not compiled yet.** Treat the first build as a compile-fix session: the code is
  written against WDK 7.1 headers but has not been through `build`.
* BAR0 is taken from PCI config space for brevity. Before M6 this should come from the
  PCI function's translated resources and respect power state changes.
* No HID registration, so `COL01`/`COL02` do not appear in device manager yet. A
  level-triggered interrupt is only safe here because the DPC always reads the input
  register, which is what deasserts the line — keep that invariant.
* Error paths after `ElanMapController` return without unmapping in a few places; fix
  when turning this into a real driver.
