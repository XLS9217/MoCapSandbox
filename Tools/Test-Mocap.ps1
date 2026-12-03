# Assets uses the open editor; the runtime checks use an offscreen DebugGame build.
[CmdletBinding()]
param(
    [ValidateSet('Assets', 'Controls', 'LiveLink', 'LiveLinkBus', 'Grounding')][string]$Check = 'Assets',
    [ValidateSet('Manny', 'MetaHuman')][string]$Body = 'Manny',
    [ValidateSet('DebugGame', 'Development')][string]$Configuration = 'DebugGame',
    [string]$Clip = 'Saved/TestClips/squat_test1.avi',
    [switch]$ExpectFlight
)

$ErrorActionPreference = 'Stop'
$projectDir = (Get-Item (Join-Path $PSScriptRoot '..')).FullName
$projectFile = Join-Path $projectDir 'MoCapSandbox.uproject'
$runId = [guid]::NewGuid().ToString('N')
$runDir = Join-Path $projectDir "Saved\Tests\Quiet\$runId"
$null = New-Item -ItemType Directory -Path $runDir -Force
$log = Join-Path $runDir 'client.log'

function Start-QuietClient($program, [string[]]$parameters, $startup) {
    $created = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{
        CommandLine = ('"' + $program + '" ' + ($parameters -join ' ')); CurrentDirectory=$projectDir; ProcessStartupInformation=$startup
    }
    if ($created.ReturnValue -ne 0) { throw "Quiet launch failed with WMI status $($created.ReturnValue)." }
    $process = Get-Process -Id $created.ProcessId -ErrorAction Stop
    $null = $process.Handle
    return $process
}

function Confirm-AutomationReport($folder, $testName) {
    $report = Get-Content (Join-Path $folder 'index.json') -Raw | ConvertFrom-Json
    $successful = @($report.tests | Where-Object { $_.fullTestPath -eq $testName -and $_.state -eq 'Success' })
    if ($successful.Count -ne 1) { throw "Test did not pass: $testName. See $folder" }
}

function Invoke-LiveLinkBusCheck($program, $startup) {
    $clip = Join-Path $projectDir 'Saved/TestClips/squat_test1.avi'
    if (!(Test-Path -LiteralPath $clip -PathType Leaf)) { throw "Missing Live Link test clip at $clip" }
    # Reserve both peer ports and a private discovery port simultaneously so they are distinct.
    $reservations = @()
    try {
        foreach ($i in 1..3) {
            $endpoint = [Net.IPEndPoint]::new([Net.IPAddress]::Loopback, 0)
            $reservations += [Net.Sockets.UdpClient]::new($endpoint)
        }
        $ports = @($reservations | ForEach-Object { $_.Client.LocalEndPoint.Port })
    } finally {
        foreach ($socket in $reservations) { $socket.Dispose() }
    }
    $common = @(('"' + $projectFile + '"'), '/Game/Studio/Lvl_Studio', '-game', '-RenderOffscreen', '-Multiprocess', '-DisablePython',
        '-unattended', '-nosound', '-nosplash', '-NoCrashDialog', '-SaveToUserDir', '-ddc=InstalledNoZenLocalFallback',
        '-DDC-ForceMemoryCache', '-MocapPreview', '-Messaging', '-UDPMESSAGING_TRANSPORT_ENABLE=1', '-UDPMESSAGING_SHARE_KNOWN_NODES=0',
        "-UDPMESSAGING_TRANSPORT_MULTICAST=239.255.42.21:$($ports[2])", ('-MocapBusProbeDir="' + $runDir + '"'),
        '-TestExit="Automation Test Queue Empty"')
    if ($Body -eq 'MetaHuman') { $common += @('-EnablePlugins=MetaHumanCharacter','-MocapMesh=metahuman') }
    $jobs = @{}
    try {
        foreach ($role in @('Sender', 'Receiver')) {
            $folder = Join-Path $runDir $role
            $null = New-Item -ItemType Directory -Path $folder
            $test = "MoCapSandbox.Camera.LiveLinkBus$role"
            $parameters = $common + @(('-ReportExportPath="' + $folder + '"'), ('-UserDir="' + (Join-Path $folder 'User') + '"'),
                ('-abslog="' + (Join-Path $folder 'client.log') + '"'), ('-ExecCmds="Automation RunTests ' + $test + '"'),
                "-SessionId=$([guid]::NewGuid())")
            if ($role -eq 'Sender') {
                $parameters += @('-d3d12', '-MocapInput=video:Saved/TestClips/squat_test1.avi',
                    "-UDPMESSAGING_TRANSPORT_UNICAST=127.0.0.1:$($ports[0])", "-UDPMESSAGING_TRANSPORT_STATIC=127.0.0.1:$($ports[1])")
            } else {
                $parameters += @('-nullrhi', '-MocapInput=subject:CameraBody',
                    "-UDPMESSAGING_TRANSPORT_UNICAST=127.0.0.1:$($ports[1])", "-UDPMESSAGING_TRANSPORT_STATIC=127.0.0.1:$($ports[0])")
            }
            $jobs[$role] = Start-QuietClient $program $parameters $startup
            if ($role -eq 'Sender') {
                $ready = Join-Path $runDir 'sender.ready'
                $clock = [Diagnostics.Stopwatch]::StartNew()
                while (!(Test-Path -LiteralPath $ready -PathType Leaf)) {
                    if ($jobs.Sender.HasExited) { throw "Live Link sender exited before producing animation. See $folder" }
                    if ($clock.Elapsed.TotalSeconds -ge 150) { throw "Live Link sender readiness timed out. See $folder" }
                    Start-Sleep -Milliseconds 250
                }
            }
        }
        $clock = [Diagnostics.Stopwatch]::StartNew()
        $pending = @('Sender', 'Receiver')
        while ($pending.Count -gt 0) {
            foreach ($role in @($pending)) {
                if ($jobs[$role].HasExited) {
                    $folder = Join-Path $runDir $role
                    if ($null -ne $jobs[$role].ExitCode -and $jobs[$role].ExitCode -ne 0) {
                        throw "Live Link $role exited with status $($jobs[$role].ExitCode). See $folder"
                    }
                    Confirm-AutomationReport $folder "MoCapSandbox.Camera.LiveLinkBus$role"
                    $pending = @($pending | Where-Object { $_ -ne $role })
                }
            }
            if ($pending.Count -gt 0) {
                if ($clock.Elapsed.TotalSeconds -ge 190) { throw "Live Link bus test timed out. See $runDir" }
                Start-Sleep -Milliseconds 250
            }
        }
        $acknowledgement = Get-Content -LiteralPath (Join-Path $runDir 'receiver.done') -Raw
        if ($acknowledgement.Trim() -ne 'ok') { throw "Receiver did not acknowledge Live Link motion. See $runDir" }
        "PASS: native camera body motion crossed the Live Link Message Bus between two Unreal processes. Results: $runDir"
    } finally {
        foreach ($process in $jobs.Values) {
            try {
                if (!$process.HasExited) { $process.Kill(); $null = $process.WaitForExit(5000) }
            } finally { $process.Dispose() }
        }
    }
}

