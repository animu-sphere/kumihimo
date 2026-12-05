# Local Markdown structure and ownership checks; no runtime/toolchain dependencies.
# Checks every Markdown file that Git tracks or would track (or every file under
# -Root outside a Git work tree). -Duplicates adds an advisory report of repeated
# and similar text; it never changes the exit status.
[CmdletBinding()]
param(
    [string]$Root = '',
    [switch]$Duplicates,
    [ValidateRange(1, 1000)][int]$DuplicateLimit = 40
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ($Root -eq '') { $Root = Join-Path $PSScriptRoot '..' }
$repoRoot = [IO.Path]::GetFullPath($Root).TrimEnd('\', '/')
$issues = New-Object 'System.Collections.Generic.List[string]'

# Repository paths, relative with forward slashes. Ordinal lookups catch links
# whose case differs from the tracked path, which work on Windows only.
function Get-RepositoryPaths {
    $git = Get-Command git -ErrorAction SilentlyContinue
    if ($git) {
        # Windows PowerShell turns redirected native stderr into errors under 'Stop'.
        $preference = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        try { $top = & git -C $repoRoot rev-parse --show-toplevel 2>$null }
        finally { $ErrorActionPreference = $preference }
        if ($LASTEXITCODE -eq 0 -and $top -and
            [IO.Path]::GetFullPath($top).TrimEnd('\', '/') -eq $repoRoot) {
            $encoding = [Console]::OutputEncoding
            try {
                [Console]::OutputEncoding = New-Object System.Text.UTF8Encoding $false
                $listed = & git -C $repoRoot -c core.quotepath=off ls-files -z --cached --others --exclude-standard
                if ($LASTEXITCODE -ne 0) { throw 'git ls-files failed' }
            } finally { [Console]::OutputEncoding = $encoding }
            return @(($listed -join "`0").Split([char]0) | Where-Object { $_ -ne '' } |
                Where-Object { Test-Path -LiteralPath (Join-Path $repoRoot $_) -PathType Leaf })
        }
    }
    $skip = '(?:^|/)(?:\.git|build|out)(?:/|$)'
    return @(Get-ChildItem -LiteralPath $repoRoot -File -Recurse -Force | ForEach-Object {
            $_.FullName.Substring($repoRoot.Length + 1).Replace('\', '/')
        } | Where-Object { $_ -notmatch $skip })
}

$known = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)
$knownFolded = New-Object 'System.Collections.Generic.Dictionary[string,string]' ([StringComparer]::OrdinalIgnoreCase)
$documentPaths = New-Object 'System.Collections.Generic.List[string]'
foreach ($path in (Get-RepositoryPaths | Sort-Object)) {
    $entry = $path
    while ($entry -ne '') {
        if (-not $known.Add($entry)) { break }
        if (-not $knownFolded.ContainsKey($entry)) { $knownFolded[$entry] = $entry }
        $slash = $entry.LastIndexOf('/')
        $entry = if ($slash -lt 0) { '' } else { $entry.Substring(0, $slash) }
    }
    if ($path -match '(?i)\.md$') { $documentPaths.Add($path) }
}

function Get-HeadingSlug([string]$Text) {
    # GitHub fragments: rendered text, lowercase, punctuation removed, spaces to hyphens.
    $slug = [regex]::Replace($Text, '!?\[([^\]]*)\]\([^)]*\)', '$1')
    $slug = [regex]::Replace($slug, '<[^>]+>', '')
    $slug = $slug.ToLowerInvariant()
    $slug = [regex]::Replace($slug, '[^\p{L}\p{M}\p{N}_\-\s]', '')
    return [regex]::Replace($slug, '\s', '-')
}
function Get-ReferenceLabel([string]$Label) {
    return [regex]::Replace($Label.Trim(), '\s+', ' ').ToLowerInvariant()
}

# Pass 1: visible lines (outside fences), anchors and reference definitions.
$visibleLines = @{}
$anchors = @{}
$definitions = @{}
foreach ($relative in $documentPaths) {
    $lines = [IO.File]::ReadAllLines((Join-Path $repoRoot $relative))
    $visible = New-Object 'string[]' $lines.Length
    $headings = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)
    $labels = @{}
    $counts = @{}
    $fenceCharacter = ''
    $fenceLength = 0
    for ($index = 0; $index -lt $lines.Length; $index++) {
        $line = $lines[$index]
        $visible[$index] = ''
        $fence = [regex]::Match($line, '^\s{0,3}(`{3,}|~{3,})(.*)$')
        if ($fence.Success) {
            $marker = $fence.Groups[1].Value
            if ($fenceLength -eq 0) {
                $fenceCharacter = $marker.Substring(0, 1)
                $fenceLength = $marker.Length
            } elseif ($marker.StartsWith($fenceCharacter) -and $marker.Length -ge $fenceLength -and
                      [string]::IsNullOrWhiteSpace($fence.Groups[2].Value)) {
                $fenceLength = 0
            }
            continue
        }
        if ($fenceLength -ne 0) { continue }
        $visible[$index] = $line
        $heading = [regex]::Match($line, '^#{1,6}\s+(.+?)\s*#*\s*$')
        if ($heading.Success) {
            $base = Get-HeadingSlug $heading.Groups[1].Value
            $slug = $base
            if ($counts.ContainsKey($base)) {
                $counts[$base]++
                $slug = $base + '-' + $counts[$base]
            } else { $counts[$base] = 0 }
            [void]$headings.Add($slug)
        }
        foreach ($id in [regex]::Matches($line, '<[a-zA-Z][^>]*?\s(?:id|name)\s*=\s*"([^"]+)"')) {
            [void]$headings.Add($id.Groups[1].Value)
        }
        $definition = [regex]::Match($line, '^\s{0,3}\[([^\]\r\n]+)\]:\s*(<[^>]+>|\S+)')
        if ($definition.Success) {
            $labels[(Get-ReferenceLabel $definition.Groups[1].Value)] = @{
                Target = $definition.Groups[2].Value.Trim('<', '>'); Line = $index + 1 }
        }
    }
    if ($fenceLength -ne 0) { $issues.Add("${relative}: unclosed code fence") }
    $visibleLines[$relative] = $visible
    $anchors[$relative] = $headings
    $definitions[$relative] = $labels
    $body = $visible -join "`n"
    if ($relative -match '^docs/architecture/' -and $body -notmatch '(?m)^## Core invariants$') {
        $issues.Add("${relative}: architecture must state core invariants")
    }
    if ($body -match '(?i)docs/design/|(?<![\w/])(?:\.\./)*design/[a-z][a-z-]*\.md') {
        $issues.Add("${relative}: obsolete design path; use the canonical architecture, proposal, integration or product owner")
    }
}

# Pass 2: inline and reference links.
$linkCount = 0
$documentLinks = @{}
function Test-LocalLink([string]$Relative, [int]$Line, [string]$Target) {
    $location = "${Relative}:${Line}"
    if ($Target -match '^[a-zA-Z]:[\\/]') {
        $issues.Add("${location}: nonportable local link '$Target'")
        return
    }
    if ($Target -match '^[a-zA-Z][a-zA-Z0-9+.-]*:' -or $Target.StartsWith('//')) { return }
    $script:linkCount++
    $parts = $Target -split '#', 2
    $path = [Uri]::UnescapeDataString($parts[0])
    if ($path -match '^[\\/]' -or [IO.Path]::IsPathRooted($path)) {
        $issues.Add("${location}: nonportable local link '$Target'")
        return
    }
    $directory = [IO.Path]::GetDirectoryName((Join-Path $repoRoot $Relative))
    $resolved = if ($path -eq '') { Join-Path $repoRoot $Relative } else { Join-Path $directory $path }
    $resolved = [IO.Path]::GetFullPath($resolved).TrimEnd('\', '/')
    if ($resolved -eq $repoRoot) { $path = '' }
    elseif ($resolved.StartsWith($repoRoot + [IO.Path]::DirectorySeparatorChar, [StringComparison]::Ordinal)) {
        $path = $resolved.Substring($repoRoot.Length + 1).Replace('\', '/')
    } else {
        $issues.Add("${location}: link leaves the repository '$Target'")
        return
    }
    if ($path -ne '' -and -not $known.Contains($path)) {
        $actual = $null
        if ($knownFolded.TryGetValue($path, [ref]$actual)) {
            $issues.Add("${location}: link case differs from the tracked path '$Target' ($actual)")
        } elseif (Test-Path -LiteralPath $resolved) {
            $issues.Add("${location}: link to an untracked or ignored path '$Target'")
        } else {
            $issues.Add("${location}: missing link '$Target'")
        }
        return
    }
    if ($anchors.ContainsKey($path)) { $documentLinks[$Relative].Add($path) }
    if ($parts.Length -eq 2 -and $parts[1] -ne '') {
        $fragment = [Uri]::UnescapeDataString($parts[1])
        if (-not $anchors.ContainsKey($path) -or -not $anchors[$path].Contains($fragment)) {
            $issues.Add("${location}: missing Markdown heading '$Target'")
        }
    }
}
foreach ($relative in $documentPaths) {
    $documentLinks[$relative] = New-Object 'System.Collections.Generic.List[string]'
    $visible = $visibleLines[$relative]
    for ($index = 0; $index -lt $visible.Length; $index++) {
        $text = [regex]::Replace($visible[$index], '`+[^`\r\n]*`+', '')
        if ($text -eq '') { continue }
        $inline = [regex]::Matches($text, '\[[^\]\r\n]*\]\((?<target><[^>]+>|[^\s)]+)(?:\s+"[^"]*")?\)')
        foreach ($link in $inline) {
            Test-LocalLink $relative ($index + 1) $link.Groups['target'].Value.Trim('<', '>')
        }
        $uses = [regex]::Matches($text, '(?<![\w\]])\[(?<text>[^\]\r\n]+)\]\[(?<label>[^\]\r\n]*)\]')
        foreach ($use in $uses) {
            $label = $use.Groups['label'].Value
            if ($label -eq '') { $label = $use.Groups['text'].Value }
            if (-not $definitions[$relative].ContainsKey((Get-ReferenceLabel $label))) {
                $issues.Add("${relative}:$($index + 1): undefined link reference '[$label]'")
            }
        }
    }
    foreach ($definition in $definitions[$relative].Values) {
        Test-LocalLink $relative $definition.Line $definition.Target
    }
}

# Ownership rules for the repository's documentation tree.
$index = 'docs/README.md'
if ($anchors.ContainsKey($index)) {
    $reachable = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)
    $pending = New-Object 'System.Collections.Generic.Queue[string]'
    $pending.Enqueue($index)
    while ($pending.Count -gt 0) {
        $path = $pending.Dequeue()
        if (-not $reachable.Add($path)) { continue }
        foreach ($target in $documentLinks[$path]) { $pending.Enqueue($target) }
    }
    foreach ($relative in $documentPaths) {
        if ($relative.StartsWith('docs/') -and $relative -ne $index -and -not $reachable.Contains($relative)) {
            $issues.Add("${index}: unreachable document '$($relative.Substring(5))'")
        }
    }
}
$requiredLinks = @{
    'README.md' = @('docs/README.md', 'docs/reference/support-matrix.md', 'docs/roadmap/current.md')
    'AGENTS.md' = @('docs/README.md#update-the-owner')
    'CONTRIBUTING.md' = @('docs/README.md#update-the-owner')
    'docs/roadmap/current.md' = @('../reference/support-matrix.md', '../../CHANGELOG.md', 'backlog.md')
    'docs/roadmap/backlog.md' = @('current.md', '../reference/support-matrix.md')
}
foreach ($relative in $requiredLinks.Keys) {
    if (-not $visibleLines.ContainsKey($relative)) { continue }
    $body = $visibleLines[$relative] -join "`n"
    foreach ($target in $requiredLinks[$relative]) {
        if (-not $body.Contains('](' + $target + ')')) { $issues.Add("${relative}: missing ownership link '$target'") }
    }
}

# Advisory: repeated sentences and similar paragraphs, table cells or list items.
function Write-DuplicateReport {
    $units = New-Object 'System.Collections.Generic.List[object]'
    foreach ($relative in $documentPaths) {
        $visible = $visibleLines[$relative]
        $section = ''
        $sections = @{}
        $paragraph = ''
        $start = 0
        for ($index = 0; $index -le $visible.Length; $index++) {
            $line = if ($index -lt $visible.Length) { $visible[$index] } else { '' }
            $heading = [regex]::Match($line, '^#{1,6}\s+(.+?)\s*#*\s*$')
            $item = $line -match '^\s*(?:[-*+]|\d+\.)\s'
            $row = $line -match '^\s*\|'
            if ($paragraph -ne '' -and ($line.Trim() -eq '' -or $heading.Success -or $item -or $row)) {
                $units.Add(@{ Path = $relative; Line = $start; Section = $section; Text = $paragraph })
                $paragraph = ''
            }
            if ($heading.Success) {
                $section = Get-HeadingSlug $heading.Groups[1].Value
                if ($sections.ContainsKey($section)) { $sections[$section]++; $section += '-' + $sections[$section] }
                else { $sections[$section] = 0 }
                continue
            }
            if ($row) {
                if ($line -match '^\s*\|[\s:|-]+\|\s*$') { continue }
                foreach ($cell in $line.Trim().Trim('|').Split('|')) {
                    $units.Add(@{ Path = $relative; Line = $index + 1; Section = $section; Text = $cell })
                }
                continue
            }
            if ($line.Trim() -eq '') { continue }
            if ($paragraph -eq '') { $start = $index + 1; $paragraph = $line } else { $paragraph += ' ' + $line }
        }
    }
    $sentences = @{}
    $shingles = @{}
    $prepared = New-Object 'System.Collections.Generic.List[object]'
    foreach ($unit in $units) {
        $text = [regex]::Replace($unit.Text, '\]\([^)]*\)', ']')
        $text = [regex]::Replace($text, '^\s*(?:[-*+]|\d+\.)\s+', '')
        $text = [regex]::Replace($text, '[`*_\[\]#>|]', ' ')
        $text = [regex]::Replace($text, '\s+', ' ').Trim().ToLowerInvariant()
        foreach ($sentence in [regex]::Split($text, '(?<=[.;!?])\s+')) {
            if ($sentence.Length -lt 80) { continue }
            if (-not $sentences.ContainsKey($sentence)) { $sentences[$sentence] = New-Object 'System.Collections.Generic.List[object]' }
            $sentences[$sentence].Add($unit)
        }
        $words = $text.Split(' ')
        if ($words.Length -lt 25) { continue }
        $set = New-Object 'System.Collections.Generic.HashSet[string]' ([StringComparer]::Ordinal)
        for ($i = 0; $i + 5 -le $words.Length; $i++) { [void]$set.Add(($words[$i..($i + 4)] -join ' ')) }
        $id = $prepared.Count
        $prepared.Add(@{ Unit = $unit; Text = $text; Set = $set })
        foreach ($shingle in $set) {
            if (-not $shingles.ContainsKey($shingle)) { $shingles[$shingle] = New-Object 'System.Collections.Generic.List[int]' }
            $shingles[$shingle].Add($id)
        }
    }
    function Format-Location($Unit) {
        $anchor = if ($Unit.Section -ne '') { " (#$($Unit.Section))" } else { '' }
        return "$($Unit.Path):$($Unit.Line)$anchor"
    }
    $exact = @($sentences.GetEnumerator() | Where-Object {
            @($_.Value | ForEach-Object { "$($_.Path):$($_.Line)" } | Select-Object -Unique).Count -gt 1
        } | Sort-Object { $_.Key.Length } -Descending)
    $shared = @{}
    foreach ($list in $shingles.Values) {
        if ($list.Count -lt 2 -or $list.Count -gt 30) { continue }
        for ($a = 0; $a -lt $list.Count; $a++) {
            for ($b = $a + 1; $b -lt $list.Count; $b++) {
                if ($list[$a] -eq $list[$b]) { continue }
                $key = "$($list[$a]),$($list[$b])"
                $shared[$key] = 1 + $(if ($shared.ContainsKey($key)) { $shared[$key] } else { 0 })
            }
        }
    }
    $similar = New-Object 'System.Collections.Generic.List[object]'
    foreach ($pair in $shared.GetEnumerator()) {
        $ids = $pair.Key.Split(',')
        $left = $prepared[[int]$ids[0]]
        $right = $prepared[[int]$ids[1]]
        if ($left.Text -eq $right.Text) { continue }
        $score = $pair.Value / ($left.Set.Count + $right.Set.Count - $pair.Value)
        if ($score -ge 0.5) { $similar.Add(@{ Score = $score; Left = $left.Unit; Right = $right.Unit }) }
    }
    $similar = @($similar | Sort-Object { $_.Score } -Descending)
    Write-Output ("Advisory duplicate report: {0} repeated sentence(s), {1} similar passage pair(s); showing up to {2} of each." -f $exact.Count, $similar.Count, $DuplicateLimit)
    foreach ($group in ($exact | Select-Object -First $DuplicateLimit)) {
        $text = $group.Key
        if ($text.Length -gt 120) { $text = $text.Substring(0, 117) + '...' }
        Write-Output "  repeated ($($group.Key.Length) chars): $text"
        foreach ($location in ($group.Value | ForEach-Object { Format-Location $_ } | Select-Object -Unique)) {
            Write-Output "    $location"
        }
    }
    foreach ($pair in ($similar | Select-Object -First $DuplicateLimit)) {
        Write-Output ("  similar ({0:P0}): {1} ~ {2}" -f $pair.Score, (Format-Location $pair.Left), (Format-Location $pair.Right))
    }
}

if ($Duplicates) { Write-DuplicateReport }
if ($issues.Count -gt 0) {
    foreach ($issue in $issues) { Write-Output $issue }
    Write-Output ("Documentation checks failed: {0} issue(s)." -f $issues.Count)
    exit 1
}
Write-Output ("Documentation checks passed: {0} Markdown files, {1} local links, ownership links." -f $documentPaths.Count, $linkCount)
exit 0
