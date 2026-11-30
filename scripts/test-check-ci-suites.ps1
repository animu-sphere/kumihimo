[CmdletBinding()]
param()
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$checker = Join-Path $PSScriptRoot 'check-ci-suites.ps1'
$directory = Join-Path ([IO.Path]::GetTempPath()) "tessera-ci-suites-$([guid]::NewGuid().ToString('N'))"
New-Item -ItemType Directory -Path $directory | Out-Null

function New-TestEntry([string]$Name, [string[]]$Labels, [string[]]$Setup = @(), [string[]]$Required = @()) {
    $properties = @()
    if ($Labels) { $properties += [ordered]@{ name = 'LABELS'; value = @($Labels) } }
    if ($Setup) { $properties += [ordered]@{ name = 'FIXTURES_SETUP'; value = @($Setup) } }
    if ($Required) { $properties += [ordered]@{ name = 'FIXTURES_REQUIRED'; value = @($Required) } }
    $entry = [ordered]@{ name = $Name; command = @("C:/build/$Name.exe") }
    if ($properties) { $entry['properties'] = $properties }
    return $entry
}
function Invoke-Check([string]$Case, [object[]]$Tests) {
    $path = Join-Path $directory "$Case.json"
    [ordered]@{ kind = 'ctestInfo'; version = [ordered]@{ major = 1; minor = 0 }; tests = @($Tests) } |
        ConvertTo-Json -Depth 8 | Set-Content -Encoding utf8 $path
    return & $checker -InventoryPath $path
}
function Assert-Rejected([string]$Case, [object[]]$Tests, [string]$Expected) {
    try {
        Invoke-Check $Case $Tests | Out-Null
    } catch {
        if ("$_" -notlike "*$Expected*") { throw "${Case}: rejected with an unexpected message: $_" }
        return
    }
    throw "${Case}: an invalid inventory was accepted"
}

try {
    $counts = Invoke-Check 'valid' @(
        (New-TestEntry 'stack' @('contract', 'suite_core')),
        (New-TestEntry 'snapshot_cli' @('contract', 'suite_core') -Setup @('bundle')),
        (New-TestEntry 'snapshot_cli_verify' @('contract', 'suite_core') -Required @('bundle')),
        (New-TestEntry 'hello_ui' @('smoke', 'suite_examples')),
        (New-TestEntry 'inspector_hierarchy.history' @('smoke', 'suite_inspector')),
        (New-TestEntry 'settings' @('fixture', 'suite_fixtures')),
        (New-TestEntry 'source_consumer_add_subdirectory' @('import', 'suite_consumers')))
    if ($counts.core -ne 3 -or $counts.examples -ne 1 -or $counts.inspector -ne 1 -or
        $counts.fixtures -ne 1 -or $counts.native -ne 0 -or $counts.consumers -ne 1) {
        throw "valid: incorrect suite counts: $($counts | ConvertTo-Json -Compress)"
    }
    $empty = Invoke-Check 'empty' @()
    if ($empty.core -ne 0) { throw 'empty: an empty inventory must count no tests' }

    Assert-Rejected 'unlabelled' @((New-TestEntry 'vulkan' @())) 'vulkan has 0 suite labels'
    Assert-Rejected 'kind-only' @((New-TestEntry 'stack' @('contract'))) 'stack has 0 suite labels'
    Assert-Rejected 'two-suites' @((New-TestEntry 'stack' @('suite_core', 'suite_examples'))) 'stack has 2 suite labels'
    Assert-Rejected 'unknown-suite' @((New-TestEntry 'stack' @('suite_gpu'))) "unknown suite 'gpu'"
    # Labels compare case-sensitively, as CTest's own label regex does in CI.
    Assert-Rejected 'suite-case' @((New-TestEntry 'stack' @('suite_Core'))) "unknown suite 'Core'"
    Assert-Rejected 'missing-setup' @(
        (New-TestEntry 'snapshot_cli_verify' @('suite_core') -Required @('bundle'))) "fixture 'bundle', which no test sets up"
    Assert-Rejected 'cross-suite-setup' @(
        (New-TestEntry 'snapshot_cli' @('suite_core') -Setup @('bundle')),
        (New-TestEntry 'inspector_hierarchy_invoke' @('suite_inspector') -Required @('bundle'))) 'set up only by snapshot_cli in another suite'
    $notInventory = Join-Path $directory 'not-inventory.json'
    '{"kind":"codemodel"}' | Set-Content -Encoding utf8 $notInventory
    try { & $checker -InventoryPath $notInventory | Out-Null; $accepted = $true } catch { $accepted = $false }
    if ($accepted) { throw 'not-inventory: a file without tests was accepted' }
} finally {
    Remove-Item -LiteralPath $directory -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Output 'CI suite inventory checks passed: 10 cases.'
