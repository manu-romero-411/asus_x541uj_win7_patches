# elan1200.ps1 - install, remove, configure and diagnose the ELAN1200 touchpad
#
# Called by the .bat files of this folder. PowerShell 2.0, the one Windows 7
# comes with, and ASCII on purpose: that version reads .ps1 files as ANSI.

param(
    [ValidateSet('install', 'remove', 'configure', 'status')]
    [string]$Action = 'status',
    [string]$Variant = ''
)

$HardwareId  = 'PCI\VEN_8086&DEV_9D61&SUBSYS_18D01043'
$Service     = 'HKLM:\SYSTEM\CurrentControlSet\Services\elan1200'
$Certificate = 'ELAN1200 Test Signing'
$Here        = Split-Path -Parent $MyInvocation.MyCommand.Path

# The first two are what Device Manager does for "Have Disk" and "Uninstall", and
# unlike pnputil they say why they fail. The last one is the "Enhance pointer
# precision" box of the mouse settings.
Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;

public static class Native
{
    [StructLayout(LayoutKind.Sequential)]
    struct DevInfo { public int Size; public Guid Class; public int Instance; public IntPtr Reserved; }

    [DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool UpdateDriverForPlugAndPlayDevicesW(
        IntPtr parent, string hardwareId, string inf, int flags, out bool reboot);

    [DllImport("newdev.dll", SetLastError = true)]
    static extern bool DiUninstallDevice(
        IntPtr parent, IntPtr set, ref DevInfo device, int flags, out bool reboot);

    [DllImport("setupapi.dll", SetLastError = true)]
    static extern IntPtr SetupDiCreateDeviceInfoList(IntPtr classGuid, IntPtr parent);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool SetupDiOpenDeviceInfoW(
        IntPtr set, string instanceId, IntPtr parent, int flags, ref DevInfo device);

    [DllImport("user32.dll", SetLastError = true)]
    static extern bool SystemParametersInfoW(int action, int size, int[] value, int flags);

    static void Check(bool ok)
    {
        if (!ok) { throw new Win32Exception(Marshal.GetLastWin32Error()); }
    }

    public static bool Install(string hardwareId, string inf)
    {
        bool reboot;
        Check(UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, hardwareId, inf, 1, out reboot));
        return reboot;
    }

    public static bool Uninstall(string instanceId)
    {
        bool reboot;
        DevInfo device = new DevInfo();
        device.Size = Marshal.SizeOf(typeof(DevInfo));
        IntPtr set = SetupDiCreateDeviceInfoList(IntPtr.Zero, IntPtr.Zero);
        Check(SetupDiOpenDeviceInfoW(set, instanceId, IntPtr.Zero, 0, ref device));
        Check(DiUninstallDevice(IntPtr.Zero, set, ref device, 0, out reboot));
        return reboot;
    }

    public static void DisablePointerAcceleration()
    {
        Check(SystemParametersInfoW(4, 0, new int[3], 3));
    }
}
'@

function Get-Controller {
    Get-WmiObject Win32_PnPEntity | Where-Object { $_.DeviceID -like 'PCI\VEN_8086&DEV_9D61*' }
}

# Installed packages are called oemNN.inf; only their contents tell which is which.
function Remove-Package([string]$Pattern) {
    Get-ChildItem "$env:SystemRoot\INF\oem*.inf" |
        Where-Object { Select-String -Path $_.FullName -Pattern $Pattern -Quiet } |
        ForEach-Object {
            Write-Host "   removing package $($_.Name)"
            & pnputil -f -d $_.Name | Out-Null
        }
}

# Up to v66: a loose service, a task that started it and a second driver
# (elanown) that never got installed but left its package in the store. The
# settings, in Parameters, are kept.
function Remove-OldVersion {
    & schtasks /delete /f /tn ELAN1200 2>&1 | Out-Null
    if ((Get-ItemProperty $Service -ErrorAction SilentlyContinue).LegacyMode) {
        & sc.exe stop elan1200 | Out-Null
        Remove-ItemProperty $Service LegacyMode
    }
    Remove-Package 'elanown\.sys|elan1200\.sys'
    & sc.exe delete elanown | Out-Null
    Remove-Item "$env:SystemRoot\System32\drivers\elanown.sys" -ErrorAction SilentlyContinue
}

function Show-Status {
    $device = Get-Controller
    if (-not $device) {
        Write-Host '   8086:9D61 is not there: this is not an X541UJ, or the BIOS has it off.'
        return
    }
    $code = $device.ConfigManagerErrorCode
    $meaning = switch ($code) {
        0       { 'working' }
        10      { 'the driver started and failed: install the diag build and read its log' }
        12      { 'Windows finds no resources for the device' }
        14      { 'restart needed' }
        28      { 'no driver' }
        39      { 'the .sys cannot be loaded' }
        52      { 'signature not accepted: restart to enter test mode' }
        default { 'look that code up in Device Manager' }
    }
    Write-Host "   $($device.Name)"
    Write-Host "   service: $($device.Service)   code: $code ($meaning)"
}

