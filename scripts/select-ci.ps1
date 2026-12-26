# PR builds never enable examples. API/build/unknown changes add only the
# minimal independent core consumer; example verification belongs to integration.
# VERSION needs no build here: the metadata job checks it against the changelog,
# and integration and the release build and import that version.
[CmdletBinding()]
param([AllowEmptyCollection()][string[]]$Paths = @())
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$docs = '^(?:.+\.md|docs/.+|\.github/ISSUE_TEMPLATE/.+|scripts/(?:test-)?check-docs\.ps1|LICENSE|VERSION)$'
$source = '^(?:(?:src|include|examples|backends|modules|tools)/.+\.(?:cpp|hpp|json)|tests/(?!cmake/).+\.(?:cpp|hpp|json))$'
$runCore = $Paths.Count -eq 0
$runImport = $Paths.Count -eq 0
foreach ($path in $Paths) {
    if ($path -cmatch $docs) { continue }
    $runCore = $true
    if ($path -cmatch '^include/' -or $path -cnotmatch $source) {
        $runImport = $true
    }
}
[pscustomobject]@{
    RunCore = $runCore
    Suite = 'core'
    RunImport = $runImport
}
