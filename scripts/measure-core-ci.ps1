# Configure/build/test phases shared by CI and local measurements.
[CmdletBinding()]
param(
    [string]$BuildDirectory = 'build-ci',
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
    [ValidateSet('core', 'consumer', 'examples', 'inspector', 'fixtures', 'pr', 'imports', 'wide', 'integration', 'full')][string]$Suite = 'full',
    # visual-studio uses the installed default Visual Studio generator for x64.
    # ninja imports the x64 MSVC environment unless the shell already targets
    # x64 (import-msvc-environment.ps1) and configures a single-configuration
    # Ninja build of -Configuration with cl.
    [ValidateSet('visual-studio', 'ninja')][string]$Generator = 'visual-studio',
    [ValidateRange(1, 64)][int]$BuildParallelism = 2,
    [ValidateRange(1, 64)][int]$TestParallelism = 2,
    # representative leaves out the checks registered as extended
    # (tessera_mark_extended_checks); Integration Debug uses it, and Nightly
    # and the release workflow run full coverage.
    [ValidateSet('full', 'representative')][string]$Coverage = 'full',
    # Internal limit from script start; 0 disables it. CTest stops at the limit
    # and still writes JUnit, so CI keeps time to upload what was recorded.
    [ValidateRange(0, 1440)][int]$TimeLimitMinutes = 0
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$started = [datetime]::UtcNow
$deadline = $null
if ($TimeLimitMinutes -gt 0) {
    # Whole seconds, as CTest's --stop-time takes them, so a run CTest stopped
    # is past the deadline when the script checks it.
    $deadline = $started.AddMinutes($TimeLimitMinutes)
    $deadline = $deadline.AddTicks(-($deadline.Ticks % [TimeSpan]::TicksPerSecond))
}
$examplesEnabled = if ($Suite -in @('core', 'consumer')) { 'OFF' } else { 'ON' }
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$build = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($BuildDirectory)
$reused = Test-Path -LiteralPath (Join-Path $build 'CMakeCache.txt')
$artifacts = Join-Path $build "ci-$($Configuration.ToLowerInvariant())-$Suite"
New-Item -ItemType Directory -Force -Path $artifacts | Out-Null
$phasesPath = Join-Path $artifacts 'phases.json'
$junitPath = Join-Path $artifacts 'ctest.xml'
$inventoryPath = Join-Path $artifacts 'inventory.json'
$completeInventoryPath = Join-Path $artifacts 'inventory-all.json'
# A rerun in the same directory must not report an earlier run's tests.
foreach ($stale in @($junitPath, $inventoryPath, $completeInventoryPath, (Join-Path $artifacts 'CTestCostData.txt'))) {
    if (Test-Path -LiteralPath $stale) { Remove-Item -LiteralPath $stale -Force }
}
$phases = New-Object 'System.Collections.Generic.List[object]'
# Independent suites build their own target only; the earlier names remain
# as aggregates of them.
$buildTargets = @(switch ($Suite) {
    'core' { @('tessera_suite_core') }
    'consumer' { @('tessera_core') }
    'examples' { @('tessera_suite_examples') }
    'inspector' { @('tessera_suite_inspector') }
    'fixtures' { @('tessera_suite_fixtures') }
    'pr' { @('tessera_pr_tests') }
    'imports' { @('tessera_pr_tests') }
    'wide' { @('tessera_wide_tests') }
    'integration' { @() }
    'full' { @() }
})
$memory = $null
try { $memory = [int64](Get-CimInstance Win32_ComputerSystem -ErrorAction Stop).TotalPhysicalMemory } catch { }
# Hosted runners of one image differ in processor, and with it in speed.
$processor = $null
try { $processor = "$(@(Get-CimInstance Win32_Processor -ErrorAction Stop)[0].Name)".Trim() } catch { }
$context = [ordered]@{
    configuration = $Configuration; suite = $Suite; coverage = $Coverage; reused_build = $reused
    generator = $Generator
    examples_enabled = $examplesEnabled
    build_parallelism = $BuildParallelism; test_parallelism = $TestParallelism
    time_limit_minutes = $TimeLimitMinutes
    deadline_utc = $(if ($deadline) { $deadline.ToString('o') } else { $null })
    build_targets = @($buildTargets)
    execution_environment = $(if ($env:GITHUB_ACTIONS -eq 'true') { 'github-actions' } else { 'local' })
    runner_image = $(if ($env:ImageOS) { "$env:ImageOS $env:ImageVersion" } else { $null })
    github_run = $(if ($env:GITHUB_RUN_ID) { "$env:GITHUB_RUN_ID/$env:GITHUB_RUN_ATTEMPT" } else { $null })
    logical_processors = [Environment]::ProcessorCount
    physical_memory_bytes = $memory
    processor = $processor
    operating_system = [Environment]::OSVersion.VersionString
    started_utc = $started.ToString('o'); source = $repo; build = $build
    # running until the script ends: completed, failed or time_limit.
    status = 'running'
    phases = $phases
}
function Write-Phases {
    $context | ConvertTo-Json -Depth 8 | Set-Content -Encoding utf8 $phasesPath
}
function Test-DeadlinePassed {
    return ($null -ne $deadline -and [datetime]::UtcNow -ge $deadline)
}
function Invoke-Phase([string]$Name, [string]$Program, [string[]]$Arguments) {
    $record = [ordered]@{ name = $Name; status = 'running'; command = $Program; arguments = $Arguments
        started_utc = [datetime]::UtcNow.ToString('o') }
    $phases.Add($record)
    if (Test-DeadlinePassed) {
        $record['status'] = 'time_limit'
        Write-Phases
        throw "$Name was not started: the $TimeLimitMinutes-minute limit has passed; see $artifacts"
    }
    # Written before the command, so a killed or cancelled job shows this phase.
    Write-Phases
    $watch = [Diagnostics.Stopwatch]::StartNew()
    # Each line reaches the log immediately, so a killed job keeps its output.
    $log = [IO.StreamWriter]::new((Join-Path $artifacts "$Name.log"), $false, [Text.UTF8Encoding]::new($false))
    $log.AutoFlush = $true
    # Windows PowerShell turns native stderr into ErrorRecords. Preserve those
    # as log lines and use the native exit code, including CTest's failure code.
    $savedPreference = $ErrorActionPreference
    try {
        $ErrorActionPreference = 'Continue'
        & $Program @Arguments 2>&1 | ForEach-Object { $line = "$_"; $log.WriteLine($line); $line }
        $nativeExit = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $savedPreference
        $watch.Stop()
        $log.Dispose()
    }
    $record['finished_utc'] = [datetime]::UtcNow.ToString('o')
    $record['seconds'] = $watch.Elapsed.TotalSeconds
    $record['exit_code'] = $nativeExit
    $record['status'] = if ($nativeExit -eq 0) { 'completed' } elseif (Test-DeadlinePassed) { 'time_limit' } else { 'failed' }
    Write-Phases
    if ($nativeExit -ne 0) { throw "$Name $($record['status']) with exit code $nativeExit; see $artifacts" }
}
# Summarizes JUnit so the cause of a failure is visible without opening logs.
function Add-TestResults {
    if (-not (Test-Path -LiteralPath $junitPath)) { return }
    $cases = @(([xml](Get-Content -Raw -LiteralPath $junitPath)).SelectNodes('//testcase'))
    $context['tests_recorded'] = $cases.Count
    $context['tests_failed'] = @($cases | Where-Object { $_.status -eq 'fail' } | ForEach-Object { $_.name })
    $context['slowest_tests'] = @($cases | Sort-Object { [double]$_.time } -Descending | Select-Object -First 10 |
        ForEach-Object { [ordered]@{ name = $_.name; seconds = [double]$_.time; status = $_.status } })
    if (Test-Path -LiteralPath $inventoryPath) {
        $selected = @(@((Get-Content -Raw -LiteralPath $inventoryPath | ConvertFrom-Json).tests) | ForEach-Object { $_.name })
        $context['tests_selected'] = $selected.Count
        # CTest omits tests it never started after the stop time.
        $context['tests_not_started'] = [math]::Max(0, $selected.Count - $cases.Count)
        # Disabled and skipped tests leave CTest's exit code at zero, so a
        # selected test counts as run only with a pass or fail result.
        $ran = @{}
        foreach ($case in $cases) { if ($case.status -in @('run', 'fail')) { $ran[$case.name] = $true } }
        $context['tests_not_run'] = @($selected | Where-Object { -not $ran.ContainsKey($_) })
    }
}
try {
    Get-Command cmake, ctest -ErrorAction Stop | Out-Null
    $context['cmake_version'] = @(& cmake --version)[0]
    $context['ctest_version'] = @(& ctest --version)[0]
    if (Get-Command git -ErrorAction SilentlyContinue) {
        $context['revision'] = & git -C $repo rev-parse HEAD
        $context['worktree_changes'] = @(& git -C $repo status --short)
    }
    $generatorArguments = @('-A', 'x64')
    if ($Generator -eq 'ninja') {
        $context['msvc_environment'] = & (Join-Path $PSScriptRoot 'import-msvc-environment.ps1')
        $context['ninja_version'] = "$(& ninja --version)".Trim()
        # An explicit cl, so another compiler earlier on PATH is never chosen.
        $generatorArguments = @('-G', 'Ninja', "-DCMAKE_BUILD_TYPE=$Configuration", '-DCMAKE_CXX_COMPILER=cl')
    }
    Invoke-Phase 'configure' 'cmake' (@('-S', $repo, '-B', $build) + $generatorArguments + @(
        '-DBUILD_TESTING=ON', '-DTESSERA_BUILD_TESTING=ON', "-DTESSERA_BUILD_EXAMPLES=$examplesEnabled",
        '-DTESSERA_BUILD_VULKAN=OFF', '-DTESSERA_BUILD_FONTS=OFF'))
    # The generator CMake used, with the compiler it found.
    $cache = Get-Content -LiteralPath (Join-Path $build 'CMakeCache.txt')
    foreach ($entry in @(@('cmake_generator', 'CMAKE_GENERATOR'), @('cxx_compiler', 'CMAKE_CXX_COMPILER'))) {
        $line = $cache | Where-Object { $_ -match "^$($entry[1]):[A-Z]+=" } | Select-Object -First 1
        if ($line) { $context[$entry[0]] = $line.Substring($line.IndexOf('=') + 1) }
    }
    # Before building: every configured test is a registered check of exactly
    # one suite, and Integration runs every hosted suite.
    $suiteCheck = Join-Path $PSScriptRoot 'check-ci-suites.ps1'
    $manifestPath = Join-Path $build "ci-suites/$Configuration.json"
    Copy-Item -LiteralPath $manifestPath -Destination (Join-Path $artifacts 'suites.json')
    & ctest --test-dir $build -C $Configuration --show-only=json-v1 |
        Set-Content -Encoding utf8 $completeInventoryPath
    if ($LASTEXITCODE -ne 0) { throw 'CTest inventory failed' }
    $workflows = Join-Path $repo '.github/workflows'
    $context['suite_tests'] = & $suiteCheck -InventoryPath $completeInventoryPath -ManifestPath $manifestPath `
        -WorkflowPath (Join-Path $workflows 'integration.yml') `
        -FullCoverageWorkflowPath @((Join-Path $workflows 'nightly.yml'), (Join-Path $workflows 'release.yml'))
    # The Visual Studio generator maps --parallel to MSBuild /m (projects at
    # once); the project sets no /MP, so each compiler process is serial.
    # Ninja maps it to -j: compiler and linker processes at once, across targets.
    $buildArguments = @('--build', $build, '--config', $Configuration, '--parallel', "$BuildParallelism")
    if ($buildTargets) { $buildArguments += @('--target') + $buildTargets }
    if ($Generator -eq 'visual-studio') {
        # Reusable MSBuild workers must not outlive the build.
        $buildArguments += @('--', '/nodeReuse:false')
    }
    Invoke-Phase 'build' 'cmake' $buildArguments
    # Independent suites select their suite_<name> label; legacy suites retain
    # their kind-label selections. Imports build isolated hosts serially;
    # integration leaves them to its consumer matrix. FetchContent is manual only.
    $selection = switch ($Suite) {
        'core' { @('-L', '^suite_core$') }
        'consumer' { @('-R', '^source_consumer_add_subdirectory$') }
        'examples' { @('-L', '^suite_examples$') }
        'inspector' { @('-L', '^suite_inspector$') }
        'fixtures' { @('-L', '^suite_fixtures$') }
        'pr' { @('-L', '^(contract|smoke)$') }
        'imports' { @('-L', '^(contract|smoke|import)$') }
        'integration' { @('-LE', '^import$') }
        default { @() }
    }
    if ($Coverage -eq 'representative') {
        # CTest keeps only the last -LE, so an existing exclusion is widened.
        $fullSelection = @($selection)
        $index = [array]::IndexOf($selection, '-LE')
        if ($index -ge 0) {
            $selection[$index + 1] = "($($selection[$index + 1]))|(^extended$)"
        } else {
            $selection += @('-LE', '^extended$')
        }
        # Recorded so every check left out here can be traced to the runs that keep it.
        $fullInventory = & ctest --test-dir $build -C $Configuration --show-only=json-v1 @fullSelection | Out-String
        if ($LASTEXITCODE -ne 0) { throw 'CTest inventory failed' }
        $context['extended_not_selected'] = @(@(($fullInventory | ConvertFrom-Json).tests) | ForEach-Object { $_.name })
    }
    & ctest --test-dir $build -C $Configuration --show-only=json-v1 @selection |
        Set-Content -Encoding utf8 $inventoryPath
    if ($LASTEXITCODE -ne 0) { throw 'CTest inventory failed' }
    if ($context.Contains('extended_not_selected')) {
        $selected = @{}
        foreach ($test in @((Get-Content -Raw -LiteralPath $inventoryPath | ConvertFrom-Json).tests)) { $selected[$test.name] = $true }
        $context['extended_not_selected'] = @($context['extended_not_selected'] | Where-Object { -not $selected.ContainsKey($_) })
    }
    # The build produced the program of every selected test.
    & $suiteCheck -InventoryPath $inventoryPath -ManifestPath $manifestPath -Built | Out-Null
    $testArguments = @('--test-dir', $build, '-C', $Configuration,
        '--output-on-failure', '--no-tests=error', '-j', "$TestParallelism",
        '--output-junit', $junitPath, '--output-log', (Join-Path $artifacts 'ctest.log'))
    if ($deadline) {
        # CTest parses a local time of day reliably but ignores zone suffixes.
        $testArguments += @('--stop-time', $deadline.ToLocalTime().ToString('HH:mm:ss', [Globalization.CultureInfo]::InvariantCulture))
    }
    Invoke-Phase 'test' 'ctest' ($testArguments + $selection)
    Add-TestResults
    $notRun = @(if ($context.Contains('tests_not_run')) { $context['tests_not_run'] })
    if ($notRun) {
        throw "$($notRun.Count) selected tests passed CTest without running: $($notRun -join ', ')"
    }
    $context['status'] = 'completed'
} catch {
    $last = if ($phases.Count -gt 0) { $phases[$phases.Count - 1] } else { $null }
    $context['status'] = if ($last -and $last['status'] -eq 'time_limit') { 'time_limit' } else { 'failed' }
    $context['error'] = "$_"
    throw
} finally {
    $costData = Join-Path $build 'Testing/Temporary/CTestCostData.txt'
    if ((Test-Path -LiteralPath $costData) -and ($phases | Where-Object { $_['name'] -eq 'test' })) {
        Copy-Item -LiteralPath $costData -Destination $artifacts
    }
    Add-TestResults
    $context['finished_utc'] = [datetime]::UtcNow.ToString('o')
    Write-Phases
    Write-Output "Core CI artifacts: $artifacts"
}
