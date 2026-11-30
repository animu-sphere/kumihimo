# Checks a `ctest --show-only=json-v1` inventory against the suite manifest
# that configure writes to <build>/ci-suites/<configuration>.json
# (cmake/testing/TestRegistration.cmake).
#
# For a complete inventory, taken before building: every test is a registered
# check carrying its kind label and exactly one suite_<name> label, the one it
# was registered with; a test carries the extended label exactly when it was
# marked extended; no test is disabled; every registered check is in the
# inventory; and every fixture a test requires is set up within its own suite,
# by a check that is not extended unless the requiring test is, so each suite
# runs alone with and without its extended checks. With -WorkflowPath, the
# Integration workflow must run every hosted suite in Debug and Release, and
# every consumers-suite host as its own job. Each -FullCoverageWorkflowPath
# must call the Integration workflow with full Debug coverage, and one of them
# must run on a schedule, so the checks Integration Debug leaves out still run
# in Debug. Returns the number of tests per suite.
#
# With -Built, the inventory is the selection taken after building the suite's
# target: CTest lists a test's command only once its program exists, so every
# selected test must list the program the manifest names for it.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$InventoryPath,
    [Parameter(Mandatory = $true)][string]$ManifestPath,
    [string]$WorkflowPath,
    [string[]]$FullCoverageWorkflowPath = @(),
    [switch]$Built
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$inventory = Get-Content -Raw -LiteralPath $InventoryPath | ConvertFrom-Json
if (-not $inventory.PSObject.Properties['tests']) { throw "$InventoryPath is not a CTest json-v1 inventory" }
$manifest = Get-Content -Raw -LiteralPath $ManifestPath | ConvertFrom-Json
if (-not $manifest.PSObject.Properties['kind'] -or $manifest.kind -cne 'kumihimoCiSuites') {
    throw "$ManifestPath is not a Kumihimo CI suite manifest"
}
$known = @($manifest.suites | ForEach-Object { $_.name })
$hosted = @($manifest.suites | Where-Object { $_.hosted } | ForEach-Object { $_.name })
$registered = @{}
foreach ($check in @($manifest.checks)) { $registered[$check.name] = $check }