function Install-Touchpad {
    $folder = if ($Variant -eq 'diag') { Join-Path $Here 'diag' } else { $Here }
    # bcdedit answers in the language of Windows: Yes, Si...
    $testMode = (& bcdedit /enum '{current}' | Out-String) -match 'testsigning\s+(Yes|S)'
    $update = (Get-Controller).Service -eq 'elan1200'

    Write-Host '1) Certificate and test mode'
    & certutil -addstore -f Root "$Here\elan1200.cer" | Out-Null
    & certutil -addstore -f TrustedPublisher "$Here\elan1200.cer" | Out-Null
    & bcdedit /set testsigning on | Out-Null

    Write-Host '2) Leftovers of previous versions'
    Remove-OldVersion

    Write-Host '3) Driver (Windows warns about the publisher twice: install anyway)'
    # First, so that it is already in the store when the driver starts and the
    # ACPI node of the pad shows up. It only gives that node a name.
    & pnputil -i -a "$Here\elan1200-pad.inf" | Out-Null
    try {
        $restart = [Native]::Install($HardwareId, "$folder\elan1200.inf")
    } catch {
        Write-Host "   NOT INSTALLED: $($_.Exception.InnerException.Message)"
        Write-Host '   The details are at the end of C:\Windows\INF\setupapi.dev.log'
        return
    }

    # The driver is tuned without it. Only the first time, so that an update
    # respects whoever turned it back on.
    if (-not $update) {
        Write-Host '4) Turning off "Enhance pointer precision", for every mouse of this user'
        [Native]::DisablePointerAcceleration()
    }

    Write-Host 'Result'
    Show-Status
    if ($restart -or -not $testMode) {
        Write-Host ''
        Write-Host '   RESTART to finish.'
    }
}

function Uninstall-Touchpad {
    $device = Get-Controller
    if ($device -and $device.Service -eq 'elan1200') {
        [void][Native]::Uninstall($device.DeviceID)
    }
    Remove-OldVersion
    & sc.exe delete elan1200 | Out-Null
    Remove-Item "$env:SystemRoot\System32\drivers\elan1200.sys" -ErrorAction SilentlyContinue
    & certutil -delstore Root $Certificate | Out-Null
    & certutil -delstore TrustedPublisher $Certificate | Out-Null

    Write-Host 'Removed. Test mode is still on, in case another driver needs it:'
    Write-Host '    bcdedit /set testsigning off'
}

# name, default, minimum, maximum, what it is. Same as settings.c.
$Settings = @(
    ('Sensitivity',    50,   5,  400, 'Pointer speed (%)'),
    ('NaturalScroll',   1,   0,    1, 'Natural scrolling'),
    ('Smooth',         10,   0,   90, 'Pointer smoothing (%)'),
    ('MaxStep',       400,  20, 4000, 'Largest movement per report'),
    ('ButtonSlop',     60,   0,  600, 'Physical button: drift ignored'),
    ('PalmSize',      110,   0,  300, 'Palm: size (0 = off)'),
    ('PalmHoldMs',   1200,   0, 5000, 'Palm: how long it lasts (ms)'),
    ('PalmBreak',     300,  40, 2000, 'Palm: movement that cancels it'),
    ('TopGuard',       15,   0,   60, 'Top band ignored (%)'),
    ('RightZone',      50,  40,  100, 'Right button: starts at width (%)'),
    ('ButtonBand',     85,  50,  100, 'Buttons: start at height (%)'),
    ('TapHoldMs',     150,   0,  400, 'Tap: wait before the click (ms)'),
    ('TapMinMs',       45,   0,  200, 'Tap: shortest (ms)'),
    ('TapMaxMs',      320,  60, 1000, 'Tap: longest (ms)'),
    ('TapMaxMove',     55,   5,  300, 'Tap: movement allowed'),
    ('DoubleTapMs',   250, 100, 1500, 'Drag: second touch within (ms)'),
    ('DoubleTapArea', 155,  20, 2000, 'Drag: second touch this close'),
    ('DragWindowMs',  450, 100, 1500, 'Drag: hold still to grab (ms)'),
    ('DragStartMove', 110,  10,  600, 'Drag: or move this far'),
    ('Inertia',         1,   0,    1, 'Scroll inertia'),
    ('PairSpread',     50,   5,  100, 'Two fingers: largest gap (%)')
)

function Edit-Settings {
    $key = "$Service\Parameters"
    if (-not (Test-Path $key)) { [void](New-Item $key -Force) }
    while ($true) {
        Clear-Host
        Write-Host 'Changes apply by themselves in two seconds. 31 units are a millimetre.'
        Write-Host ''
        $saved = Get-ItemProperty $key -ErrorAction SilentlyContinue
        for ($i = 0; $i -lt $Settings.Count; $i++) {
            $name, $default, $minimum, $maximum, $what = $Settings[$i]
            $value = $saved.$name
            if ($value -eq $null) { $value = $default }
            '{0,3}) {1,-38}{2,6}   ({3}-{4}, default {5})' -f
                ($i + 1), $what, $value, $minimum, $maximum, $default | Write-Host
        }
        Write-Host ''
        $choice = Read-Host 'Number, "defaults" to restore everything, or Enter to leave'
        if ($choice -eq '') { return }
        if ($choice -eq 'defaults') {
            foreach ($setting in $Settings) {
                Set-ItemProperty $key $setting[0] $setting[1] -Type DWord
            }
            continue
        }
        if ($choice -notmatch '^\d+$' -or [int]$choice -lt 1 -or [int]$choice -gt $Settings.Count) {
            continue
        }
        $name, $default, $minimum, $maximum, $what = $Settings[[int]$choice - 1]
        $value = Read-Host "$what ($minimum-$maximum)"
        if ($value -match '^\d+$' -and [int]$value -ge $minimum -and [int]$value -le $maximum) {
            Set-ItemProperty $key $name ([int]$value) -Type DWord
        }
    }
}

$user = New-Object Security.Principal.WindowsPrincipal(
    [Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $user.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host 'Run it as administrator (right click).'
    exit 1
}

switch ($Action) {
    'install'   { Install-Touchpad }
    'remove'    { Uninstall-Touchpad }
    'configure' { Edit-Settings }
    'status'    { Show-Status }
}
