# Launch Infinite Canvas Studio from the Desktop shortcut.
#
# The shortcut points HERE, not at build output, so it survives every
# rebuild: this script finds the built exe (windows-release preferred,
# otherwise the newest build/<preset>/infinite_canvas.exe) and
# builds windows-release first when no exe exists (clean build tree).
# The shortcut icon comes from assets/branding/atelier.ico in the repo,
# never from build/, so icon and target both outlive a wiped build dir.
#
#   scripts/launch-desktop.ps1                        launch the app
#   scripts/launch-desktop.ps1 -InstallShortcut       (re)create the Desktop shortcut
#   scripts/launch-desktop.ps1 -DryRun                print the exe that would launch
param(
    [switch]$InstallShortcut,
    [switch]$DryRun
)

$ErrorActionPreference = "Stop"
$repoRoot = Split-Path -Parent $PSScriptRoot

if ($InstallShortcut) {
    $desktop = [Environment]::GetFolderPath('Desktop')
    $target = Join-Path $desktop 'Infinite Canvas Studio.lnk'
    $ws = New-Object -ComObject WScript.Shell
    $lnk = $ws.CreateShortcut($target)
    $lnk.TargetPath = Join-Path $PSHOME 'powershell.exe'
    # No -WindowStyle Hidden: if a build is needed the user must see
    # progress (and errors) instead of a console that vanishes.
    $lnk.Arguments = "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`""
    $lnk.WorkingDirectory = $repoRoot
    $lnk.IconLocation = "$(Join-Path $repoRoot 'assets\branding\atelier.ico'),0"
    $lnk.Description = 'Infinite Canvas Studio'
    $lnk.Save()
    Write-Output "Shortcut created: $target"
    exit 0
}

function Resolve-AppExe {
    $preferred = Join-Path $repoRoot 'build\windows-release\infinite_canvas.exe'
    if (Test-Path $preferred) { return $preferred }
    $candidates = Get-ChildItem (Join-Path $repoRoot 'build\*\infinite_canvas.exe') `
        -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending
    if ($candidates) { return $candidates[0].FullName }
    return $null
}

$exe = Resolve-AppExe
if (-not $exe) {
    if ($DryRun) {
        Write-Output 'EXE_NOT_FOUND WOULD_BUILD'
        exit 2
    }
    Write-Host 'Infinite Canvas Studio executable not found - building (windows-release)...'
    # Separate process: build-and-run.ps1 calls `exit`, which would kill this launcher.
    & powershell -NoProfile -ExecutionPolicy Bypass `
        -File (Join-Path $PSScriptRoot 'build-and-run.ps1') -Preset windows-release
    if ($LASTEXITCODE -ne 0) {
        Write-Host "Build failed (exit $LASTEXITCODE)."
        Read-Host 'Press Enter to close'
        exit $LASTEXITCODE
    }
    $exe = Resolve-AppExe
    if (-not $exe) {
        Write-Host 'Build finished but infinite_canvas.exe was not found under build/.'
        Read-Host 'Press Enter to close'
        exit 1
    }
}

if ($DryRun) {
    Write-Output "EXE=$exe"
    exit 0
}

Write-Host "Launching $exe"
Start-Process -FilePath $exe -WorkingDirectory (Split-Path $exe)
