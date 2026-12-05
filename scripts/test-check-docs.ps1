# Fixture checks for check-docs.ps1: one passing tree and one failure per rule.
[CmdletBinding()]
param()
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$checker = Join-Path $PSScriptRoot 'check-docs.ps1'
$base = Join-Path ([IO.Path]::GetTempPath()) "kumihimo-check-docs-$([guid]::NewGuid().ToString('N'))"
$script:cases = 0

function Write-Tree([string]$Directory, [hashtable]$Files) {
    foreach ($path in $Files.Keys) {
        $full = Join-Path $Directory $path
        New-Item -ItemType Directory -Force -Path (Split-Path $full) | Out-Null
        [IO.File]::WriteAllText($full, $Files[$path].Replace("`r`n", "`n"))
    }
}
function Test-Tree([string]$Name, [hashtable]$Files, [int]$Status, [string[]]$Expected = @(), [switch]$Duplicates) {
    $directory = Join-Path $base $Name
    Write-Tree $directory $Files
    $arguments = @{ Root = $directory }
    if ($Duplicates) { $arguments['Duplicates'] = $true }
    $output = @(& $checker @arguments) -join "`n"
    $actual = $LASTEXITCODE
    if ($actual -ne $Status) { throw "${Name}: expected exit $Status, got $actual`n$output" }
    foreach ($text in $Expected) {
        if (-not $output.Contains($text)) { throw "${Name}: missing '$text' in`n$output" }
    }
    $script:cases++
}

$valid = @{
    'START.md' = @'
# Project

See the [guide](docs/guide.md#first-steps), [the API][api], [Folder][] and the [docs](docs/README.md).
`[ignored](missing.md)` stays code. Value `a[i][j]` and a[i][j] are not references.

[api]: docs/guide.md#api-a--b
[folder]: docs/
'@
    'docs/README.md' = @'
# Docs

[Guide](guide.md) · [Duplicate heading](guide.md#usage-1) · [Explicit ID](guide.md#legacy-anchor)
'@
    'docs/guide.md' = @'
# Guide

## First steps

## API: a & b

## Usage

## Usage

<a id="legacy-anchor"></a>

```markdown
[not a link](nowhere.md)
```

[Top](#guide) · [Back](../START.md)
'@
}
try {
    Test-Tree 'valid' $valid 0 @('Documentation checks passed: 3 Markdown files')

    $broken = $valid.Clone()
    $broken['docs/guide.md'] = $valid['docs/guide.md'] + "`n[Gone](gone.md) · [Bad anchor](#missing)`n"
    Test-Tree 'missing-target' $broken 1 @("docs/guide.md:18: missing link 'gone.md'",
        "docs/guide.md:18: missing Markdown heading '#missing'")

    $case = $valid.Clone()
    $case['docs/README.md'] = "# Docs`n`n[Guide](Guide.md)`n"
    Test-Tree 'case-mismatch' $case 1 @("link case differs from the tracked path 'Guide.md' (docs/guide.md)",
        "unreachable document 'guide.md'")

    $reference = $valid.Clone()
    $reference['START.md'] = "# Project`n`n[Docs][index] and [Other][missing].`n`n[index]: docs/README.md#nowhere`n"
    Test-Tree 'reference' $reference 1 @("START.md:3: undefined link reference '[missing]'",
        "START.md:5: missing Markdown heading 'docs/README.md#nowhere'")

    $fence = $valid.Clone()
    $fence['docs/guide.md'] = "# Guide`n`n" + '```text' + "`nunterminated`n"
    Test-Tree 'fence' $fence 1 @('docs/guide.md: unclosed code fence')

    $outside = $valid.Clone()
    $outside['docs/README.md'] = "# Docs`n`n[Guide](guide.md) [Root](/START.md) [Up](../../x.md) [Drive](C:/x.md)`n"
    Test-Tree 'nonportable' $outside 1 @("nonportable local link '/START.md'", "link leaves the repository '../../x.md'",
        "nonportable local link 'C:/x.md'")

    $architecture = $valid.Clone()
    $architecture['docs/architecture/a.md'] = "# A`n`n## Contract`n"
    $architecture['docs/README.md'] = $valid['docs/README.md'] + "`n[A](architecture/a.md)`n"
    Test-Tree 'architecture' $architecture 1 @('docs/architecture/a.md: architecture must state core invariants')

    $agents = $valid.Clone()
    $agents['AGENTS.md'] = "# Agents`n`n[Docs](docs/README.md)`n"
    Test-Tree 'ownership' $agents 1 @("AGENTS.md: missing ownership link 'docs/README.md#update-the-owner'")

    $repeated = 'This sentence is long enough to be reported as repeated text between two separate documents here.'
    $copies = $valid.Clone()
    $copies['docs/guide.md'] = $valid['docs/guide.md'] + "`n`n$repeated`n"
    $copies['docs/README.md'] = $valid['docs/README.md'] + "`n`n$repeated`n"
    Test-Tree 'duplicates' $copies 0 @('1 repeated sentence(s)', 'docs/guide.md:19 (#usage-1)', 'docs/README.md:5 (#docs)') -Duplicates
} finally {
    Remove-Item -LiteralPath $base -Recurse -Force -ErrorAction SilentlyContinue
}
Write-Output "Documentation checker fixtures passed: $script:cases case(s)."