if ($Check -eq 'Assets') {
    $editors = @(Get-CimInstance Win32_Process -Filter "Name LIKE 'UnrealEditor%.exe'" | Where-Object {
        $_.Name -in @('UnrealEditor.exe', 'UnrealEditor-Win64-DebugGame.exe') -and
        $_.CommandLine -and $_.CommandLine.Replace('/', '\').IndexOf($projectFile, [StringComparison]::OrdinalIgnoreCase) -ge 0 -and
        $_.CommandLine -notmatch '(?i)(?:^|\s)-(?:game|RenderOffscreen|unattended)(?:\s|$)'
    })
    if ($editors.Count -ne 1) { throw "Expected one open MoCapSandbox editor, found $($editors.Count)." }
    $editor = $editors[0]
    $editorPid = $editor.ProcessId
    # Epic records FApp::GetInstanceId() in the matching CrashReportClient monitor.
    $monitor = Get-CimInstance Win32_Process -Filter "Name LIKE 'CrashReportClient%'" | Where-Object {
        $_.CommandLine -match "(?i)-MONITOR=$editorPid(?:\s|$)"
    } | Select-Object -First 1
    $instance = [regex]::Match([string]$monitor.CommandLine, '(?i)-ProcessGroupId=([a-f0-9]{32})').Groups[1].Value
    if (!$instance) {
        $analytics = Join-Path $env:LOCALAPPDATA 'UnrealEngine\Common\Analytics'
        $marker = Get-ChildItem -LiteralPath $analytics -Filter "*_${editorPid}_${editorPid}_0_Editor" -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
        $instance = [regex]::Match([string]$marker.Name, '(?i)^([a-f0-9]{32})_').Groups[1].Value
    }
    if (!$instance) { throw "Could not identify the Unreal session for editor PID $editorPid." }
    $instance = ([guid]::Parse($instance)).ToString('D')
    $exe = Join-Path (Split-Path $editor.ExecutablePath) 'UnrealFrontend.exe'
    $reply = Join-Path $runDir 'assets.txt'
    $command = "mocap.CheckAssets $runId"
    $arguments = @('-RUN=CONSOLE', '-Messaging', '-UDPMESSAGING_TRANSPORT_UNICAST=127.0.0.1:0',
        "-InstanceId=$instance", '-Timeout=40', ('-Command="' + $command + '"'))
} else {
    $version = (Get-Content $projectFile -Raw | ConvertFrom-Json).EngineAssociation
    $manifest = Join-Path $env:ProgramData 'Epic\UnrealEngineLauncher\LauncherInstalled.dat'
    $install = (Get-Content $manifest -Raw | ConvertFrom-Json).InstallationList | Where-Object AppName -eq "UE_$version" | Select-Object -First 1
    if (!$install) { throw "Could not find Unreal Engine $version in the Epic Launcher manifest." }
    $binary = if ($Configuration -eq 'Development') { 'UnrealEditor-Cmd.exe' } else { 'UnrealEditor-Win64-DebugGame-Cmd.exe' }
    $exe = Join-Path $install.InstallLocation "Engine\Binaries\Win64\$binary"
    $map = '/Game/Studio/Lvl_Studio'
    $arguments = @(('"' + $projectFile + '"'), $map, '-game', '-RenderOffscreen',
        '-SaveToUserDir', ('-UserDir="' + (Join-Path $runDir 'User') + '"'), '-ddc=InstalledNoZenLocalFallback', '-DDC-ForceMemoryCache',
        ('-ReportExportPath="' + $runDir + '"'), '-TestExit="Automation Test Queue Empty"')
    if ($Check -in @('LiveLink', 'Grounding')) {
        $clipFile = if ([IO.Path]::IsPathRooted($Clip)) { $Clip } else { Join-Path $projectDir $Clip }
        if (!(Test-Path -LiteralPath $clipFile -PathType Leaf)) { throw "Missing test clip at $clipFile" }
        $expected = if ($Check -eq 'Grounding') { 'MoCapSandbox.Camera.Grounding' } else { 'MoCapSandbox.Camera.LiveLinkBody' }
        $arguments += @('-Multiprocess', '-DisablePython', '-MocapPreview', ('-MocapInput="video:' + $clipFile + '"'),
            ('-ExecCmds="Automation RunTests ' + $expected + '"'))
        if ($Check -eq 'Grounding' -and $ExpectFlight) { $arguments += '-MocapExpectFlight' }
        if ($Body -eq 'MetaHuman') { $arguments += @('-EnablePlugins=MetaHumanCharacter','-MocapMesh=metahuman') }
    } elseif ($Check -eq 'Controls') {
        $expected = 'MoCapSandbox.Studio.Controls'
        $arguments += @('-DisablePython', '-Multiprocess', '-ExecCmds="Automation RunTests MoCapSandbox.Studio.Controls"')
    }
}
$arguments += @('-unattended', '-nosound', '-nosplash', '-NoCrashDialog', ('-abslog="' + $log + '"'))
if ($Check -in @('LiveLink', 'Grounding')) { $arguments += '-d3d12' } else { $arguments += '-nullrhi' }

# UnrealFrontend adds -Log itself. Give the process a private, never-displayed Windows
# desktop so even a console window allocated by Unreal cannot appear over the user's editor.
if (-not ('MocapTestDesktop' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class MocapTestDesktop {
    [DllImport("user32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    public static extern IntPtr CreateDesktopW(string name, IntPtr device, IntPtr mode, uint flags, uint access, IntPtr security);
    [DllImport("user32.dll")] public static extern bool CloseDesktop(IntPtr desktop);
}
'@
}
$desktopName = "MocapTest_$runId"
$desktop = [MocapTestDesktop]::CreateDesktopW($desktopName, [IntPtr]::Zero, [IntPtr]::Zero, 0, 0x83, [IntPtr]::Zero)
if ($desktop -eq [IntPtr]::Zero) { throw "Could not create a quiet Windows desktop. Win32 error $([Runtime.InteropServices.Marshal]::GetLastWin32Error())." }
try {
    $startup = New-CimInstance -ClassName Win32_ProcessStartup -ClientOnly -Property @{WinstationDesktop="WinSta0\$desktopName"; ShowWindow=[uint16]0}
    if ($Check -eq 'LiveLinkBus') {
        Invoke-LiveLinkBusCheck $exe $startup
        return
    }
    $client = Start-QuietClient $exe $arguments $startup
    if (!$client.WaitForExit(180000)) { $client.Kill(); throw "Timed out. See $log" }
    if ($null -ne $client.ExitCode -and $client.ExitCode -ne 0) { throw "Unreal exited with status $($client.ExitCode). See $log" }
} finally {
    $null = [MocapTestDesktop]::CloseDesktop($desktop)
}
if ($Check -eq 'Assets') {
    $limit = (Get-Date).AddSeconds(10)
    while (!(Test-Path -LiteralPath $reply) -and (Get-Date) -lt $limit) { Start-Sleep -Milliseconds 200 }
    if (!(Test-Path -LiteralPath $reply) -or ((Get-Content $reply) -join ',') -ne 'True,True') { throw "Open editor asset check failed. See $log" }
    "PASS: editor PID $editorPid found the studio map and Manny mesh."
} else {
    Confirm-AutomationReport $runDir $expected
    "PASS: $expected. Results: $runDir"
}
