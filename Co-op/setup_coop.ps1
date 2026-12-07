# Savage Wind co-op setup (once per PC): builds the co-op actor overlay (coop-dev\local\overlay) from THIS PC's own
# game files. Uses the portable Python shipped in coop-dev\py (made by make_portable_py.py): nothing to install.
# Without it (a development copy): Python 3.10-3.12 (python.org); installs oead into coop-dev\tools-ext\oead-venv.
[CmdletBinding()]
param(
    [switch]$Exclusive,  # opt out of setting fullscreen_mode = borderless in play\savagewind.ini
    [string]$Profile = 'play',
    [switch]$SkipIni,    # (the exe launcher handles savagewind.ini itself)
    [string]$ModsStamp = '',  # (the exe launcher's fingerprint of the active mods, kept in coop_mods_stamp.txt)
    [string]$Out = ''  # (dev/tests) build the overlay here instead of local\overlay
)
$ErrorActionPreference = 'Stop'
$coop = $PSScriptRoot
$game = Split-Path -Parent $coop
. (Join-Path $coop 'launcher_common.ps1')
$data = Get-CoopDataPath $coop $Profile
$outDir = if ($Out) { $Out } else { Join-Path $coop 'local\overlay' }
$modArgs = Get-CoopModArgs -GameDir $game -DataDir $data
if ($ModsStamp) { $modArgs += @('--mods-stamp', $ModsStamp) }
Write-Output ('mods: build arguments: ' + ($modArgs -join ' '))
$romfs = Join-Path $game 'extracted\romfs'
if (!(Test-Path -LiteralPath (Join-Path $romfs 'Pack\TitleBG.pack'))) {
    throw "No game files at $romfs. Put the coop-dev folder inside a Savage Wind folder whose game files are set up."
}
if (!$Out) { Copy-CoopSteamApi -CoopDir $coop | Write-Output }  # (optional Steam connection mode; never shipped)
$done = 'Co-op setup done. Start "Savage Wind Co-op" to play.'
$portable = Join-Path $coop 'py\python.exe'
if (Test-Path -LiteralPath $portable) {
    Write-Output 'Building the co-op files from your game files (a few minutes, more with mods)...'
    & $portable (Join-Path $coop 'build_overlay.py') --play --game $romfs --out $outDir @modArgs
    if ($LASTEXITCODE) { throw 'Building the co-op files failed.' }
    if (!$SkipIni) { Initialize-CoopIni -DataDir $data -GameDir $game -Exclusive:$Exclusive -CreateIfMissing | Out-Null }
    Write-Output $done
    return
}
$venv = Join-Path $coop 'tools-ext\oead-venv'
$py = Join-Path $venv 'Scripts\python.exe'
if (!(Test-Path -LiteralPath $py)) {
    $base = $null
    foreach ($v in '-3.12', '-3.11', '-3.10') {
        try { & py $v -c 'import sys' 2>$null; if ($LASTEXITCODE -eq 0) { $base = @('py', $v); break } } catch {}
    }
    if (!$base) { throw 'Python 3.10-3.12 not found. Install Python 3.12 from python.org (with the py launcher), then run this again.' }
    Write-Output "Creating $venv"
    & $base[0] $base[1] -m venv $venv
    if ($LASTEXITCODE) { throw 'Could not create the setup environment.' }
}
# Also repairs an interrupted setup where the environment exists but the package does not.
& $py -c "import importlib.metadata; assert importlib.metadata.version('oead') == '1.3.0'" 2>$null
if ($LASTEXITCODE) {
    & $py -m pip install 'oead==1.3.0'
    if ($LASTEXITCODE) { throw 'Could not install the setup dependency. Check the internet connection and run setup again.' }
}
# (#78) zstandard reads SWMM's packed copies of character mods (optional: the setup works without it)
& $py -c 'import zstandard' 2>$null
if ($LASTEXITCODE) { & $py -m pip install 'zstandard==0.26.0' }
& $py (Join-Path $coop 'build_overlay.py') --play --game $romfs --out $outDir @modArgs
if ($LASTEXITCODE) { throw 'Building the overlay failed.' }
if (!$SkipIni) { Initialize-CoopIni -DataDir $data -GameDir $game -Exclusive:$Exclusive -CreateIfMissing | Out-Null }
Write-Output $done
