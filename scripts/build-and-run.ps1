# Build (and optionally run) Infinite Canvas Studio on Windows.
# Locates the newest Visual Studio install via vswhere instead of
# hardcoding a version path, then drives the CMake preset.
#
#   powershell -ExecutionPolicy Bypass -File scripts/build-and-run.ps1 -Run
#   powershell -ExecutionPolicy Bypass -File scripts/build-and-run.ps1 -CaptureDemo .100x/shots
param(
    [switch]$Run,
    [string]$CaptureDemo = "",
    [string]$Preset = "windows-release"
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsInstall = $null
if (Test-Path $vswhere) {
    $vsInstall = & $vswhere -latest -products * -requires Microsoft.VisualComponent.VC.Tools.x86.x64 -property installationPath
}
if (-not $vsInstall) {
    foreach ($candidate in @(
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools",
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\18\BuildTools",
        "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\Community")) {
        if (Test-Path "$candidate\VC\Auxiliary\Build\vcvars64.bat") { $vsInstall = $candidate; break }
    }
}
if (-not $vsInstall) { throw "Visual Studio with C++ tools not found (vswhere returned nothing)." }

$vcvars = Join-Path $vsInstall "VC\Auxiliary\Build\vcvars64.bat"
$batPath = Join-Path $env:TEMP "infinite_canvas_build.bat"
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b 1
cd /d "$repoRoot"
cmake --preset $Preset
if errorlevel 1 exit /b 1
cmake --build --preset $Preset --parallel
if errorlevel 1 exit /b 1
ctest --preset $Preset
if errorlevel 1 exit /b 1
"@ | Set-Content -Path $batPath -Encoding ASCII

& cmd /c $batPath
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$exe = Join-Path $repoRoot "build\$Preset\src\app\infinite_canvas.exe"
if ($CaptureDemo -ne "") {
    $p = Start-Process -FilePath $exe -ArgumentList "--capture-demo", $CaptureDemo -WorkingDirectory (Split-Path $exe) -Wait -PassThru
    exit $p.ExitCode
} elseif ($Run) {
    Start-Process -FilePath $exe -WorkingDirectory (Split-Path $exe)
    exit 0
}
