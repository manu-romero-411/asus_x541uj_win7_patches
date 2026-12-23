# elan1200.ps1 - instalar, quitar, configurar y diagnosticar el touchpad ELAN1200
#
# Lo llaman los .bat de esta carpeta. PowerShell 2.0, el que trae Windows 7, y
# sin acentos a proposito: esa version lee los .ps1 como ANSI.

param(
    [ValidateSet('instalar', 'quitar', 'configurar', 'estado')]
    [string]$Accion = 'estado',
    [string]$Variante = ''
)

$HardwareId  = 'PCI\VEN_8086&DEV_9D61&SUBSYS_18D01043'
$Servicio    = 'HKLM:\SYSTEM\CurrentControlSet\Services\elan1200'
$Certificado = 'ELAN1200 Test Signing'
$Aqui        = Split-Path -Parent $MyInvocation.MyCommand.Path

# Lo mismo que hace el Administrador de dispositivos con "Usar disco" y con
# "Desinstalar", y a diferencia de pnputil dice por que falla.
Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;

public static class Pnp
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
}
'@

function Get-Controladora {
    Get-WmiObject Win32_PnPEntity | Where-Object { $_.DeviceID -like 'PCI\VEN_8086&DEV_9D61*' }
}

# Los paquetes instalados se llaman oemNN.inf; solo su contenido dice cual es.
function Remove-Paquete([string]$Patron) {
    Get-ChildItem "$env:SystemRoot\INF\oem*.inf" |
        Where-Object { Select-String -Path $_.FullName -Pattern $Patron -Quiet } |
        ForEach-Object {
            Write-Host "   quitando el paquete $($_.Name)"
            & pnputil -f -d $_.Name | Out-Null
        }
}

# Hasta la v66: un servicio suelto, una tarea que lo arrancaba y un segundo
# driver (elanown) que nunca llego a instalarse pero dejo su paquete en el
# almacen. Los ajustes, en Parameters, se conservan.
function Remove-VersionAntigua {
    & schtasks /delete /f /tn ELAN1200 2>&1 | Out-Null
    if ((Get-ItemProperty $Servicio -ErrorAction SilentlyContinue).LegacyMode) {
        & sc.exe stop elan1200 | Out-Null
        Remove-ItemProperty $Servicio LegacyMode
    }
    Remove-Paquete 'elanown\.sys|elan1200\.sys'
    & sc.exe delete elanown | Out-Null
    Remove-Item "$env:SystemRoot\System32\drivers\elanown.sys" -ErrorAction SilentlyContinue
}

function Show-Estado {
    $dispositivo = Get-Controladora
    if (-not $dispositivo) {
        Write-Host '   8086:9D61 no aparece: esto no es el X541UJ, o la BIOS lo tiene apagado.'
        return
    }
    $codigo = $dispositivo.ConfigManagerErrorCode
    $texto = switch ($codigo) {
        0       { 'funciona' }
        10      { 'el driver arranco y fallo: instala la version diag y mira el log' }
        12      { 'Windows no encuentra recursos para el dispositivo' }
        14      { 'hay que reiniciar' }
        28      { 'sin driver' }
        39      { 'el .sys no se puede cargar' }
        52      { 'firma no aceptada: falta reiniciar con el modo de prueba' }
        default { 'mira ese codigo en el Administrador de dispositivos' }
    }
    Write-Host "   $($dispositivo.Name)"
    Write-Host "   servicio: $($dispositivo.Service)   codigo: $codigo ($texto)"
}

function Install-Touchpad {
    $carpeta = if ($Variante -eq 'diag') { Join-Path $Aqui 'diag' } else { $Aqui }
    $enPruebas = (& bcdedit /enum '{current}' | Out-String) -match 'testsigning\s+(Yes|S)'

    Write-Host '1) Certificado y modo de prueba'
    & certutil -addstore -f Root "$Aqui\elan1200.cer" | Out-Null
    & certutil -addstore -f TrustedPublisher "$Aqui\elan1200.cer" | Out-Null
    & bcdedit /set testsigning on | Out-Null

    Write-Host '2) Restos de versiones anteriores'
    Remove-VersionAntigua

    Write-Host '3) Driver (si Windows avisa del editor, instala de todos modos)'
    try {
        $reiniciar = [Pnp]::Install($HardwareId, "$carpeta\elan1200.inf")
    } catch {
        Write-Host "   NO SE HA INSTALADO: $($_.Exception.InnerException.Message)"
        Write-Host '   El detalle queda al final de C:\Windows\INF\setupapi.dev.log'
        return
    }

    Write-Host '4) Resultado'
    Show-Estado
    if ($reiniciar -or -not $enPruebas) {
        Write-Host ''
        Write-Host '   REINICIA para terminar.'
    }
}

