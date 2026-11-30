# Renders the phases.json records written by measure-core-ci.ps1 and
# tests/cmake/run-consumer.cmake, and states how the run ended, including
# runs that were killed or cancelled while a phase was still running.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string[]]$Path,
    # The job's status when the summary step runs: success, failure or cancelled.
    [string]$JobStatus = '',
    # When the job started (ISO 8601) and its timeout, to tell the job limit
    # from a superseded or manual cancellation; both end as cancelled.
    [string]$JobStartedUtc = '',
    [ValidateRange(0, 1440)][int]$JobTimeoutMinutes = 0,
    [string]$SummaryPath = $env:GITHUB_STEP_SUMMARY,
    [datetime]$Now = [datetime]::UtcNow
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$Now = $Now.ToUniversalTime()

function Get-Value($Object, [string]$Name) {
    $property = $Object.PSObject.Properties[$Name]
    if ($property) { return $property.Value }
    return $null
}
function Get-List($Object, [string]$Name) {
    @(Get-Value $Object $Name) | Where-Object { $null -ne $_ }
}
function Get-Utc($Value) {
    if (-not $Value) { return $null }
    if ($Value -is [datetime]) { return $Value.ToUniversalTime() }
    return [datetime]::Parse("$Value", [Globalization.CultureInfo]::InvariantCulture,
        [Globalization.DateTimeStyles]::AdjustToUniversal -bor [Globalization.DateTimeStyles]::AssumeUniversal)
}
function Format-Seconds($Value) {
    if ($null -eq $Value) { return '' }
    return ([math]::Round([double]$Value, 1)).ToString([Globalization.CultureInfo]::InvariantCulture)
}
function Get-Ending($Record) {
    $phases = @(Get-List $Record 'phases')
    $running = @($phases | Where-Object { (Get-Value $_ 'status') -eq 'running' })
    $limited = @($phases | Where-Object { (Get-Value $_ 'status') -eq 'time_limit' })
    $failed = @($phases | Where-Object { (Get-Value $_ 'status') -eq 'failed' })
    if ($running) {
        $phase = Get-Value $running[0] 'name'
        if ($JobStatus -eq 'cancelled') {
            $started = Get-Utc $JobStartedUtc
            if ($started -and $JobTimeoutMinutes -gt 0 -and ($Now - $started).TotalMinutes -ge ($JobTimeoutMinutes - 1)) {
                return "Cancelled at the $JobTimeoutMinutes-minute job limit while $phase was running."
            }
            return "Cancelled while $phase was running: superseded by a newer run or cancelled manually."
        }
        if ($JobStatus -eq 'failure') {
            return "Killed while $phase was running, normally by the step time limit."
        }
        return "Interrupted while $phase was running."
    }
    if ($limited) {
        $limit = Get-Value $Record 'time_limit_minutes'
        $notStarted = Get-Value $Record 'tests_not_started'
        $suffix = if ($null -ne $notStarted) { "; $notStarted selected tests were not started" } else { '' }
        return "Reached the internal $limit-minute limit in $(Get-Value $limited[0] 'name')$suffix."
    }
    if ($failed) {
        $phase = $failed[0]
        $code = Get-Value $phase 'exit_code'
        if ($null -eq $code) { $code = Get-Value $phase 'result' }
        return "Failed in $(Get-Value $phase 'name') (exit $code)."
    }
    $status = Get-Value $Record 'status'
    if ($status -and $status -ne 'completed') {
        # A check between phases failed, such as the suite inventory check.
        $message = "$(Get-Value $Record 'error')".Trim()
        $reason = if ($message) { ": $(@($message -split "`r?`n")[0].TrimEnd(':'))" } else { ' before any phase failed' }
        return "Ended with status $status$reason."
    }
    return 'Completed.'
}
function Get-PhaseSeconds($Phase) {
    $seconds = Get-Value $Phase 'seconds'
    if ($null -ne $seconds) { return Format-Seconds $seconds }
    $started = Get-Utc (Get-Value $Phase 'started_utc')
    if ((Get-Value $Phase 'status') -eq 'running' -and $started) {
        return ">= $(Format-Seconds ($Now - $started).TotalSeconds)"
    }
    return ''
}

# Records from runs without a compiler cache say nothing about one.
function Get-CompilerCacheText($Record) {
    $cache = Get-Value $Record 'compiler_cache'
    if ($null -eq $cache) { return $null }
    $tool = Get-Value $cache 'tool'
    if (-not $tool -or $tool -eq 'none') { return $null }
    $version = Get-Value $cache 'version'
    $name = if ($version) { $version } else { $tool }
    $where = @(@((Get-Value $cache 'backend'), (Get-Value $cache 'namespace')) | Where-Object { $_ }) -join ' '
    if (-not $where) { $where = Get-Value $cache 'location' }
    $text = if ($where) { "Compiler cache: $name ($where)" } else { "Compiler cache: $name" }
    $hits = Get-Value $cache 'hits'
    if ($null -ne $hits) {
        $misses = Get-Value $cache 'misses'
        $rate = Get-Value $cache 'hit_rate_percent'
        $rateText = if ($null -ne $rate) { " ($(Format-Seconds $rate) %)" } else { '' }
        $text += "; $hits of $([int64]$hits + [int64]$misses) cacheable compilations hit$rateText, $(Get-Value $cache 'not_cacheable') not cacheable, $(Get-Value $cache 'cache_errors') cache errors"
    }
    $problem = Get-Value $cache 'statistics_error'
    if ($problem) { $text += "; statistics unavailable: $(@("$problem".Trim() -split "`r?`n")[0])" }
    return "$text."
}

