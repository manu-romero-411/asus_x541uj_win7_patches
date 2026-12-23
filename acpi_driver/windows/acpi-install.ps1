# acpi-install.ps1 - make Windows load the patched acpi.sys, next to the original
#
# The patched copy goes to System32\drivers\acpi-x541uj.sys and the ACPI service is
# told to load that file. acpi.sys itself is never written, so sfc or an update can
# do what they like with it. PowerShell 2.0, the one Windows 7 comes with, and
# ASCII on purpose. Windows 7 SP1 x64 only.

param(
    [ValidateSet('install', 'uninstall', 'status')]
    [string]$Action = 'status'
)

$ErrorActionPreference = 'Stop'

$Service  = 'HKLM:\SYSTEM\CurrentControlSet\Services\ACPI'
$Drivers  = "$env:SystemRoot\System32\drivers"
$Original = "$Drivers\acpi.sys"
$Ours     = "$Drivers\acpi-x541uj.sys"
$Here     = Split-Path -Parent $MyInvocation.MyCommand.Path

# The patched x64 build without its signature, as in acpi_patch.py.
$PatchOffset   = 0x3847C
$CodeSize      = 327168
$CheckSum      = 0x5626E
$PatchedSha256 = '87765bf6d392eab82bc71cdafd7ef360e420acd74fb7448bbb9ccd104b20f8f4'

# What the kernel has in memory right now, whatever the registry says.
Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class Loaded
{
    [DllImport("psapi.dll", SetLastError = true)]
    static extern bool EnumDeviceDrivers([Out] IntPtr[] bases, int size, out int needed);

    [DllImport("psapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern int GetDeviceDriverBaseNameW(IntPtr image, StringBuilder name, int size);

    public static string[] Names(string start)
    {
        IntPtr[] bases = new IntPtr[1024];
        List<string> found = new List<string>();
        int needed;

        if (EnumDeviceDrivers(bases, bases.Length * IntPtr.Size, out needed))
        {
            for (int i = 0; i < Math.Min(bases.Length, needed / IntPtr.Size); i++)
            {
                StringBuilder name = new StringBuilder(260);
                GetDeviceDriverBaseNameW(bases[i], name, name.Capacity);
                if (name.ToString().StartsWith(start, StringComparison.OrdinalIgnoreCase))
                {
                    found.Add(name.ToString());
                }
            }
        }
        return found.ToArray();
    }
}
'@

# 'patched' means the exact known build, with an intact signature of anybody.
function Get-FileState([string]$Path) {
    if (-not (Test-Path $Path)) { return 'missing' }
    $data = [IO.File]::ReadAllBytes($Path)
    if ($data.Length -lt $CodeSize) { return 'unknown' }
    if ($data[$PatchOffset] -eq 0x85) { return 'original' }

    $header = [BitConverter]::ToInt32($data, 0x3C) + 24
    [BitConverter]::GetBytes([int]$CheckSum).CopyTo($data, $header + 64)
    (New-Object byte[] 8).CopyTo($data, $header + 144)
    $sha = New-Object Security.Cryptography.SHA256Managed
    $hash = [BitConverter]::ToString($sha.ComputeHash($data, 0, $CodeSize)) -replace '-', ''
    if ($hash -ne $PatchedSha256) { return 'unknown' }

    $signature = Get-AuthenticodeSignature $Path
    if (-not $signature.SignerCertificate -or $signature.Status -eq 'HashMismatch') {
        return 'patched, but its signature is not valid'
    }
    return 'patched'
}

function Get-ImagePath {
    (Get-ItemProperty $Service).ImagePath
}

function Set-ImagePath([string]$File) {
    Set-ItemProperty $Service ImagePath "system32\drivers\$File" -Type ExpandString
}

function Show-Status {
    Write-Host "   acpi.sys          $(Get-FileState $Original)"
    Write-Host "   acpi-x541uj.sys   $(Get-FileState $Ours)"
    Write-Host "   next start loads  $(Get-ImagePath)"
    Write-Host "   loaded now        $([Loaded]::Names('acpi') -join ', ')"
}

function Install-Acpi {
    # A signed file in this folder wins; otherwise, the one that is already in use.
    $source = @("$Here\acpi-x64.sys", $Original, $Ours) |
        Where-Object { (Get-FileState $_) -eq 'patched' } | Select-Object -First 1
    if (-not $source) {
        Write-Host 'NOTHING DONE: there is no patched and signed acpi.sys.'
        Write-Host 'Make one with acpi_patch.py and leave it here as acpi-x64.sys.'
        Show-Status
        return
    }

    Write-Host "1) Copying $source"
    if ($source -ne $Ours) { Copy-Item $source $Ours -Force }
    if ((Get-FileState $Ours) -ne 'patched') { throw 'The copy is not good. Nothing else was done.' }

    Write-Host '2) Test mode'
    & bcdedit /set '{current}' testsigning on | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'bcdedit failed. The driver in use has not changed.' }

    Write-Host '3) ACPI service'
    Set-ImagePath 'acpi-x541uj.sys'

    Write-Host '4) Result'
    Show-Status
    Write-Host ''
    Write-Host '   RESTART, and run STATUS.bat: "loaded now" has to say acpi-x541uj.sys.'
    if ((Get-FileState $Original) -eq 'patched') {
        Write-Host '   If Windows does not start: F8, "Last Known Good Configuration".'
    } else {
        Write-Host '   CAREFUL: acpi.sys is not patched, so there is no way back with F8.'
    }
}

function Uninstall-Acpi {
    if ((Get-FileState $Original) -ne 'patched') {
        Write-Host 'NOTHING DONE: acpi.sys is not the patched one, and this laptop does not'
        Write-Host 'start with the original (blue screen 0xA5).'
        Show-Status
        return
    }
    Set-ImagePath 'ACPI.sys'
    Write-Host 'The next start loads acpi.sys again. acpi-x541uj.sys and test mode stay.'
    Show-Status
}

$user = New-Object Security.Principal.WindowsPrincipal(
    [Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $user.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host 'Run it as administrator (right click).'
    exit 1
}
if ([IntPtr]::Size -ne 8) {
    Write-Host 'Only for 64-bit Windows, from a 64-bit console.'
    exit 1
}

try {
    switch ($Action) {
        'install'   { Install-Acpi }
        'uninstall' { Uninstall-Acpi }
        'status'    { Show-Status }
    }
} catch {
    Write-Host "STOPPED: $($_.Exception.Message)"
    exit 1
}
