# Recovery, Test Mode, and DriverStore

## Do not change a working setup without a rollback plan

The ASUS F541UJ x64 setup was reported to boot without F8 with the test-signed driver and `testsigning` enabled. It has not been tested with `testsigning off`. Keep a backup of the working signed file, the public certificate, and a bootable recovery/installation medium. Do not format, change partitions, or flash firmware as part of this patch.

## Test Mode versus F8

F8’s “Disable Driver Signature Enforcement” option is for one boot. `testsigning on` is a persistent BCD setting for the selected entry and is intended for testing. It does not make completely unsigned x64 boot-start drivers acceptable. The tool generates an embedded signature; a catalog or DriverStore copy is not a substitute.

From an elevated Command Prompt in the running Windows installation:

```cmd
bcdedit /enum {current}
bcdedit /set {current} testsigning on
```

Restart for changes to take effect. To test normal policy only after you have recovery access:

```cmd
bcdedit /set {current} testsigning off
```

Restart. If Windows fails (for example `0xc0000428`), restore Test Mode from recovery or restore a known working driver. Do not treat the watermark as the only indicator; inspect BCD and the actual boot result. Do not use `nointegritychecks` on Windows 7/8; Microsoft documents that it is ignored there.

## BCD backup and offline recovery

From running Windows, back up the BCD to external media (example drive letter):

```cmd
bcdedit /export E:\BCD-backup
```

In Windows Recovery / installation media, open Command Prompt and identify the Windows and boot volumes with `diskpart` (`list volume`, `list disk`, `exit`). Drive letters in recovery can differ from Windows. On BIOS/MBR installations the store is often `C:\Boot\BCD` or `D:\Boot\BCD` on a separate system partition. On UEFI/GPT it is often `S:\EFI\Microsoft\Boot\BCD` on the EFI System Partition; assign a letter only if needed and only after identifying the correct volume. Do not guess a BCD path.

After identifying the correct store, inspect it first (example path only):

```cmd
bcdedit /store D:\Boot\BCD /enum
bcdedit /store D:\Boot\BCD /enum {default}
```

If `{default}` is confirmed to be the intended Windows loader entry, re-enable Test Mode:

```cmd
bcdedit /store D:\Boot\BCD /set {default} testsigning on
```

If `{default}` is not the intended entry, use the actual GUID shown by `/enum` for the Windows loader entry; do not invent a GUID. If the store is on the EFI System Partition, replace the example path with the verified path. Reboot and confirm the result. If BitLocker/device encryption is involved, have the recovery key available before changing BCD. Do not change Secure Boot or firmware settings blindly.

## Undoing `windows/INSTALL.bat` offline

F8 and *Last Known Good Configuration* is the first thing to try. From recovery, the same by hand (check the drive letter, and which `ControlSet00N` is `Current` in `Select`):

```cmd
reg load HKLM\offline C:\Windows\System32\config\SYSTEM
reg query HKLM\offline\Select
reg add HKLM\offline\ControlSet001\Services\ACPI /v ImagePath /t REG_EXPAND_SZ /d system32\drivers\ACPI.sys /f
reg unload HKLM\offline
```

`System32\drivers\acpi.sys` has to be a patched one, or the result is `0xA5`.

## Restoring a driver offline

Back up the working signed driver under a distinct name (for example `acpi.firmado.sys`) and keep the public certificate. From recovery, identify the actual Windows drive before copying; this is an example only:

```cmd
copy /y E:\acpi.firmado.sys C:\Windows\System32\drivers\acpi.sys
```

If restoring the original Microsoft file, remember that it may reintroduce `0xA5 (0x11,0x08)` on the same hardware. Do not overwrite a working driver without a backup. The tool itself never performs this copy.

## DriverStore and WinSxS

The active ACPI service normally points to `System32\drivers\acpi.sys`. You can inspect it from Windows:

```cmd
sc qc acpi
reg query HKLM\SYSTEM\CurrentControlSet\Services\ACPI /v ImagePath
dir /ad /b "%windir%\System32\DriverStore\FileRepository\acpi.inf*"
```

The service path is the key distinction: `DriverStore` is a package staging/reinstallation/repair source, not the active service path for this Windows 7 in-box driver if the service points to `System32\drivers`. There is no evidence that a separate DriverStore copy was required for the reported x64 boot; check the actual service path. It is therefore **not necessary to copy the patched file into DriverStore merely to make the current boot work** if the active path already loads the patched file. It may matter if Windows Setup, PnP, servicing, or a repair operation later restores an original copy. The project does not automate protected-store modifications.

Microsoft documents that staged DriverStore files should not be added, removed, or modified outside the staging process. A raw `.sys` is not a complete driver package; a valid INF/CAT and appropriate signing/staging process are separate concerns. Do not manually overwrite `DriverStore\FileRepository` or `WinSxS` blindly. `sfc /scannow` or servicing may restore an original file and reintroduce the bugcheck. If the patched file is repeatedly replaced, first identify which operation restores it and preserve evidence/backups; do not mass-replace every copy of `acpi.sys`.

## References

- [Microsoft: Enable loading of test-signed drivers](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/the-testsigning-boot-configuration-option)
- [Microsoft: BCDEdit /set](https://learn.microsoft.com/en-us/windows-hardware/drivers/devtest/bcdedit--set)
- [Microsoft: Driver Store](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/driver-store)
- [Microsoft: Catalog files and digital signatures](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/catalog-files)
- [Microsoft: How to install a test-signed driver for setup and boot](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/how-to-install-test-signed-driver-for-setup-and-boot)
