# Checks that CI summaries state how a run ended, including killed and
# cancelled runs whose phases.json still shows a running phase.
[CmdletBinding()]
param()
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$summarize = Join-Path $PSScriptRoot 'summarize-ci-phases.ps1'
$root = Join-Path ([IO.Path]::GetTempPath()) ("kumihimo-summary-" + [guid]::NewGuid().ToString('N'))
$now = [datetime]::Parse('2026-11-30T01:00:00Z', [Globalization.CultureInfo]::InvariantCulture,
    [Globalization.DateTimeStyles]::AdjustToUniversal)
$failures = New-Object 'System.Collections.Generic.List[string]'

function Write-Record([string]$Name, [string]$Json) {
    $directory = Join-Path $root $Name
    New-Item -ItemType Directory -Force -Path $directory | Out-Null
    Set-Content -Encoding utf8 -LiteralPath (Join-Path $directory 'phases.json') -Value $Json
    return (Join-Path $directory 'phases.json')
}
function Test-Summary([string]$Case, [string]$File, [hashtable]$Arguments, [string[]]$Expected, [string[]]$Absent = @()) {
    $text = (& $summarize -Path $File -SummaryPath '' -Now $now @Arguments) -join "`n"
    foreach ($fragment in $Expected) {
        if (-not $text.Contains($fragment)) { $failures.Add("${Case}: missing '$fragment' in:`n$text") }
    }
    foreach ($fragment in $Absent) {
        if ($text.Contains($fragment)) { $failures.Add("${Case}: unexpected '$fragment' in:`n$text") }
    }
}

$core = '{"configuration":"Debug","suite":"integration","examples_enabled":"ON","reused_build":false,
  "build_parallelism":4,"test_parallelism":4,"time_limit_minutes":36,"build_targets":[],
  "logical_processors":4,"physical_memory_bytes":17179869184,"processor":"Example CPU 9000","status":"<status>","phases":[
  {"name":"configure","status":"completed","seconds":20.5,"exit_code":0},
  <last>]<extra>}'
