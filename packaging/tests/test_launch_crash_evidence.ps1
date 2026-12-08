# SPDX-License-Identifier: GPL-3.0-or-later
# Pure Event 1000 fixtures and a test double for the bounded provider query.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../windows/crash-evidence.ps1')

$start = [datetime]::new(2026, 12, 8, 2, 0, 0, [DateTimeKind]::Utc).AddTicks(1234567)
$end = $start.AddSeconds(15)
$executable = 'C:\Users\private-test\Portable & Tools\frametrellis.exe'
$pidFixture = 4680
$filetime = '0x{0:x}' -f $start.ToFileTimeUtc()
$eventTime = $start.AddSeconds(11).ToString('o')
$escaped = [Security.SecurityElement]::Escape($executable)
$fixture = @"
<Event xmlns="http://schemas.microsoft.com/win/2004/08/events/event">
  <System>
    <Provider Name="Application Error" />
    <EventID>1000</EventID>
    <TimeCreated SystemTime="$eventTime"/>
    <Execution ProcessID="4681" ThreadID="1"/>
    <Computer>not-for-public-artifacts</Computer>
  </System>
  <EventData>
    <Data Name="AppName">FrameTrellis.exe</Data>
    <Data Name="ProcessId">0x1248</Data>
    <Data Name="AppPath">$escaped</Data>
    <Data Name="ProcessCreationTime">$filetime</Data>
    <Data Name="ExceptionCode">C0000005</Data>
    <Data Name="ModuleName">Qt6Quick.dll</Data>
    <Data Name="ModulePath">C:\Users\private-test\Qt6Quick.dll</Data>
    <Data Name="FaultingOffset">0000000000123ABC</Data>
  </EventData>
</Event>
"@