function Get-TestProperty($Test, [string]$Name) {
    if (-not $Test.PSObject.Properties['properties']) { return @() }
    $property = @($Test.properties | Where-Object { $_.name -ceq $Name })
    if (-not $property) { return @() }
    return @($property[0].value)
}
function Get-Command0($Test) {
    if (-not $Test.PSObject.Properties['command'] -or -not @($Test.command)) { return $null }
    return @($Test.command)[0]
}
# Both sides come from CMake with forward slashes; Windows paths ignore case.
function Test-SameProgram([string]$Left, [string]$Right) {
    $a = [IO.Path]::GetFullPath($Left)
    $b = [IO.Path]::GetFullPath($Right)
    if ([IO.Path]::DirectorySeparatorChar -eq '\') { return $a -ieq $b }
    return $a -ceq $b
}

function Test-Extended([string]$Name) {
    if (-not $registered.ContainsKey($Name)) { return $false }
    $check = $registered[$Name]
    return [bool]($check.PSObject.Properties['extended'] -and $check.extended -eq $true)
}

$problems = New-Object 'System.Collections.Generic.List[string]'
$suiteOf = @{}
$counts = [ordered]@{}
foreach ($suite in $known) { $counts[$suite] = 0 }
foreach ($test in @($inventory.tests)) {
    $labels = @(Get-TestProperty $test 'LABELS')
    $suites = @($labels | Where-Object { $_ -clike 'suite_*' } | ForEach-Object { $_.Substring('suite_'.Length) })
    if ($suites.Count -ne 1) {
        $problems.Add("$($test.name) has $($suites.Count) suite labels ($($suites -join ', ')); it needs exactly one")
        continue
    }
    $suite = $suites[0]
    if ($suite -cnotin $known) {
        $problems.Add("$($test.name) belongs to unknown suite '$suite'")
        continue
    }
    if (-not $registered.ContainsKey($test.name)) {
        $problems.Add("$($test.name) is not in the suite manifest; register it with kumihimo_add_check or kumihimo_add_command_check")
        continue
    }
    $check = $registered[$test.name]
    if ($suite -cne $check.suite) {
        $problems.Add("$($test.name) is labelled suite_$suite but registered in suite $($check.suite)")
        continue
    }
    if ($check.kind -cnotin $labels) {
        $problems.Add("$($test.name) lost its kind label '$($check.kind)'")
    }
    $extended = $check.PSObject.Properties['extended'] -and $check.extended -eq $true
    if ($extended -and 'extended' -cnotin $labels) {
        $problems.Add("$($test.name) lost its extended label, so Integration Debug would run it")
    } elseif (-not $extended -and 'extended' -cin $labels) {
        $problems.Add("$($test.name) carries the extended label without kumihimo_mark_extended_checks")
    }
    if (@(Get-TestProperty $test 'DISABLED') -contains $true) {
        $problems.Add("$($test.name) is disabled, so no suite runs it")
    }
    $program = Get-Command0 $test
    if ($program) {
        if (-not (Test-SameProgram $program $check.program)) {
            $problems.Add("$($test.name) runs $program, not $($check.program) as registered")
        }
    } elseif ($Built) {
        $after = if ($check.target) { "building $($check.target)" } else { 'configure' }
        $problems.Add("$($test.name) cannot run: $($check.program) does not exist after $after")
    }
    $suiteOf[$test.name] = $suite
    $counts[$suite]++
}
if (-not $Built) {
    $listed = @{}
    foreach ($test in @($inventory.tests)) { $listed[$test.name] = $true }
    foreach ($name in $registered.Keys) {
        if (-not $listed.ContainsKey($name)) { $problems.Add("$name is registered but missing from the CTest inventory") }
    }
    $setups = @{}
    foreach ($test in @($inventory.tests)) {
        foreach ($fixture in @(Get-TestProperty $test 'FIXTURES_SETUP')) {
            if (-not $setups.ContainsKey($fixture)) { $setups[$fixture] = @() }
            $setups[$fixture] += $test.name
        }
    }
    foreach ($test in @($inventory.tests)) {
        if (-not $suiteOf.ContainsKey($test.name)) { continue }
        $suite = $suiteOf[$test.name]
        foreach ($fixture in @(Get-TestProperty $test 'FIXTURES_REQUIRED')) {
            $providers = @(if ($setups.ContainsKey($fixture)) { $setups[$fixture] })
            if (-not $providers) {
                $problems.Add("$($test.name) requires fixture '$fixture', which no test sets up")
            } elseif (-not @($providers | Where-Object { $suiteOf[$_] -ceq $suite })) {
                $problems.Add("$($test.name) in suite $suite requires fixture '$fixture', set up only by $($providers -join ', ') in another suite")
            } elseif (-not (Test-Extended $test.name) -and
                -not @($providers | Where-Object { $suiteOf[$_] -ceq $suite -and -not (Test-Extended $_) })) {
                # CTest would add the setup to a representative selection anyway.
                $problems.Add("$($test.name) requires fixture '$fixture', set up only by extended checks ($($providers -join ', '))")
            }
        }
    }
}
if ($WorkflowPath) {
    $workflow = Get-Content -Raw -LiteralPath $WorkflowPath
    function Get-MatrixValues([string]$Key) {
        $found = @([regex]::Matches($workflow, "(?m)^\s+${Key}:\s*\[([^\]]*)\]"))
        if ($found.Count -ne 1) {
            $problems.Add("$WorkflowPath needs exactly one '${Key}: [...]' matrix list, found $($found.Count)")
            return @()
        }
        return @($found[0].Groups[1].Value -split ',' | ForEach-Object { $_.Trim().Trim("'", '"') } | Where-Object { $_ })
    }
    # Consumers run through the driver in their own jobs, not as a suite job.
    $suiteJobs = @(Get-MatrixValues 'suite')
    foreach ($suite in $hosted) {
        if ($suite -ceq 'consumers') { continue }
        if ($suite -cnotin $suiteJobs) { $problems.Add("hosted suite $suite has no Integration job in $WorkflowPath") }
    }
    foreach ($suite in $suiteJobs) {
        if ($suite -cnotin $hosted -or $suite -ceq 'consumers') {
            $problems.Add("Integration suite job '$suite' in $WorkflowPath is not a hosted suite")
        }
    }
    $consumerJobs = @(Get-MatrixValues 'consumer')
    foreach ($test in @($inventory.tests)) {
        if (-not $suiteOf.ContainsKey($test.name) -or $suiteOf[$test.name] -cne 'consumers') { continue }
        $consumer = @(@($test.command) | Where-Object { $_ -clike '-DCONSUMER=*' } |
            ForEach-Object { $_.Substring('-DCONSUMER='.Length) })
        if ($consumer.Count -ne 1) {
            $problems.Add("$($test.name) names no single -DCONSUMER value")
        } elseif ($consumer[0] -cnotin $consumerJobs) {
            $problems.Add("$($test.name) builds consumer $($consumer[0]), which has no Integration job in $WorkflowPath")
        }
    }
    $configs = @([regex]::Matches($workflow, "(?m)^\s+config:\s*\[([^\]]*)\]"))
    if ($configs.Count -ne 2) { $problems.Add("$WorkflowPath needs a config list in the suite and consumer matrices, found $($configs.Count)") }
    foreach ($config in $configs) {
        $values = @($config.Groups[1].Value -split ',' | ForEach-Object { $_.Trim() })
        foreach ($required in @('Debug', 'Release')) {
            if ($required -cnotin $values) { $problems.Add("an Integration matrix in $WorkflowPath does not run $required") }
        }
    }
}
$scheduled = $false
foreach ($path in $FullCoverageWorkflowPath) {
    if (-not (Test-Path -LiteralPath $path)) {
        $problems.Add("full-coverage workflow $path does not exist")
        continue
    }
    $text = Get-Content -Raw -LiteralPath $path
    if ($text -notmatch '(?m)^\s+uses:\s*\./\.github/workflows/integration\.yml\s*$') {
        $problems.Add("$path does not call ./.github/workflows/integration.yml")
    }
    if ($text -notmatch '(?m)^\s+debug_coverage:\s*[''"]?full[''"]?\s*$') {
        $problems.Add("$path does not request debug_coverage: full")
    }
    if ($text -match '(?m)^\s+schedule:\s*$') { $scheduled = $true }
}
if ($FullCoverageWorkflowPath -and -not $scheduled) {
    $problems.Add("no full-coverage workflow ($($FullCoverageWorkflowPath -join ', ')) runs on a schedule")
}
if ($problems.Count -gt 0) {
    throw "CI suite inventory check failed for ${InventoryPath}:`n$($problems -join "`n")"
}
[pscustomobject]$counts
