[CmdletBinding()]
param()
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$checker = Join-Path $PSScriptRoot 'check-ci-suites.ps1'
$directory = Join-Path ([IO.Path]::GetTempPath()) "tessera-ci-suites-$([guid]::NewGuid().ToString('N'))"
New-Item -ItemType Directory -Path $directory | Out-Null
$cmake = 'C:/Program Files/CMake/bin/cmake.exe'
$script:cases = 0

function New-TestEntry([string]$Name, [string[]]$Labels, [string[]]$Setup = @(), [string[]]$Required = @(),
    [string[]]$Command = @("C:/build/Debug/$Name.exe"), [switch]$Disabled) {
    $properties = @()
    if ($Disabled) { $properties += [ordered]@{ name = 'DISABLED'; value = $true } }
    if ($Setup) { $properties += [ordered]@{ name = 'FIXTURES_SETUP'; value = @($Setup) } }
    if ($Required) { $properties += [ordered]@{ name = 'FIXTURES_REQUIRED'; value = @($Required) } }
    if ($Labels) { $properties += [ordered]@{ name = 'LABELS'; value = @($Labels) } }
    $entry = [ordered]@{ name = $Name }
    # CTest leaves out the command of a test whose program is not built yet.
    if ($Command) { $entry['command'] = @($Command) }
    if ($properties) { $entry['properties'] = $properties }
    return $entry
}
function New-Check([string]$Name, [string]$Kind, [string]$Suite, [string]$Program = "C:/build/Debug/$Name.exe") {
    $target = if ($Program -ceq $cmake) { $null } else { "tessera_${Name}" }
    return [ordered]@{ name = $Name; kind = $Kind; suite = $Suite; target = $target; program = $Program }
}
$suites = @(
    [ordered]@{ name = 'core'; target = 'tessera_suite_core'; hosted = $true },
    [ordered]@{ name = 'examples'; target = 'tessera_suite_examples'; hosted = $true },
    [ordered]@{ name = 'inspector'; target = 'tessera_suite_inspector'; hosted = $true },
    [ordered]@{ name = 'fixtures'; target = 'tessera_suite_fixtures'; hosted = $true },
    [ordered]@{ name = 'consumers'; target = $null; hosted = $true },
    [ordered]@{ name = 'native'; target = 'tessera_suite_native'; hosted = $false },
    [ordered]@{ name = 'vulkan'; target = 'tessera_suite_vulkan'; hosted = $false })
$consumerCommand = @($cmake, '-DCONFIG=Debug', '-DCONSUMER=core', '-P', 'C:/src/tests/cmake/run-consumer.cmake')
$validTests = @(
    (New-TestEntry 'stack' @('contract', 'suite_core')),
    (New-TestEntry 'snapshot_cli' @('contract', 'suite_core') -Setup @('bundle')),
    (New-TestEntry 'snapshot_cli_verify' @('contract', 'suite_core') -Required @('bundle')),
    (New-TestEntry 'hello_ui' @('smoke', 'suite_examples')),
    (New-TestEntry 'inspector_hierarchy.history' @('smoke', 'suite_inspector') -Command @()),
    (New-TestEntry 'settings' @('fixture', 'suite_fixtures')),
    (New-TestEntry 'source_consumer_add_subdirectory' @('import', 'suite_consumers') -Command $consumerCommand))
$validChecks = @(
    (New-Check 'stack' 'contract' 'core'),
    (New-Check 'snapshot_cli' 'contract' 'core'),
    (New-Check 'snapshot_cli_verify' 'contract' 'core'),
    (New-Check 'hello_ui' 'smoke' 'examples'),
    (New-Check 'inspector_hierarchy.history' 'smoke' 'inspector'),
    (New-Check 'settings' 'fixture' 'fixtures'),
    (New-Check 'source_consumer_add_subdirectory' 'import' 'consumers' $cmake))
$validWorkflow = @'
jobs:
  suite:
    strategy:
      matrix:
        suite: [core, examples, inspector, fixtures]
        config: [Debug, Release]
    steps:
      - env:
          SUITE: ${{ matrix.suite }}
  consumer:
    strategy:
      matrix:
        consumer: [core, 'first-app']
        config: [Debug, Release]
'@