try {
    $completed = Write-Record 'completed' ($core.Replace('<status>', 'completed').Replace('<extra>',
        ',"tests_failed":[],"slowest_tests":[{"name":"inspector_hierarchy.docking","seconds":88.26,"status":"run"}]').Replace('<last>',
        '{"name":"build","status":"completed","seconds":600,"exit_code":0},{"name":"test","status":"completed","seconds":900,"exit_code":0}'))
    Test-Summary 'completed' $completed @{ JobStatus = 'success' } @('**Completed.**',
        'Build parallelism: 4; test parallelism: 4; 4 logical processors, 16 GB memory (Example CPU 9000); internal limit 36 min.',
        '| test | completed | 900 |', '| inspector_hierarchy.docking | run | 88.3 |', 'default (all enabled targets)')

    $representative = Write-Record 'representative' ($core.Replace('<status>', 'completed').Replace('<extra>',
        ',"coverage":"representative","extended_not_selected":["inspector_hierarchy.history","inspector_hierarchy.notes"]').Replace('<last>',
        '{"name":"test","status":"completed","seconds":300,"exit_code":0}'))
    Test-Summary 'representative' $representative @{ JobStatus = 'success' } @(
        'Coverage: representative; 2 extended checks left out for Nightly and release runs.')
    $full = Write-Record 'full' ($core.Replace('<status>', 'completed').Replace('<extra>', ',"coverage":"full"').Replace('<last>',
        '{"name":"test","status":"completed","seconds":300,"exit_code":0}'))
    Test-Summary 'full' $full @{ JobStatus = 'success' } @('Coverage: full.')
    $ninja = Write-Record 'ninja' ($core.Replace('<status>', 'completed').Replace('<extra>',
        ',"generator":"ninja","cmake_generator":"Ninja","msvc_environment":{"source":"vcvarsall","tools_version":"14.51.36231"}').Replace('<last>',
        '{"name":"test","status":"completed","seconds":300,"exit_code":0}'))
    Test-Summary 'ninja' $ninja @{ JobStatus = 'success' } @('Generator: Ninja; MSVC 14.51.36231 environment from vcvarsall.')
    $uncached = Write-Record 'uncached' ($core.Replace('<status>', 'completed').Replace('<extra>',
        ',"compiler_cache":{"tool":"none"}').Replace('<last>', '{"name":"test","status":"completed","seconds":300,"exit_code":0}'))
    Test-Summary 'no compiler cache' $uncached @{ JobStatus = 'success' } @('**Completed.**') @('Compiler cache')
    $sccache = Write-Record 'sccache' ($core.Replace('<status>', 'completed').Replace('<extra>',
        ',"compiler_cache":{"tool":"sccache","version":"sccache 0.20.1","backend":"github-actions","namespace":"kumihimo-v1",
          "location":"GHA, name: kumihimo-v1","hits":380,"misses":20,"hit_rate_percent":95,"not_cacheable":3,"cache_errors":0}').Replace('<last>',
        '{"name":"build","status":"completed","seconds":90,"exit_code":0}'))
    Test-Summary 'sccache' $sccache @{ JobStatus = 'success' } @(
        'Compiler cache: sccache 0.20.1 (github-actions kumihimo-v1); 380 of 400 cacheable compilations hit (95 %), 3 not cacheable, 0 cache errors.')
    $unavailable = Write-Record 'sccache-unavailable' ($core.Replace('<status>', 'completed').Replace('<extra>',
        ',"compiler_cache":{"tool":"sccache","version":"sccache 0.20.1","statistics_error":"sccache --show-stats exited with 2"}').Replace('<last>',
        '{"name":"build","status":"completed","seconds":400,"exit_code":0}'))
    Test-Summary 'sccache without statistics' $unavailable @{ JobStatus = 'success' } @(
        'Compiler cache: sccache 0.20.1; statistics unavailable: sccache --show-stats exited with 2.')
    $requested = Write-Record 'requested-generator' ($core.Replace('<status>', 'failed').Replace('<extra>', ',"generator":"visual-studio"').Replace('<last>',
        '{"name":"configure","status":"failed","seconds":3,"exit_code":1}'))
    Test-Summary 'requested generator' $requested @{ JobStatus = 'failure' } @('Generator: visual-studio.')

    $limited = Write-Record 'limited' ($core.Replace('<status>', 'time_limit').Replace('<extra>',
        ',"tests_failed":["virtual_list"],"tests_not_started":12').Replace('<last>',
        '{"name":"test","status":"time_limit","seconds":2000,"exit_code":8}'))
    Test-Summary 'time limit' $limited @{ JobStatus = 'failure' } @(
        '**Reached the internal 36-minute limit in test; 12 selected tests were not started.**',
        'Failed or timed-out tests: virtual_list.')

    $failed = Write-Record 'failed' ($core.Replace('<status>', 'failed').Replace('<extra>', '').Replace('<last>',
        '{"name":"build","status":"failed","seconds":30,"exit_code":1}'))
    Test-Summary 'failed' $failed @{ JobStatus = 'failure' } @('**Failed in build (exit 1).**')

    # Disabled or skipped tests leave CTest's exit code at zero.
    $notRun = Write-Record 'not-run' ($core.Replace('<status>', 'failed').Replace('<extra>',
        ',"error":"2 selected tests passed CTest without running: stack, grid
second line","tests_failed":[],"tests_not_run":["stack","grid"]').Replace('<last>',
        '{"name":"test","status":"completed","seconds":90,"exit_code":0}'))
    Test-Summary 'not run' $notRun @{ JobStatus = 'failure' } @(
        '**Ended with status failed: 2 selected tests passed CTest without running: stack, grid.**',
        'Selected tests that did not run: stack, grid.', '- second line')

    # The inventory check fails between phases with one problem per line.
    $inventory = Write-Record 'inventory' ($core.Replace('<status>', 'failed').Replace('<extra>',
        ',"error":"CI suite inventory check failed for inventory-all.json:
stray is not in the suite manifest"').Replace('<last>',
        '{"name":"configure","status":"completed","seconds":5,"exit_code":0}'))
    Test-Summary 'inventory' $inventory @{ JobStatus = 'failure' } @(
        '**Ended with status failed: CI suite inventory check failed for inventory-all.json.**',
        '- stray is not in the suite manifest')

    $running = Write-Record 'running' ($core.Replace('<status>', 'running').Replace('<extra>', '').Replace('<last>',
        '{"name":"test","status":"running","started_utc":"2026-11-30T00:50:00Z"}'))
    Test-Summary 'step limit' $running @{ JobStatus = 'failure' } @(
        '**Killed while test was running, normally by the step time limit.**', '| test | running | >= 600 |')
    Test-Summary 'superseded' $running @{ JobStatus = 'cancelled'; JobStartedUtc = '2026-11-30T00:40:00Z'; JobTimeoutMinutes = 45 } @(
        '**Cancelled while test was running: superseded by a newer run or cancelled manually.**')
    Test-Summary 'job limit' $running @{ JobStatus = 'cancelled'; JobStartedUtc = '2026-11-30T00:15:00Z'; JobTimeoutMinutes = 45 } @(
        '**Cancelled at the 45-minute job limit while test was running.**')

    $consumer = Write-Record 'consumer' '{"consumer":"first-app","mode":"add_subdirectory","configuration":"Release",
      "vulkan":false,"generator":"Visual Studio 17 2022","build_parallelism":4,"build":"b","phases":[
      {"name":"configure","status":"completed","seconds":31,"result":"0"},
      {"name":"build","status":"failed","seconds":120,"result":"1"}]}'
    Test-Summary 'consumer' $consumer @{ JobStatus = 'failure' } @('### Consumer first-app / Release',
        'build parallelism: 4.', '**Failed in build (exit 1).**')
    $cachedConsumer = Write-Record 'cached-consumer' '{"consumer":"core","mode":"add_subdirectory","configuration":"Debug",
      "vulkan":false,"generator":"Ninja","build_parallelism":4,
      "compiler_cache":{"tool":"sccache","version":"sccache 0.20.1","location":"Local disk: \"C:\\cache\"","hits":0,"misses":66,
        "hit_rate_percent":0.0,"not_cacheable":0,"cache_errors":1},"build":"b","phases":[
      {"name":"build","status":"completed","seconds":40,"result":"0"}]}'
    Test-Summary 'cached consumer' $cachedConsumer @{ JobStatus = 'success' } @(
        'Compiler cache: sccache 0.20.1 (Local disk: "C:\cache"); 0 of 66 cacheable compilations hit (0 %), 0 not cacheable, 1 cache errors.')

    $empty = Join-Path $root 'empty'
    New-Item -ItemType Directory -Force -Path $empty | Out-Null
    Test-Summary 'empty' $empty @{ JobStatus = 'cancelled' } @('No phases were recorded',
        'The job was cancelled before the first phase started.')
} finally {
    Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
}
if ($failures.Count -gt 0) {
    $failures | ForEach-Object { Write-Error $_ -ErrorAction Continue }
    throw "$($failures.Count) summary checks failed"
}
Write-Output 'CI phase summaries: all cases passed.'
