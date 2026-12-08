[CmdletBinding()]
param(
    [string]$Config = 'Normal',
    [string]$OmnetRoot,
    [string]$LibraryDirectory,
    [string]$InetRoot = $env:INET_ROOT,
    [string]$Simu5gRoot = $env:SIMU5G_ROOT,
    [string[]]$SimulationOptions = @()
)

$ErrorActionPreference = 'Stop'
if (!$OmnetRoot) {
    $opprun = Get-Command opp_run.exe
    $OmnetRoot = Join-Path (Split-Path $opprun.Source -Parent) '..'
}
if (!$InetRoot) {
    $InetRoot = Join-Path $PSScriptRoot '../../inet'
}
if (!$Simu5gRoot) {
    $Simu5gRoot = Join-Path $PSScriptRoot '../../simu5G'
}
$OmnetRoot = (Resolve-Path -LiteralPath $OmnetRoot).Path
$inetSource = (Resolve-Path -LiteralPath (Join-Path $InetRoot 'src')).Path
$simuSource = (Resolve-Path -LiteralPath (Join-Path $Simu5gRoot 'src')).Path
$simuExamples = (Resolve-Path -LiteralPath (Join-Path $Simu5gRoot 'simulations')).Path
$ttSource = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../src')).Path
$inetLib, $simuLib, $ttLib = $inetSource, $simuSource, $ttSource
if ($LibraryDirectory) {
    $inetLib = $simuLib = $ttLib = (Resolve-Path -LiteralPath $LibraryDirectory).Path
}
$bins = @(
    (Join-Path $OmnetRoot 'bin')
    (Join-Path $OmnetRoot 'tools/win32.x86_64/opt/mingw64/bin')
    (Join-Path $OmnetRoot 'tools/win32.x86_64/mingw64/bin')
    $inetLib
    $simuLib
    $ttLib
)

$previousPath = $env:PATH
Push-Location -LiteralPath $PSScriptRoot
try {
    $env:PATH = ($bins + $previousPath) -join ';'
    $nedPath = ".;$ttSource;$inetSource;$simuSource;$simuExamples"
    & (Join-Path $OmnetRoot 'bin/opp_run.exe') -u Cmdenv -n $nedPath `
        -l (Join-Path $inetLib 'INET') -l (Join-Path $simuLib 'simu5g') `
        -l (Join-Path $ttLib 'tt_5g') -c $Config @SimulationOptions
    exit $LASTEXITCODE
}
finally {
    $env:PATH = $previousPath
    Pop-Location
}
