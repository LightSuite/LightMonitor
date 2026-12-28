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

# Static GCC/C++ runtime and winpthread: a portable/setup exe must not depend on
# MSYS2 runtime DLLs (libwinpthread-1.dll, libgcc, libstdc++) on a clean PC.
$ldstatic = @('-static', '-static-libgcc', '-static-libstdc++')
$guiLibs = @('-lcomctl32', '-lgdi32', '-luser32', '-lshell32', '-ladvapi32', '-lole32', '-luuid',
    '-lwinhttp', '-lbcrypt')

$res = Join-Path $Build 'lightmonitor.res'
if (Newer-Any $res @('resources\lightmonitor.rc', 'resources\lightmonitor.ico', 'src\app.manifest',
    'src\app_version.h')) {
    Write-Host '  RC lightmonitor.rc'
    Push-Location 'resources'
    try { Run 'windres' @('lightmonitor.rc', '-O', 'coff', '-o', $res) } finally { Pop-Location }
}

$app = Join-Path $Build 'LightMonitor.exe'
if (Newer-Any $app @('src\lightmonitor.c', 'src\updater.c', 'src\updater.h', 'src\lightlink.c',
    'src\lightlink.h', $res, 'src\app_version.h', 'src\app.manifest')) {
    Write-Host '  CC LightMonitor.exe'
    Run 'gcc' (@('-O2', '-Wall', '-Wextra', '-mwindows',
        '-specs=scripts\no-default-manifest.specs') + $ldstatic +
        @('-o', $app, 'src\lightmonitor.c', 'src\updater.c', 'src\lightlink.c', $res) + $guiLibs)
}
try { Copy-Item -LiteralPath $app -Destination (Join-Path $Build 'LightMonitor-DEV.exe') -Force -ErrorAction Stop }
catch { Write-Host 'warning: could not refresh build\LightMonitor-DEV.exe (locked by a running DEV instance?)' }

$cliRes = Join-Path $Build 'lightmonitor-cli.res'
if (Newer-Any $cliRes @('resources\lightmonitor-cli.rc', 'resources\lightmonitor.ico', 'src\app_version.h')) {
    Write-Host '  RC lightmonitor-cli.rc'
    Push-Location 'resources'
    try { Run 'windres' @('lightmonitor-cli.rc', '-O', 'coff', '-o', $cliRes) } finally { Pop-Location }
}
$cli = Join-Path $Build 'LightMonitor-cli.exe'
if (Newer-Any $cli @('src\lightmonitor-cli.c', $cliRes, 'src\app_version.h')) {
    Write-Host '  CC LightMonitor-cli.exe'
    Run 'gcc' (@('-O2', '-Wall', '-Wextra') + $ldstatic +
        @('-o', $cli, 'src\lightmonitor-cli.c', $cliRes))
}

$render = Join-Path $Build 'test_render.exe'
if (Newer-Any $render @('src\tests\render_windows.c', 'src\updater.c', 'src\updater.h', 'src\lightlink.c',
    'src\lightlink.h', 'src\lightmonitor.c', 'src\app_version.h')) {
    Write-Host '  CC test_render.exe'
    Run 'gcc' (@('-O2', '-Wall', '-Wextra') + $ldstatic +
        @('-o', $render, 'src\tests\render_windows.c', 'src\updater.c', 'src\lightlink.c') +
        $guiLibs + @('-lgdiplus'))
}

$tests = Join-Path $Build 'LightMonitor-tests.exe'
if (Newer-Any $tests @('src\tests\test_pure.c', 'src\updater.c', 'src\updater.h', 'src\lightlink.c',
    'src\lightlink.h', 'src\lightmonitor.c', 'src\app_version.h')) {
    Write-Host '  CC LightMonitor-tests.exe'
    Run 'gcc' (@('-O2', '-Wall', '-Wextra') + $ldstatic +
        @('-o', $tests, 'src\tests\test_pure.c', 'src\updater.c', 'src\lightlink.c') + $guiLibs)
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
        Run 'g++' (@('-std=c++17', '-O2', '-Wall', '-Wextra', '-DUNICODE', '-D_UNICODE',
            '-D_WIN32_WINNT=0x0A00', '-DWINVER=0x0A00', '-Isrc', '-Isrc\setup\ui', '-municode',
            '-mwindows', '-specs=scripts\no-default-manifest.specs') + $ldstatic +
            @('-o', $setup, 'src\setup\setup.cpp', 'src\setup\ui\theme.cpp', 'src\setup\ui\text.cpp',
            'src\setup\ui\gfx.cpp', 'src\setup\ui\widgets.cpp', $setupRes, '-lgdiplus', '-ldwrite',
            '-lgdi32', '-luser32', '-lshell32', '-lshlwapi', '-lole32', '-loleaut32', '-luuid',
            '-ladvapi32', '-ldwmapi', '-lcomctl32'))
    }
}

# Guard against clean-PC failures: shipped binaries must not import MSYS2/MinGW
# runtime DLLs (libwinpthread-1.dll, libgcc, libstdc++).
$objdump = Get-Command objdump -ErrorAction SilentlyContinue
if ($objdump) {
    $forbidden = @('libwinpthread', 'libgcc', 'libstdc++')
    $bins = @($app, $cli, $render, $tests)
    if (-not $AppOnly) { $bins += (Join-Path $Build 'LightMonitorSetup.exe') }
    foreach ($bin in $bins) {
        if (-not (Test-Path $bin)) { continue }
        $imports = & $objdump.Source -p $bin 2>$null | Select-String -Pattern 'DLL Name:' | ForEach-Object { $_.Line.Trim() }
        foreach ($line in $imports) {
            foreach ($bad in $forbidden) {
                if ($line -match [regex]::Escape($bad)) {
                    Write-Host "error: $bin imports dynamic runtime DLL ($line); link with -static"
                    exit 1
                }
            }
        }
    }
}

Write-Host 'BUILD_OK'
