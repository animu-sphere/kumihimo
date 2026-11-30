# Imports the x64 MSVC developer environment into this process, so a generator
# that does not find the compiler itself (Ninja) finds cl, link, the Windows SDK
# and Ninja on PATH. The Visual Studio generators need none of this.
# A shell that already targets x64 (a Developer PowerShell, or an earlier call)
# is kept as it is. Otherwise vswhere selects the newest installation with the
# x64 C++ tools and vcvarsall.bat x64 supplies the environment.
# -GitHubEnv also appends every changed variable to $env:GITHUB_ENV, so later
# steps of a GitHub Actions job inherit the environment.
[CmdletBinding()]
param(
    [switch]$GitHubEnv
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Find-Tool([string]$Name) {
    $command = Get-Command $Name -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($command) { return $command.Source }
    return $null
}

$source = 'inherited'
$installation = $env:VSINSTALLDIR
if (-not ((Find-Tool 'cl.exe') -and $env:VSCMD_ARG_TGT_ARCH -eq 'x64')) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere)) { throw "vswhere was not found at $vswhere; install Visual Studio with the C++ x64 tools" }
    $installation = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath |
        Select-Object -First 1
    if (-not $installation) { throw 'No Visual Studio installation with the C++ x64 tools was found' }
    $vcvars = Join-Path $installation 'VC\Auxiliary\Build\vcvarsall.bat'
    if (-not (Test-Path -LiteralPath $vcvars)) { throw "vcvarsall.bat was not found at $vcvars" }
    # cmd prints the resulting environment after vcvarsall succeeds.
    $output = & cmd.exe /d /s /c "`"$vcvars`" x64 >nul 2>&1 && set"
    if ($LASTEXITCODE -ne 0) { throw "vcvarsall.bat x64 failed with exit code $LASTEXITCODE" }
    $changed = New-Object 'System.Collections.Generic.List[string]'
    foreach ($line in $output) {
        $separator = $line.IndexOf('=')
        # Skip cmd's per-drive entries such as =C:=C:\.
        if ($separator -le 0) { continue }
        $name = $line.Substring(0, $separator)
        $value = $line.Substring($separator + 1)
        if ([Environment]::GetEnvironmentVariable($name) -ceq $value) { continue }
        [Environment]::SetEnvironmentVariable($name, $value)
        $changed.Add($name)
    }
    if ($GitHubEnv) {
        if (-not $env:GITHUB_ENV) { throw '-GitHubEnv needs GITHUB_ENV, which GitHub Actions sets' }
        $lines = foreach ($name in $changed) { "$name=$([Environment]::GetEnvironmentVariable($name))" }
        Add-Content -LiteralPath $env:GITHUB_ENV -Encoding utf8 -Value $lines
    }
    $source = 'vcvarsall'
}
$cl = Find-Tool 'cl.exe'
$ninja = Find-Tool 'ninja.exe'
if (-not $cl) { throw 'cl.exe is not on PATH after importing the MSVC environment' }
if (-not $ninja) { throw 'ninja.exe is not on PATH; install the Visual Studio C++ CMake tools or Ninja' }
[pscustomobject][ordered]@{
    source = $source
    installation = $installation
    tools_version = $env:VCToolsVersion
    windows_sdk_version = $(if ($env:WindowsSDKVersion) { $env:WindowsSDKVersion.TrimEnd('\') } else { $null })
    cl = $cl
    ninja = $ninja
}
