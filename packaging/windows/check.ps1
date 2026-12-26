# The Windows programs in a folder, started as a person's Windows starts
# them: the folder packaging/windows/deploy.sh gathers, or where the
# installer put it. Nothing of MSYS2 is on PATH and no Qt variable is set,
# so they find only what is in the folder. The app opens its window and
# draws it (seventhslide --startup-check, src/app/startup_check.hpp); both
# programs start and stop as servers. A DLL missing is exit 0xC0000135.
# Their data and settings go to a folder of its own (SEVENTHSLIDE_DATA_DIR,
# SEVENTHSLIDE_SETTINGS_DIR), not the person's libraries or the registry.
# It changes the environment, so it runs in a process of its own.
#
# -WebPages also runs the [webengine] tests, from a seventhslide_tests_app.exe
# put in the folder: web pages are drawn with what the folder has.
#
# Usage: pwsh -NoProfile -File packaging/windows/check.ps1 <folder> [-WebPages]
# (Windows PowerShell 5.1's powershell.exe runs it too)
param([Parameter(Mandatory)][string]$Dir, [switch]$WebPages)
$ErrorActionPreference = 'Stop'

$Dir = (Resolve-Path $Dir).Path
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
foreach ($name in 'QT_PLUGIN_PATH', 'QT_QPA_PLATFORM', 'QT_QPA_PLATFORM_PLUGIN_PATH',
                  'QML_IMPORT_PATH', 'QML2_IMPORT_PATH', 'QT_ROOT_DIR', 'Qt6_DIR',
                  'QTWEBENGINE_DISABLE_SANDBOX', 'QTWEBENGINEPROCESS_PATH') {
    Remove-Item "env:$name" -ErrorAction SilentlyContinue
}
$scratch = Join-Path ([IO.Path]::GetTempPath()) ("seventhslide-check-" + [guid]::NewGuid())
New-Item -ItemType Directory $scratch | Out-Null
$env:SEVENTHSLIDE_DATA_DIR = Join-Path $scratch 'data'
$env:SEVENTHSLIDE_SETTINGS_DIR = Join-Path $scratch 'settings'
# A window program has no console, so Qt would say what it says to a
# debugger only.
$env:QT_FORCE_STDERR_LOGGING = '1'
Push-Location $scratch

# Runs one program to its end, or for $Seconds, printing what it wrote;
# throws unless it ended with 0.
function Invoke-Program([string]$Exe, [string[]]$Arguments, [int]$Seconds) {
    $out = Join-Path $scratch 'out.txt'
    $err = Join-Path $scratch 'err.txt'
    $p = Start-Process -FilePath (Join-Path $Dir $Exe) -ArgumentList $Arguments -PassThru `
        -NoNewWindow -RedirectStandardOutput $out -RedirectStandardError $err
    # The handle, before the process ends, or ExitCode is never read.
    $null = $p.Handle
    $ended = $p.WaitForExit($Seconds * 1000)
    if (-not $ended) { taskkill /T /F /PID $p.Id | Out-Null; $p.WaitForExit() }
    Get-Content $out, $err -ErrorAction SilentlyContinue | Write-Host
    $what = "$Exe $($Arguments -join ' ')"
    if (-not $ended) { throw "${what}: still running after $Seconds seconds" }
    if ($p.ExitCode -ne 0) { throw ("${what}: exit 0x{0:X}" -f $p.ExitCode) }
    Write-Host "${what}: exit 0"
}

try {
    Invoke-Program 'seventhslide.exe' @('--server', 'help') 60
    Invoke-Program 'seventhslide-server.exe' @('help') 60
    Invoke-Program 'seventhslide.exe' @('--startup-check') 180
    if ($WebPages) {
        $env:SEVENTHSLIDE_TEST_WEBENGINE = '1'
        Invoke-Program 'seventhslide_tests_app.exe' @('[webengine]') 300
    }
} finally {
    Pop-Location
    Remove-Item -Recurse -Force $scratch -ErrorAction SilentlyContinue
}
