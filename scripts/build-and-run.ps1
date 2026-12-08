param(
    [switch]$Run,
    [string]$CaptureDemo = ""
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot
$ninjaDir = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja"
$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"

$batPath = Join-Path $env:TEMP "infinite_canvas_build.bat"
@"
@echo off
call "$vcvars" >nul
if errorlevel 1 exit /b 1
set "PATH=C:\Program Files\CMake\bin;$ninjaDir;%PATH%"
cd /d "$repoRoot"
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 exit /b 1
cmake --build build --parallel
if errorlevel 1 exit /b 1
ctest --test-dir build --output-on-failure
if errorlevel 1 exit /b 1
"@ | Set-Content -Path $batPath -Encoding ASCII

& cmd /c $batPath
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if ($CaptureDemo -ne "") {
    & "$repoRoot\build\infinite_canvas.exe" --capture-demo $CaptureDemo
    exit $LASTEXITCODE
} elseif ($Run) {
    & "$repoRoot\build\infinite_canvas.exe"
    exit $LASTEXITCODE
}