function Uninstall-Touchpad {
    $dispositivo = Get-Controladora
    if ($dispositivo -and $dispositivo.Service -eq 'elan1200') {
        [void][Pnp]::Uninstall($dispositivo.DeviceID)
    }
    Remove-VersionAntigua
    & sc.exe delete elan1200 | Out-Null
    Remove-Item "$env:SystemRoot\System32\drivers\elan1200.sys" -ErrorAction SilentlyContinue
    & certutil -delstore Root $Certificado | Out-Null
    & certutil -delstore TrustedPublisher $Certificado | Out-Null

    Write-Host 'Quitado. El modo de prueba sigue activo, por si lo usa otro driver:'
    Write-Host '    bcdedit /set testsigning off'
}

# nombre, valor de fabrica, minimo, maximo, que es. Igual que settings.c.
$Ajustes = @(
    ('Sensitivity',    65,   5,  400, 'Velocidad del puntero (%)'),
    ('NaturalScroll',   1,   0,    1, 'Desplazamiento natural'),
    ('Smooth',         40,   0,   90, 'Suavizado del puntero (%)'),
    ('MaxStep',       400,  20, 4000, 'Tope de movimiento por informe'),
    ('ButtonSlop',     60,   0,  600, 'Boton fisico: deriva ignorada'),
    ('PalmSize',      110,   0,  300, 'Palma: tamano (0 = apagado)'),
    ('PalmHoldMs',   1200,   0, 5000, 'Palma: cuanto dura (ms)'),
    ('PalmBreak',     300,  40, 2000, 'Palma: movimiento que la cancela'),
    ('TopGuard',       15,   0,   60, 'Banda superior ignorada (%)'),
    ('RightZone',      50,  40,  100, 'Boton derecho: desde que ancho (%)'),
    ('ButtonBand',     85,  50,  100, 'Botones: desde que altura (%)'),
    ('TapHoldMs',     150,   0,  400, 'Toque: espera antes del clic (ms)'),
    ('TapMinMs',       45,   0,  200, 'Toque: duracion minima (ms)'),
    ('TapMaxMs',      320,  60, 1000, 'Toque: duracion maxima (ms)'),
    ('TapMaxMove',     55,   5,  300, 'Toque: movimiento permitido'),
    ('DoubleTapMs',   600, 100, 1500, 'Doble toque: tiempo (ms)'),
    ('DoubleTapArea', 300,  20, 2000, 'Doble toque: distancia'),
    ('DragWindowMs',  450, 100, 1500, 'Arrastre: tiempo para agarrar (ms)'),
    ('DragStartMove', 110,  10,  600, 'Arrastre: distancia para agarrar'),
    ('Inertia',         1,   0,    1, 'Inercia del scroll'),
    ('PairSpread',     50,   5,  100, 'Dos dedos: separacion maxima (%)')
)

function Edit-Ajustes {
    $clave = "$Servicio\Parameters"
    if (-not (Test-Path $clave)) { [void](New-Item $clave -Force) }
    while ($true) {
        Clear-Host
        Write-Host 'Se aplican solos en dos segundos. 31 unidades son un milimetro.'
        Write-Host ''
        $guardados = Get-ItemProperty $clave -ErrorAction SilentlyContinue
        for ($i = 0; $i -lt $Ajustes.Count; $i++) {
            $nombre, $defecto, $minimo, $maximo, $que = $Ajustes[$i]
            $valor = $guardados.$nombre
            if ($valor -eq $null) { $valor = $defecto }
            '{0,3}) {1,-38}{2,6}   ({3}-{4}, de fabrica {5})' -f
                ($i + 1), $que, $valor, $minimo, $maximo, $defecto | Write-Host
        }
        Write-Host ''
        $opcion = Read-Host 'Numero, "fabrica" para restaurar todo, o Intro para salir'
        if ($opcion -eq '') { return }
        if ($opcion -eq 'fabrica') {
            foreach ($ajuste in $Ajustes) {
                Set-ItemProperty $clave $ajuste[0] $ajuste[1] -Type DWord
            }
            continue
        }
        if ($opcion -notmatch '^\d+$' -or [int]$opcion -lt 1 -or [int]$opcion -gt $Ajustes.Count) {
            continue
        }
        $nombre, $defecto, $minimo, $maximo, $que = $Ajustes[[int]$opcion - 1]
        $valor = Read-Host "$que ($minimo-$maximo)"
        if ($valor -match '^\d+$' -and [int]$valor -ge $minimo -and [int]$valor -le $maximo) {
            Set-ItemProperty $clave $nombre ([int]$valor) -Type DWord
        }
    }
}

$usuario = New-Object Security.Principal.WindowsPrincipal(
    [Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $usuario.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host 'Ejecutalo como administrador (boton derecho).'
    exit 1
}

switch ($Accion) {
    'instalar'   { Install-Touchpad }
    'quitar'     { Uninstall-Touchpad }
    'configurar' { Edit-Ajustes }
    'estado'     { Show-Estado }
}