function Correlate([string] $Xml, [uint32] $Process = $pidFixture) {
    ConvertTo-FrameTrellisLaunchCrash -EventXml $Xml -LaunchProcessId $Process `
        -LaunchStartUtc $start -ObservedUntilUtc $end -LaunchExecutable $executable
}
function Require([bool] $Condition, [string] $Description) {
    if (-not $Condition) { throw $Description }
}

$match = Correlate $fixture
Require ($match.exceptionCode -ceq '0xc0000005') 'Wrong exception-code normalization.'
Require ($match.module -ceq 'Qt6Quick.dll') 'Faulting basename missing.'
Require ($match.offset -ceq '0x0000000000123abc') 'Wrong fault offset.'
Require ($match.eventUtc -ceq $eventTime) 'Offset-aware event timestamp changed.'
Require ($null -ne (Correlate $fixture.Replace('0x1248', '0x00001248'))) 'Leading PID zeroes must be accepted.'
Require ($null -ne (Correlate $fixture.Replace($escaped, ([Security.SecurityElement]::Escape($executable.ToUpperInvariant()))))) 'Windows path case must be insensitive.'
Require ($null -eq (Correlate $fixture 4681)) 'Writer PID must not be confused with the faulting PID.'
Require ($null -eq (Correlate $fixture.Replace($filetime, ('0x{0:x}' -f $start.AddTicks(1).ToFileTimeUtc())))) 'Stale recycled PID matched.'
Require ($null -eq (Correlate $fixture.Replace('Portable &amp; Tools', 'Installed'))) 'Another package path matched.'
Require ($null -eq (Correlate $fixture.Replace('FrameTrellis.exe', 'FrameTrellis-render.exe'))) 'Renderer matched an editor launch.'
Require ($null -eq (Correlate $fixture.Replace('>1000<', '>1001<'))) 'Unexpected event ID matched.'
Require ($null -eq (Correlate $fixture.Replace('Application Error', 'Other Provider'))) 'Unexpected provider matched.'
Require ($null -eq (Correlate $fixture.Replace($eventTime, $start.AddTicks(-1).ToString('o')))) 'Pre-launch event matched.'
Require ($null -eq (Correlate $fixture.Replace($eventTime, $end.AddTicks(1).ToString('o')))) 'Future event matched.'
Require ($null -eq (Correlate ($fixture -replace '<Data Name="AppPath">[^<]+</Data>', ''))) 'Missing identity must fail closed.'
Require ($null -eq (Correlate $fixture.Replace('<Data Name="ProcessId">', '<Data Name="ProcessId">0x1248</Data><Data Name="ProcessId">'))) 'Duplicate identity must fail closed.'
Require ($null -eq (Correlate '<Event><bad>')) 'Malformed XML must fail closed.'
Require ($null -eq (Correlate ('<!DOCTYPE Event [<!ENTITY injected "other.dll">]>' + $fixture))) 'DTD was accepted.'
Require ($null -eq (Correlate ($fixture + (' ' * 65537)))) 'Oversized XML was accepted.'
$redacted = Correlate $fixture.Replace('>Qt6Quick.dll<', '>C:\private\Qt6Quick.dll<')
Require ($null -eq $redacted.module) 'A path must not be emitted as faulting-module name.'
Require (($match | ConvertTo-Json) -notmatch 'private-test|not-for-public-artifacts') 'Raw event metadata escaped allowlist.'

class TestFrameTrellisEvent {
    [string] $Text
    [bool] $Disposed = $false
    TestFrameTrellisEvent([string] $text) { $this.Text = $text }
    [string] ToXml() { return $this.Text }
    [void] Dispose() { $this.Disposed = $true }
}
$script:queries = 0
$script:waits = @()
$script:deny = $false
$script:produce = $true
$other = [TestFrameTrellisEvent]::new($fixture.Replace('0x1248', '0x1249'))
$right = [TestFrameTrellisEvent]::new($fixture)
function Start-Sleep([int] $Seconds) { $script:waits += $Seconds }
function Get-WinEvent([hashtable] $FilterHashtable, [int] $MaxEvents, [object] $ErrorAction) {
    $script:queries++
    Require ($FilterHashtable.LogName -ceq 'Application' -and $FilterHashtable.Id -eq 1000 -and
        $FilterHashtable.ProviderName -ceq 'Application Error' -and $MaxEvents -eq 64) 'Query scope widened.'
    if ($script:deny) { throw 'access denied to private event log' }
    if ($script:produce -and $script:queries -eq 2) { $other; $right }
}

$temp = [IO.Path]::GetTempFileName()
try {
    Write-FrameTrellisLaunchCrashReport -LaunchProcessId $pidFixture -LaunchStartUtc $start `
        -LaunchExecutable $executable -Destination $temp -Outcome 'nonzero-exit' -ExitCode (-1073741819)
    $report = Get-Content -LiteralPath $temp -Raw | ConvertFrom-Json
    Require ($report.windowsEventStatus -eq 'matched' -and $report.exitCodeHex -eq '0xc0000005') 'Delayed event/exit status evidence was lost.'
    Require ($script:queries -eq 2 -and $script:waits.Count -eq 1 -and $script:waits[0] -eq 1) 'Collector did not stop after first exact event.'
    Require ($other.Disposed -and $right.Disposed) 'Event record handles were not disposed.'
    $script:deny = $true
    Write-FrameTrellisLaunchCrashReport -LaunchProcessId $pidFixture -LaunchStartUtc $start `
        -LaunchExecutable $executable -Destination $temp -Outcome 'timeout'
    $report = Get-Content -LiteralPath $temp -Raw | ConvertFrom-Json
    Require ($report.windowsEventStatus -eq 'event-query-unavailable' -and $null -eq $report.exitCode) 'Unavailable event log must remain distinct from no match.'
    Write-FrameTrellisLaunchCrashReport -LaunchProcessId $pidFixture -LaunchStartUtc $null `
        -LaunchExecutable $executable -Destination $temp -Outcome 'nonzero-exit' -ExitCode (-1073741819)
    $report = Get-Content -LiteralPath $temp -Raw | ConvertFrom-Json
    Require ($report.windowsEventStatus -eq 'launch-identity-unavailable' -and $report.exitCodeHex -eq '0xc0000005') 'Early exit must preserve the signed native code.'
    Require ($script:queries -eq 3) 'Unavailable identity must not query Events.'
    $script:queries = 0
    $script:waits = @()
    $script:deny = $false
    $script:produce = $false
    Write-FrameTrellisLaunchCrashReport -LaunchProcessId $pidFixture -LaunchStartUtc $start `
        -LaunchExecutable $executable -Destination $temp -Outcome 'nonzero-exit' -ExitCode (-1073741819)
    $report = Get-Content -LiteralPath $temp -Raw | ConvertFrom-Json
    Require ($report.windowsEventStatus -eq 'no-matching-event' -and
        $null -eq $report.windowsEvent -and $report.exitCodeHex -eq '0xc0000005') 'An absent event must not erase launch failure evidence.'
    Require ($script:queries -eq 4 -and ($script:waits -join ',') -ceq '1,2,4') 'Empty event query did not stop at its exact bound.'
} finally {
    Remove-Item -LiteralPath $temp -Force
}
Write-Host 'PASS: per-launch Event 1000 identity, privacy, and delayed capture'