$found = foreach ($root in $Path) {
    if (Test-Path -LiteralPath $root -PathType Leaf) { Get-Item -LiteralPath $root }
    elseif (Test-Path -LiteralPath $root) { Get-ChildItem -LiteralPath $root -Recurse -Filter phases.json -File }
}
$files = @($found | Where-Object { $_ } | Sort-Object FullName)
$lines = New-Object 'System.Collections.Generic.List[string]'
if (-not $files) {
    $lines.Add("No phases were recorded under $($Path -join ', ').")
    if ($JobStatus -eq 'cancelled') { $lines.Add('The job was cancelled before the first phase started.') }
}
foreach ($file in $files) {
    $record = Get-Content -Raw -LiteralPath $file.FullName | ConvertFrom-Json
    $consumer = Get-Value $record 'consumer'
    if ($consumer) {
        $lines.Add("### Consumer $consumer / $(Get-Value $record 'configuration')")
        $lines.Add('')
        $lines.Add("Generator: $(Get-Value $record 'generator'); build parallelism: $(Get-Value $record 'build_parallelism').")
        $cacheText = Get-CompilerCacheText $record
        if ($cacheText) { $lines.Add($cacheText) }
    } else {
        $lines.Add("### Core $(Get-Value $record 'configuration') / $(Get-Value $record 'suite')")
        $lines.Add('')
        $targets = @(Get-List $record 'build_targets')
        $targetText = if ($targets) { $targets -join ', ' } else { 'default (all enabled targets)' }
        $memory = Get-Value $record 'physical_memory_bytes'
        $memoryText = if ($memory) { ", $([math]::Round([double]$memory / 1GB, 1)) GB memory" } else { '' }
        $processor = Get-Value $record 'processor'
        if ($processor) { $memoryText += " ($processor)" }
        $limit = Get-Value $record 'time_limit_minutes'
        $limitText = if ($limit) { "; internal limit $limit min" } else { '' }
        $lines.Add("Build target: $targetText; examples: $(Get-Value $record 'examples_enabled'); reused build: $(Get-Value $record 'reused_build').")
        $lines.Add("Build parallelism: $(Get-Value $record 'build_parallelism'); test parallelism: $(Get-Value $record 'test_parallelism'); $(Get-Value $record 'logical_processors') logical processors$memoryText$limitText.")
        # The generator CMake used, else the one requested (records before configure).
        $generator = Get-Value $record 'cmake_generator'
        if (-not $generator) { $generator = Get-Value $record 'generator' }
        if ($generator) {
            $environment = Get-Value $record 'msvc_environment'
            $environmentText = if ($environment) { "; MSVC $(Get-Value $environment 'tools_version') environment from $(Get-Value $environment 'source')" } else { '' }
            $lines.Add("Generator: $generator$environmentText.")
        }
        $cacheText = Get-CompilerCacheText $record
        if ($cacheText) { $lines.Add($cacheText) }
        $coverage = Get-Value $record 'coverage'
        if ($coverage) {
            $leftOut = @(Get-List $record 'extended_not_selected')
            $leftText = if ($leftOut) { "; $($leftOut.Count) extended checks left out for Nightly and release runs" } else { '' }
            $lines.Add("Coverage: $coverage$leftText.")
        }
    }
    $lines.Add('')
    $lines.Add("**$(Get-Ending $record)**")
    $lines.Add('')
    $lines.Add('| Phase | Status | Seconds |')
    $lines.Add('| --- | --- | ---: |')
    foreach ($phase in @(Get-List $record 'phases')) {
        $lines.Add("| $(Get-Value $phase 'name') | $(Get-Value $phase 'status') | $(Get-PhaseSeconds $phase) |")
    }
    $failedTests = @(Get-List $record 'tests_failed')
    if ($failedTests) {
        $lines.Add('')
        $lines.Add("Failed or timed-out tests: $($failedTests -join ', ').")
    }
    # The lines after an error's first, such as each inventory problem.
    $details = @("$(Get-Value $record 'error')" -split "`r?`n" | Select-Object -Skip 1 | Where-Object { $_.Trim() })
    if ($details) {
        $lines.Add('')
        foreach ($detail in @($details | Select-Object -First 20)) { $lines.Add("- $($detail.Trim())") }
        if ($details.Count -gt 20) { $lines.Add("- and $($details.Count - 20) more") }
    }
    $notRun = @(Get-List $record 'tests_not_run')
    if ($notRun) {
        $shown = @($notRun | Select-Object -First 20) -join ', '
        $more = if ($notRun.Count -gt 20) { " and $($notRun.Count - 20) more" } else { '' }
        $lines.Add('')
        $lines.Add("Selected tests that did not run: $shown$more.")
    }
    $slowest = @(Get-List $record 'slowest_tests')
    if ($slowest) {
        $lines.Add('')
        $lines.Add('| Slowest test | Status | Seconds |')
        $lines.Add('| --- | --- | ---: |')
        foreach ($test in $slowest) {
            $lines.Add("| $(Get-Value $test 'name') | $(Get-Value $test 'status') | $(Format-Seconds (Get-Value $test 'seconds')) |")
        }
    }
    $lines.Add('')
}
$text = $lines -join "`n"
if ($SummaryPath) { Add-Content -LiteralPath $SummaryPath -Value $text -Encoding utf8 }
Write-Output $text
