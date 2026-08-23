# One-time environment setup for TowerHeart on Windows (run in PowerShell).
#   * Visual Studio 2026 Community with the C++ desktop workload (winget)
#   * CMake (winget)
#   * Qt 6 prebuilt for MSVC x64 (scripts/install_qt.py, no Qt account needed)
#   * vcpkg (git clone + bootstrap)
# Re-running is safe: every step checks whether it is already done.
param(
    [string]$QtVersion = "6.12.0",
    [string]$QtRoot = "D:\Qt",
    [string]$VcpkgRoot = "D:\vcpkg"
)

$ErrorActionPreference = "Stop"

Write-Host "== 1. Visual Studio 2026 Community + C++ desktop workload"
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = $null
if (Test-Path $vswhere) {
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
}
if (-not $vs) {
    winget install --id Microsoft.VisualStudio.Community --source winget --accept-package-agreements --accept-source-agreements --silent `
        --override "--add Microsoft.VisualStudio.Workload.NativeDesktop --includeRecommended --passive --norestart"
    Write-Host "   the Visual Studio installer keeps running in the background; wait for it before building"
} else {
    Write-Host "   found: $vs"
}

Write-Host "== 2. CMake"
winget install --id Kitware.CMake --source winget --accept-package-agreements --accept-source-agreements --silent | Out-Null
Write-Host "   $(cmake --version | Select-Object -First 1)"

Write-Host "== 3. Qt $QtVersion (msvc2022_64)"
$qtPrefix = "$QtRoot\$QtVersion\msvc2022_64"
if (-not (Test-Path "$qtPrefix\bin\Qt6Core.dll")) {
    python -m pip install --quiet --upgrade py7zr
    python "$PSScriptRoot\install_qt.py" --version $QtVersion --arch win64_msvc2022_64 --out $QtRoot --modules qtmultimedia,qtimageformats
}
[Environment]::SetEnvironmentVariable("TH_QT_DIR", $qtPrefix, "User")
Write-Host "   TH_QT_DIR = $qtPrefix"

Write-Host "== 4. vcpkg"
if (-not (Test-Path "$VcpkgRoot\vcpkg.exe")) {
    if (-not (Test-Path $VcpkgRoot)) {
        git clone https://github.com/microsoft/vcpkg $VcpkgRoot
    }
    & "$VcpkgRoot\bootstrap-vcpkg.bat" -disableMetrics
}
[Environment]::SetEnvironmentVariable("VCPKG_ROOT", $VcpkgRoot, "User")
Write-Host "   VCPKG_ROOT = $VcpkgRoot"

Write-Host "== done. Open a new terminal, then:"
Write-Host "   cmake --preset vs2026-vcpkg"
Write-Host "   cmake --build --preset vs2026-vcpkg-release"
