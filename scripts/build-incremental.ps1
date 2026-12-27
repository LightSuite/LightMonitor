param([switch]$AppOnly)

# Incremental build for LightMonitor (invoked by scripts\build.bat).
# Each binary is rebuilt only when one of its inputs is newer than the exe.
$ErrorActionPreference = 'Stop'
$Root = Split-Path -Parent $PSScriptRoot
Set-Location $Root
$Build = Join-Path $Root 'build'
New-Item -ItemType Directory -Force -Path $Build | Out-Null

function Newer-Any([string]$exe, [string[]]$inputs) {
    if (-not (Test-Path $exe)) { return $true }
    $t = (Get-Item $exe).LastWriteTime
    foreach ($i in $inputs) {
        if ((Test-Path $i) -and ((Get-Item $i).LastWriteTime -gt $t)) { return $true }
    }
    return $false
}

function Run([string]$exe, [string[]]$argList) {
    & $exe @argList
    if ($LASTEXITCODE -ne 0) { throw "$exe failed with exit code $LASTEXITCODE" }
}

$res = Join-Path $Build 'lightmonitor.res'
if (Newer-Any $res @('resources\lightmonitor.rc', 'resources\lightmonitor.ico', 'resources\lightmonitor.manifest', 'src\app_version.h')) {
    Write-Host '  RC lightmonitor.rc'
    Push-Location 'resources'
    try { Run 'windres' @('lightmonitor.rc', '-O', 'coff', '-o', $res) } finally { Pop-Location }
}

$app = Join-Path $Build 'LightMonitor.exe'
if (Newer-Any $app @('src\lightmonitor.c', 'src\lightlink.c', 'src\lightlink.h', $res, 'src\app_version.h')) {
    Write-Host '  CC LightMonitor.exe'
    Run 'gcc' @('-O2', '-Wall', '-Wextra', '-mwindows', '-o', $app, 'src\lightmonitor.c', 'src\lightlink.c', $res,
        '-lcomctl32', '-lgdi32', '-luser32', '-lshell32', '-ladvapi32', '-lole32', '-luuid')
}
try { Copy-Item -LiteralPath $app -Destination (Join-Path $Build 'LightMonitor-DEV.exe') -Force -ErrorAction Stop }
catch { Write-Host 'warning: could not refresh build\LightMonitor-DEV.exe (locked by a running DEV instance?)' }

$cli = Join-Path $Build 'LightMonitor-cli.exe'
if (Newer-Any $cli @('src\lightmonitor-cli.c')) {
    Write-Host '  CC LightMonitor-cli.exe'
    Run 'gcc' @('-O2', '-Wall', '-Wextra', '-o', $cli, 'src\lightmonitor-cli.c')
}

$render = Join-Path $Build 'test_render.exe'
if (Newer-Any $render @('src\tests\render_windows.c', 'src\lightlink.c', 'src\lightlink.h', 'src\lightmonitor.c', 'src\app_version.h')) {
    Write-Host '  CC test_render.exe'
    Run 'gcc' @('-O2', '-Wall', '-Wextra', '-o', $render, 'src\tests\render_windows.c', 'src\lightlink.c',
        '-lcomctl32', '-lgdi32', '-luser32', '-lshell32', '-ladvapi32', '-lole32', '-luuid', '-lgdiplus')
}

$tests = Join-Path $Build 'LightMonitor-tests.exe'
if (Newer-Any $tests @('src\tests\test_pure.c', 'src\lightlink.c', 'src\lightlink.h', 'src\lightmonitor.c', 'src\app_version.h')) {
    Write-Host '  CC LightMonitor-tests.exe'
    Run 'gcc' @('-O2', '-Wall', '-Wextra', '-o', $tests, 'src\tests\test_pure.c', 'src\lightlink.c',
        '-lcomctl32', '-lgdi32', '-luser32', '-lshell32', '-ladvapi32', '-lole32', '-luuid')
}
& $tests
if ($LASTEXITCODE -ne 0) { throw 'tests failed' }

if (-not $AppOnly) {
    $setupRes = Join-Path $Build 'lightmonitorsetup.res'
    if (Newer-Any $setupRes @('resources\LightMonitorSetup.rc', 'resources\lightmonitor.ico', 'src\app_version.h',
        'src\setup\setup.manifest', $app, 'src\setup\setup.cpp')) {
        Write-Host '  RC LightMonitorSetup.rc'
        Run 'windres' @('-I', 'src', '-I', 'resources', 'resources\LightMonitorSetup.rc', '-O', 'coff', '-o', $setupRes)
    }
    $setup = Join-Path $Build 'LightMonitorSetup.exe'
    if (Newer-Any $setup @('src\setup\setup.cpp', 'src\setup\ui\theme.cpp', 'src\setup\ui\text.cpp',
        'src\setup\ui\gfx.cpp', 'src\setup\ui\widgets.cpp', $setupRes, $app)) {
        Write-Host '  LINK LightMonitorSetup.exe'
        Run 'g++' @('-std=c++17', '-O2', '-Wall', '-Wextra', '-DUNICODE', '-D_UNICODE', '-D_WIN32_WINNT=0x0A00',
            '-DWINVER=0x0A00', '-Isrc', '-Isrc\setup\ui', '-municode', '-mwindows',
            '-specs=scripts\no-default-manifest.specs', '-static-libgcc', '-static-libstdc++',
            '-o', $setup, 'src\setup\setup.cpp', 'src\setup\ui\theme.cpp', 'src\setup\ui\text.cpp',
            'src\setup\ui\gfx.cpp', 'src\setup\ui\widgets.cpp', $setupRes, '-lgdiplus', '-ldwrite', '-lgdi32',
            '-luser32', '-lshell32', '-lshlwapi', '-lole32', '-loleaut32', '-luuid', '-ladvapi32', '-ldwmapi',
            '-lcomctl32')
    }
}

Write-Host 'BUILD_OK'