function Invoke-Check([string]$Case, [object[]]$Tests, [object[]]$Checks = $validChecks, [string]$Workflow, [switch]$Built) {
    $script:cases++
    $inventory = Join-Path $directory "$Case.inventory.json"
    [ordered]@{ kind = 'ctestInfo'; version = [ordered]@{ major = 1; minor = 0 }; tests = @($Tests) } |
        ConvertTo-Json -Depth 8 | Set-Content -Encoding utf8 $inventory
    $manifest = Join-Path $directory "$Case.manifest.json"
    [ordered]@{ kind = 'tesseraCiSuites'; version = 1; configuration = 'Debug'; suites = $suites; checks = @($Checks) } |
        ConvertTo-Json -Depth 8 | Set-Content -Encoding utf8 $manifest
    $arguments = @{ InventoryPath = $inventory; ManifestPath = $manifest; Built = $Built }
    if ($Workflow) {
        $arguments['WorkflowPath'] = Join-Path $directory "$Case.workflow.yml"
        Set-Content -Encoding utf8 -LiteralPath $arguments['WorkflowPath'] -Value $Workflow
    }
    return & $checker @arguments
}
function Assert-Rejected([string]$Case, [scriptblock]$Check, [string]$Expected) {
    try {
        & $Check | Out-Null
    } catch {
        if (-not "$_".Contains($Expected)) { throw "${Case}: rejected with an unexpected message: $_" }
        return
    }
    throw "${Case}: an invalid inventory was accepted"
}
function Get-ValidTest([string]$Name) { return @($validTests | Where-Object { $_.name -ceq $Name })[0] }
function Get-OtherTests([string]$Name) { return @($validTests | Where-Object { $_.name -cne $Name }) }

