# Builds the distribution archive from a built tree and starts it the way a clean machine would.
#
#   scripts\package.ps1 [-BuildDir build\vs2026-vcpkg] [-OutDir dist] [-Config Release] [-SkipApp] [-NoSmoke]
#
# The archive is <OutDir>\TowerHeart-<git describe>-win64.zip; its install rules live in
# cmake\TowerHeartPackage.cmake. The smoke test unpacks it to a temporary folder and runs
# thcli.exe and TowerHeart.exe with an empty PATH, so nothing of Qt or vcpkg is found by accident.

param(
    [string]$BuildDir = "build\vs2026-vcpkg",
    [string]$OutDir = "dist",
    [string]$Config = "Release",
    [switch]$SkipApp,
    [switch]$NoSmoke
)

$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root

$version = (git describe --tags --always).Trim()
$name = "TowerHeart-$version-win64"
$out = Join-Path $root $OutDir
New-Item -ItemType Directory -Force $out | Out-Null
$archive = Join-Path $out "$name.zip"
Remove-Item $archive -ErrorAction SilentlyContinue

cpack --config "$BuildDir\CPackConfig.cmake" -G ZIP -C $Config -B $out -D CPACK_PACKAGE_FILE_NAME=$name
if ($LASTEXITCODE -ne 0) { throw "cpack failed" }
if (-not (Test-Path $archive)) { throw "$archive was not written" }

Write-Host ""
Write-Host "archive: $archive ($([math]::Round((Get-Item $archive).Length / 1MB, 1)) MB)"

if ($NoSmoke) { return }

$stage = Join-Path ([IO.Path]::GetTempPath()) "th_package_$([guid]::NewGuid().ToString('N'))"
Expand-Archive $archive -DestinationPath $stage
$folder = Join-Path $stage $name

$savedPath = $env:PATH
try {
    $env:PATH = ""

    Write-Host "thcli --help with an empty PATH"
    $help = & (Join-Path $folder "thcli.exe") --help 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0 -or $help -notmatch "scan") { throw "thcli --help failed ($LASTEXITCODE)" }
    Write-Host "  ok, $(($help -split "`n").Count) lines"

    if (-not $SkipApp) {
        Write-Host "TowerHeart.exe with an empty PATH"
        $app = Start-Process (Join-Path $folder "TowerHeart.exe") -WorkingDirectory $folder -PassThru
        $title = ""
        for ($i = 0; $i -lt 40 -and -not $app.HasExited; ++$i) {
            Start-Sleep -Milliseconds 500
            $app.Refresh()
            if ($app.MainWindowHandle -ne 0) { $title = $app.MainWindowTitle; break }
        }
        $exited = $app.HasExited
        if (-not $exited) { $app.Kill() }
        if ($exited -or $title -eq "") { throw "TowerHeart.exe showed no window (exited: $exited)" }
        Write-Host "  ok, window `"$title`""
    }
}
finally {
    $env:PATH = $savedPath
    Remove-Item $stage -Recurse -Force -ErrorAction SilentlyContinue
}
