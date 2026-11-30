# Checks a complete `ctest --show-only=json-v1` inventory: every test carries
# exactly one known suite_<name> label, and every fixture a test requires is set
# up by a test of the same suite, so each suite runs alone. Returns the number
# of tests per suite.
[CmdletBinding()]
param([Parameter(Mandatory = $true)][string]$InventoryPath)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
# Matches TESSERA_CI_SUITES in cmake/TesseraTesting.cmake, plus the
# independent source consumers registered in tests/cmake/register.cmake.
$known = @('core', 'examples', 'inspector', 'fixtures', 'native', 'consumers')
$inventory = Get-Content -Raw -LiteralPath $InventoryPath | ConvertFrom-Json
if (-not $inventory.PSObject.Properties['tests']) { throw "$InventoryPath is not a CTest json-v1 inventory" }
function Get-TestProperty($Test, [string]$Name) {
    if (-not $Test.PSObject.Properties['properties']) { return @() }
    $property = @($Test.properties | Where-Object { $_.name -ceq $Name })
    if (-not $property) { return @() }
    return @($property[0].value)
}
$problems = New-Object 'System.Collections.Generic.List[string]'
$suiteOf = @{}
$counts = [ordered]@{}
foreach ($suite in $known) { $counts[$suite] = 0 }
foreach ($test in @($inventory.tests)) {
    $suites = @(Get-TestProperty $test 'LABELS' | Where-Object { $_ -clike 'suite_*' } |
        ForEach-Object { $_.Substring('suite_'.Length) })
    if ($suites.Count -ne 1) {
        $problems.Add("$($test.name) has $($suites.Count) suite labels ($($suites -join ', ')); it needs exactly one")
        continue
    }
    if ($suites[0] -cnotin $known) {
        $problems.Add("$($test.name) belongs to unknown suite '$($suites[0])'")
        continue
    }
    $suiteOf[$test.name] = $suites[0]
    $counts[$suites[0]]++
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
        }
    }
}
if ($problems.Count -gt 0) {
    throw "CI suite inventory check failed for ${InventoryPath}:`n$($problems -join "`n")"
}
[pscustomobject]$counts
