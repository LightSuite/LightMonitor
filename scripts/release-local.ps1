param(
    [string]$BackupDir = "",
    [switch]$SkipBuild,
    [switch]$Install
)

$ErrorActionPreference = "Stop"

$Root = Split-Path $PSScriptRoot -Parent
$VersionHeader = Get-Content (Join-Path $Root "src\app_version.h") -Raw
if ($VersionHeader -notmatch 'LIGHTMONITOR_VERSION_ANSI\s+"([^"]+)"') {
    throw "Could not read LIGHTMONITOR_VERSION_ANSI from src\app_version.h"
}
$Version = $Matches[1]
Write-Output "LightMonitor ${Version}: build + test + package"

function Log-Step([string]$Message) {
    Write-Host "[release $(Get-Date -Format HH:mm:ss)] $Message"
}

if (-not $SkipBuild) {
    $BuildLog = Join-Path $env:TEMP "LightMonitor-release-$Version-build.log"
    Log-Step "Building (full log: $BuildLog)"
    & cmd /c (Join-Path $Root 'scripts\build.bat') 2>&1 | Tee-Object -FilePath $BuildLog
    if ($LASTEXITCODE -ne 0) {
        throw "Build failed with exit code $LASTEXITCODE (see $BuildLog)"
    }
    Log-Step "Build OK"
}

$OutDir = if ($BackupDir) { $BackupDir } else { Join-Path $Root "dist" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

Log-Step "Staging portable package"
$Stage = Join-Path $env:TEMP "LightMonitor-release-$Version"
if (Test-Path $Stage) { Remove-Item $Stage -Recurse -Force }
New-Item -ItemType Directory -Force -Path $Stage | Out-Null
Copy-Item (Join-Path $Root "build\LightMonitor.exe") $Stage
Copy-Item (Join-Path $Root "build\LightMonitor-cli.exe") $Stage
Copy-Item (Join-Path $Root "README.md") $Stage
Copy-Item (Join-Path $Root "LICENSE") $Stage
$Zip = Join-Path $OutDir "LightMonitor-v$Version-win64.zip"
if (Test-Path $Zip) { Remove-Item $Zip -Force }
Log-Step "Creating zip"
Compress-Archive -Path (Join-Path $Stage "*") -DestinationPath $Zip -CompressionLevel Optimal
$Hash = (Get-FileHash $Zip -Algorithm SHA256).Hash.ToLowerInvariant()
$Sha = Join-Path $OutDir "LightMonitor-v$Version-win64.zip.sha256"
Set-Content -Path $Sha -Value "$Hash  LightMonitor-v$Version-win64.zip" -Encoding ascii
Remove-Item $Stage -Recurse -Force

Log-Step "Packaging setup.exe"
$SetupExe = Join-Path $OutDir "LightMonitor-v$Version-win64-setup.exe"
Copy-Item (Join-Path $Root "build\LightMonitorSetup.exe") $SetupExe -Force
$SetupHash = (Get-FileHash $SetupExe -Algorithm SHA256).Hash.ToLowerInvariant()
$SetupSha = Join-Path $OutDir "LightMonitor-v$Version-win64-setup.exe.sha256"
Set-Content -Path $SetupSha -Value "$SetupHash  LightMonitor-v$Version-win64-setup.exe" -Encoding ascii

Write-Output "packaged $Zip ($([math]::Round((Get-Item $Zip).Length / 1MB, 2)) MB)"
Write-Output "sha256 $Hash"
Write-Output "packaged $SetupExe ($([math]::Round((Get-Item $SetupExe).Length / 1MB, 2)) MB)"
Write-Output "setup sha256 $SetupHash"

if ($Install) {
    Log-Step "Stopping LightMonitor if running"
    Get-Process LightMonitor -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 300
    Log-Step "Installing setup unattended (self-elevates once via runas)"
    $Proc = Start-Process -FilePath $SetupExe -ArgumentList "--unattended" -PassThru
    $Proc.WaitForExit()
    if ($Proc.ExitCode -ne 0) {
        throw "Setup failed with exit code $($Proc.ExitCode)"
    }
    $InstallDir = Join-Path $env:ProgramFiles "LightMonitor"
    $InstalledExe = Join-Path $InstallDir "LightMonitor.exe"
    $InstalledHash = (Get-FileHash $InstalledExe -Algorithm SHA256).Hash.ToLowerInvariant()
    $BuildHash = (Get-FileHash (Join-Path $Root "build\LightMonitor.exe") -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($InstalledHash -ne $BuildHash) {
        throw "Installed hash mismatch: installed=$InstalledHash build=$BuildHash"
    }
    Log-Step "Starting installed LightMonitor (unelevated)"
    $App = Start-Process -FilePath $InstalledExe -ArgumentList "--window" -PassThru
    Write-Output "installed $InstalledExe sha256=$InstalledHash pid=$($App.Id)"
}
