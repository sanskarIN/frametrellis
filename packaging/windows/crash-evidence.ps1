# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 Sanskar and FrameTrellis contributors

# Parse Event 1000's named payload fields, not its localized message and not
# System/Execution/@ProcessID (the process that recorded the event).
function ConvertTo-FrameTrellisLaunchCrash {
    param(
        [string] $EventXml,
        [uint32] $LaunchProcessId,
        [datetime] $LaunchStartUtc,
        [datetime] $ObservedUntilUtc,
        [string] $LaunchExecutable
    )

    if ($EventXml.Length -gt 65536 -or $LaunchProcessId -eq 0 -or
        -not $LaunchExecutable -or $LaunchStartUtc.Kind -ne [DateTimeKind]::Utc -or
        $ObservedUntilUtc.Kind -ne [DateTimeKind]::Utc) { return }

    $settings = [Xml.XmlReaderSettings]::new()
    $settings.DtdProcessing = [Xml.DtdProcessing]::Prohibit
    $settings.XmlResolver = $null
    $settings.MaxCharactersInDocument = 65536
    $stream = [IO.StringReader]::new($EventXml)
    try {
        $reader = [Xml.XmlReader]::Create($stream, $settings)
        try {
            $document = [Xml.XmlDocument]::new()
            $document.XmlResolver = $null
            $document.Load($reader)
        } finally { $reader.Dispose() }
    } catch [Xml.XmlException] {
        return
    } finally { $stream.Dispose() }

    $ns = [Xml.XmlNamespaceManager]::new($document.NameTable)
    $ns.AddNamespace('e', 'http://schemas.microsoft.com/win/2004/08/events/event')
    $provider = $document.SelectSingleNode('/e:Event/e:System/e:Provider/@Name', $ns)
    $eventId = $document.SelectSingleNode('/e:Event/e:System/e:EventID', $ns)
    $time = $document.SelectSingleNode('/e:Event/e:System/e:TimeCreated/@SystemTime', $ns)
    if (-not $provider -or $provider.Value -cne 'Application Error' -or
        -not $eventId -or $eventId.InnerText -cne '1000' -or -not $time -or
        $time.Value -cnotmatch 'Z$') { return }

    $eventInstant = [datetimeoffset]::MinValue
    if (-not [datetimeoffset]::TryParse(
            $time.Value, [Globalization.CultureInfo]::InvariantCulture,
            [Globalization.DateTimeStyles]::None, [ref] $eventInstant) -or
        $eventInstant.UtcDateTime -lt $LaunchStartUtc -or
        $eventInstant.UtcDateTime -gt $ObservedUntilUtc) { return }

    $fields = @{}
    foreach ($field in $document.SelectNodes('/e:Event/e:EventData/e:Data[@Name]', $ns)) {
        $name = $field.GetAttribute('Name')
        if ($fields.ContainsKey($name)) { return }
        $fields[$name] = $field.InnerText
    }

    if ($fields['AppName'] -ine 'frametrellis.exe' -or
        -not [string]::Equals($fields['AppPath'], $LaunchExecutable, [StringComparison]::OrdinalIgnoreCase) -or
        $fields['ProcessId'] -notmatch '^0x[0-9a-f]{1,8}$' -or
        $fields['ProcessCreationTime'] -notmatch '^0x[0-9a-f]{1,16}$') { return }

    $faultPid = [Convert]::ToUInt32($fields['ProcessId'].Substring(2), 16)
    $faultStart = [Convert]::ToUInt64($fields['ProcessCreationTime'].Substring(2), 16)
    if ($faultPid -ne $LaunchProcessId -or
        $faultStart -ne [uint64] $LaunchStartUtc.ToFileTimeUtc()) { return }

    # Export only explicitly typed, bounded fields. A module path (including
    # drive, user or network components), full event, or dump never leaves here.
    [pscustomobject] @{
        eventId = 1000
        eventUtc = $eventInstant.UtcDateTime.ToString('o')
        exceptionCode = if ($fields['ExceptionCode'] -match '^(?:0x)?([0-9a-f]{8})$') {
            "0x$($Matches[1].ToLowerInvariant())"
        } else { $null }
        module = if ($fields['ModuleName'] -match '^[a-z0-9_][a-z0-9_.+-]{0,127}$') {
            $fields['ModuleName']
        } else { $null }
        offset = if ($fields['FaultingOffset'] -match '^(?:0x)?([0-9a-f]{1,16})$') {
            "0x$($Matches[1].ToLowerInvariant())"
        } else { $null }
    }
}

function Write-FrameTrellisLaunchCrashReport {
    param(
        [uint32] $LaunchProcessId,
        [Nullable[datetime]] $LaunchStartUtc,
        [string] $LaunchExecutable,
        [string] $Destination,
        [string] $Outcome,
        [Nullable[int]] $ExitCode
    )

    $event = $null
    $status = 'launch-identity-unavailable'
    if ($LaunchStartUtc) {
        $status = 'no-matching-event'
        # Windows Error Reporting can post late. Poll only Event 1000 from the
        # launch time and keep attempts, delays, and query size bounded.
        foreach ($delay in @(0, 1, 2, 4)) {
            if ($delay) { Start-Sleep -Seconds $delay }
            $now = [datetime]::UtcNow
            try {
                $records = @(Get-WinEvent -FilterHashtable @{
                    LogName = 'Application'
                    ProviderName = 'Application Error'
                    Id = 1000
                    StartTime = $LaunchStartUtc.ToLocalTime()
                    EndTime = $now.ToLocalTime()
                } -MaxEvents 64 -ErrorAction Stop)
            } catch {
                if ($_.FullyQualifiedErrorId -match '^NoMatchingEventsFound') { continue }
                $status = 'event-query-unavailable'
                break
            }
            try {
                foreach ($record in $records) {
                    $event = ConvertTo-FrameTrellisLaunchCrash -EventXml $record.ToXml() `
                        -LaunchProcessId $LaunchProcessId -LaunchStartUtc $LaunchStartUtc `
                        -ObservedUntilUtc $now -LaunchExecutable $LaunchExecutable
                    if ($event) { break }
                }
            } catch {
                $status = 'event-query-unavailable'
                break
            } finally {
                foreach ($record in $records) { $record.Dispose() }
            }
            if ($event) {
                $status = 'matched'
                break
            }
        }
    }

    $report = [pscustomobject] @{
        schemaVersion = 1
        outcome = $Outcome
        exitCode = $ExitCode
        exitCodeHex = if ($null -ne $ExitCode) {
            '0x{0:x8}' -f [uint32] ($ExitCode -band 0xffffffffL)
        } else { $null }
        processId = $LaunchProcessId
        launchUtc = if ($LaunchStartUtc) { $LaunchStartUtc.ToString('o') } else { $null }
        windowsEventStatus = $status
        windowsEvent = $event
    }
    $json = $report | ConvertTo-Json -Depth 3
    Set-Content -LiteralPath $Destination -Value $json -Encoding UTF8
    Write-Host $json
}
