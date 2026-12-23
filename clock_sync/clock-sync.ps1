# clock-sync.ps1 - set the clock from the Internet as soon as there is a network
#
# For a PC without a CMOS battery: every time it is unplugged it wakes up years in
# the past. PowerShell 2.0, the one Windows 7 comes with, and ASCII on purpose.
#
# It does not use the Windows Time service, which by default refuses to correct
# more than 15 hours and is better left off with the hardware clock in UTC.

param(
    [ValidateSet('sync', 'install', 'uninstall')]
    [string]$Action = 'sync'
)

$Servers = 'pool.ntp.org', 'time.cloudflare.com', 'time.windows.com'
$Task    = 'Clock sync'
$Folder  = "$env:ProgramFiles\clock-sync"
$Target  = "$Folder\clock-sync.ps1"
$Log     = "$Folder\last-sync.txt"

$Source = @'
using System;
using System.ComponentModel;
using System.Diagnostics;
using System.Net;
using System.Net.Sockets;
using System.Runtime.InteropServices;

public static class Clock
{
    [StructLayout(LayoutKind.Sequential)]
    struct SystemTime
    {
        public ushort Year, Month, DayOfWeek, Day, Hour, Minute, Second, Milliseconds;
    }

    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool SetSystemTime(ref SystemTime time);

    // SNTP (RFC 4330): the time of the server, in UTC, plus half the round trip.
    public static DateTime Ask(string server)
    {
        byte[] request = new byte[48];
        byte[] mark = Guid.NewGuid().ToByteArray();
        byte[] reply;
        Stopwatch trip;

        request[0] = 0x1B;                          // version 3, client
        Array.Copy(mark, 0, request, 40, 8);        // comes back in the reply

        using (UdpClient client = new UdpClient(server, 123))
        {
            IPEndPoint from = null;
            client.Client.ReceiveTimeout = 3000;
            trip = Stopwatch.StartNew();
            client.Send(request, request.Length);
            reply = client.Receive(ref from);
            trip.Stop();
        }

        bool ours = reply.Length >= 48;
        for (int i = 0; ours && i < 8; i++) { ours = reply[24 + i] == mark[i]; }
        if (!ours || (reply[0] & 7) != 4 || reply[0] >> 6 == 3 || reply[1] == 0 || reply[1] > 15)
        {
            throw new InvalidOperationException("not a usable NTP reply");
        }

        double seconds = Read(reply, 40) + Read(reply, 44) / 4294967296.0;
        if (reply[40] < 0x80) { seconds += 4294967296.0; }      // from February 2036 on

        return new DateTime(1900, 1, 1, 0, 0, 0, DateTimeKind.Utc)
            .AddSeconds(seconds).AddMilliseconds(trip.Elapsed.TotalMilliseconds / 2);
    }

    static uint Read(byte[] data, int at)
    {
        return (uint)(data[at] << 24 | data[at + 1] << 16 | data[at + 2] << 8 | data[at + 3]);
    }

    public static void Set(DateTime utc)
    {
        SystemTime time = new SystemTime();
        time.Year = (ushort)utc.Year;
        time.Month = (ushort)utc.Month;
        time.Day = (ushort)utc.Day;
        time.Hour = (ushort)utc.Hour;
        time.Minute = (ushort)utc.Minute;
        time.Second = (ushort)utc.Second;
        time.Milliseconds = (ushort)utc.Millisecond;
        if (!SetSystemTime(ref time)) { throw new Win32Exception(Marshal.GetLastWin32Error()); }
    }
}
'@

# After a jump of years some tray icons are not drawn right until Explorer starts
# again. Windows does that by itself, unless the exit code is 1: that is how
# taskkill ends a process, and why it is not used here.
function Restart-Shell {
    Stop-Process -Name explorer -Force -ErrorAction SilentlyContinue
}

# "Connected" is announced a little before names resolve, so it insists for a minute.
function Sync-Clock {
    Add-Type -TypeDefinition $Source
    foreach ($attempt in 1..6) {
        foreach ($server in $Servers) {
            try {
                $time = [Clock]::Ask($server)
                $before = [DateTime]::UtcNow
                [Clock]::Set($time)
                if ([Math]::Abs(($time - $before).TotalDays) -gt 1) { Restart-Shell }
                return '{0:u}  set from {1}, it was {2:u}' -f $time, $server, $before
            } catch {
                $problem = "$server`: $($_.Exception.Message)"
            }
        }
        Start-Sleep -Seconds 10
    }
    return "not set. $problem"
}

# No StartBoundary in the triggers: a task that starts today would not run on a PC
# that believes it is 2019, which is exactly when it is needed.
$TaskXml = @"
<?xml version="1.0" encoding="UTF-16"?>
<Task version="1.2" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
  <RegistrationInfo>
    <Description>Sets the clock from the Internet when a network connects.</Description>
  </RegistrationInfo>
  <Triggers>
    <BootTrigger />
    <EventTrigger>
      <Subscription>&lt;QueryList&gt;&lt;Query Id="0" Path="Microsoft-Windows-NetworkProfile/Operational"&gt;&lt;Select Path="Microsoft-Windows-NetworkProfile/Operational"&gt;*[System[EventID=10000]]&lt;/Select&gt;&lt;/Query&gt;&lt;/QueryList&gt;</Subscription>
    </EventTrigger>
  </Triggers>
  <Principals>
    <Principal id="System">
      <UserId>S-1-5-18</UserId>
      <RunLevel>HighestAvailable</RunLevel>
    </Principal>
  </Principals>
  <Settings>
    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>
    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>
    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>
    <ExecutionTimeLimit>PT10M</ExecutionTimeLimit>
  </Settings>
  <Actions Context="System">
    <Exec>
      <Command>powershell.exe</Command>
      <Arguments>-NoProfile -ExecutionPolicy Bypass -File "$Target"</Arguments>
    </Exec>
  </Actions>
</Task>
"@

# In Program Files because it runs as SYSTEM: nobody else may be able to edit it.
function Install-Sync([string]$From) {
    [void](New-Item $Folder -ItemType Directory -Force)
    Copy-Item $From $Target -Force
    $file = "$Folder\task.xml"
    Set-Content $file $TaskXml -Encoding Unicode
    & schtasks /create /f /tn $Task /xml $file
    Remove-Item $file
    Sync-Clock
}

function Uninstall-Sync {
    & schtasks /delete /f /tn $Task
    Remove-Item $Folder -Recurse -Force
}

$user = New-Object Security.Principal.WindowsPrincipal(
    [Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $user.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host 'Run it as administrator (right click).'
    exit 1
}

switch ($Action) {
    'sync'      { Sync-Clock | Set-Content $Log }
    'install'   { Install-Sync $MyInvocation.MyCommand.Path }
    'uninstall' { Uninstall-Sync }
}