try {
    $counts = Invoke-Check 'valid' $validTests -Workflow $validWorkflow
    if ($counts.core -ne 3 -or $counts.examples -ne 1 -or $counts.inspector -ne 1 -or
        $counts.fixtures -ne 1 -or $counts.native -ne 0 -or $counts.consumers -ne 1 -or $counts.vulkan -ne 0) {
        throw "valid: incorrect suite counts: $($counts | ConvertTo-Json -Compress)"
    }
    $empty = Invoke-Check 'empty' @() @()
    if ($empty.core -ne 0) { throw 'empty: an empty inventory must count no tests' }

    # Labels: exactly one known suite, the registered one, beside the kind.
    Assert-Rejected 'unlabelled' { Invoke-Check 'unlabelled' (@(Get-OtherTests 'stack') + (New-TestEntry 'stack' @())) } 'stack has 0 suite labels'
    Assert-Rejected 'kind-only' { Invoke-Check 'kind-only' (@(Get-OtherTests 'stack') + (New-TestEntry 'stack' @('contract'))) } 'stack has 0 suite labels'
    Assert-Rejected 'two-suites' { Invoke-Check 'two-suites' (@(Get-OtherTests 'stack') +
        (New-TestEntry 'stack' @('contract', 'suite_core', 'suite_examples'))) } 'stack has 2 suite labels'
    Assert-Rejected 'unknown-suite' { Invoke-Check 'unknown-suite' (@(Get-OtherTests 'stack') +
        (New-TestEntry 'stack' @('contract', 'suite_gpu'))) } "unknown suite 'gpu'"
    # Labels compare case-sensitively, as CTest's own label regex does in CI.
    Assert-Rejected 'suite-case' { Invoke-Check 'suite-case' (@(Get-OtherTests 'stack') +
        (New-TestEntry 'stack' @('contract', 'suite_Core'))) } "unknown suite 'Core'"
    Assert-Rejected 'relabelled' { Invoke-Check 'relabelled' (@(Get-OtherTests 'stack') +
        (New-TestEntry 'stack' @('contract', 'suite_examples'))) } 'stack is labelled suite_examples but registered in suite core'
    # A later set_tests_properties(LABELS ...) replaces the registered labels.
    Assert-Rejected 'lost-kind' { Invoke-Check 'lost-kind' (@(Get-OtherTests 'stack') +
        (New-TestEntry 'stack' @('slow', 'suite_core'))) } "stack lost its kind label 'contract'"

    # Registration: CTest and the manifest list the same checks.
    Assert-Rejected 'unregistered' { Invoke-Check 'unregistered' ($validTests +
        (New-TestEntry 'stray' @('contract', 'suite_core'))) } 'stray is not in the suite manifest'
    Assert-Rejected 'missing' { Invoke-Check 'missing' (Get-OtherTests 'hello_ui') } 'hello_ui is registered but missing from the CTest inventory'
    Assert-Rejected 'disabled' { Invoke-Check 'disabled' (@(Get-OtherTests 'stack') +
        (New-TestEntry 'stack' @('contract', 'suite_core') -Disabled)) } 'stack is disabled'
    Assert-Rejected 'other-program' { Invoke-Check 'other-program' (@(Get-OtherTests 'stack') +
        (New-TestEntry 'stack' @('contract', 'suite_core') -Command @('C:/build/Debug/grid.exe'))) } 'stack runs C:/build/Debug/grid.exe'
    # Paths differ only in case on Windows; the program is the same.
    if ([IO.Path]::DirectorySeparatorChar -eq '\') {
        Invoke-Check 'program-case' (@(Get-OtherTests 'stack') +
            (New-TestEntry 'stack' @('contract', 'suite_core') -Command @('c:/BUILD/Debug/stack.exe'))) | Out-Null
    }

    # Fixtures: every required fixture is set up inside the same suite.
    Assert-Rejected 'missing-setup' { Invoke-Check 'missing-setup' (Get-OtherTests 'snapshot_cli') } "fixture 'bundle', which no test sets up"
    Assert-Rejected 'cross-suite-setup' { Invoke-Check 'cross-suite-setup' ($validTests +
        (New-TestEntry 'inspector_hierarchy_invoke' @('smoke', 'suite_inspector') -Required @('bundle'))) `
        ($validChecks + (New-Check 'inspector_hierarchy_invoke' 'smoke' 'inspector')) } 'set up only by snapshot_cli in another suite'

    # After the build: a selection, each with the program the manifest names.
    $selection = @((Get-ValidTest 'stack'), (Get-ValidTest 'hello_ui'))
    Invoke-Check 'built' $selection -Built | Out-Null
    Assert-Rejected 'not-built' { Invoke-Check 'not-built' @((Get-ValidTest 'inspector_hierarchy.history')) -Built } `
        'inspector_hierarchy.history cannot run: C:/build/Debug/inspector_hierarchy.history.exe does not exist after building tessera_inspector_hierarchy.history'

    # Integration: every hosted suite and consumer runs in Debug and Release.
    Assert-Rejected 'suite-without-job' { Invoke-Check 'suite-without-job' $validTests -Workflow $validWorkflow.Replace(
        'suite: [core, examples, inspector, fixtures]', 'suite: [core, examples, fixtures]') } 'hosted suite inspector has no Integration job'
    Assert-Rejected 'opt-in-job' { Invoke-Check 'opt-in-job' $validTests -Workflow $validWorkflow.Replace(
        'inspector, fixtures]', 'inspector, fixtures, native]') } "Integration suite job 'native'"
    Assert-Rejected 'consumer-without-job' { Invoke-Check 'consumer-without-job' $validTests -Workflow $validWorkflow.Replace(
        "consumer: [core, 'first-app']", "consumer: ['first-app']") } 'builds consumer core, which has no Integration job'
    Assert-Rejected 'release-only' { Invoke-Check 'release-only' $validTests -Workflow $validWorkflow.Replace(
        'config: [Debug, Release]', 'config: [Release]') } 'does not run Debug'
    Assert-Rejected 'no-matrix' { Invoke-Check 'no-matrix' $validTests -Workflow 'jobs: {}' } "exactly one 'suite: [...]' matrix list, found 0"

    $notInventory = Join-Path $directory 'not-inventory.json'
    '{"kind":"codemodel"}' | Set-Content -Encoding utf8 $notInventory
    $manifest = Join-Path $directory 'valid.manifest.json'
    Assert-Rejected 'not-inventory' { & $checker -InventoryPath $notInventory -ManifestPath $manifest } 'is not a CTest json-v1 inventory'
    $inventory = Join-Path $directory 'valid.inventory.json'
    Assert-Rejected 'not-manifest' { & $checker -InventoryPath $inventory -ManifestPath $notInventory } 'is not a Tessera CI suite manifest'
} finally {
    Remove-Item -LiteralPath $directory -Recurse -Force -ErrorAction SilentlyContinue
}
$script:cases += 2
Write-Output "CI suite inventory checks passed: $script:cases cases."
