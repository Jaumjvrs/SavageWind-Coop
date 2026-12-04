$ErrorActionPreference = 'Stop'

function Get-CoopDataPath([string]$Root, [string]$Profile) {
    if ($Profile -notmatch '^play(?:-[a-zA-Z0-9_-]+)?$') {
        throw 'Profile must be play or play-NAME (letters, digits, underscores and hyphens only).'
    }
    $rootPath = [IO.Path]::GetFullPath($Root).TrimEnd('\')
    $dataPath = [IO.Path]::GetFullPath((Join-Path $rootPath $Profile))
    if (![string]::Equals((Split-Path -Parent $dataPath), $rootPath, [StringComparison]::OrdinalIgnoreCase)) {
        throw 'The co-op data folder must stay inside coop-dev.'
    }
    # Check ancestors and the entire existing data tree before copying or moving anything.
    $ancestor = $dataPath
    while ($ancestor) {
        if (Test-Path -LiteralPath $ancestor) {
            if ((Get-Item -LiteralPath $ancestor -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
                throw "Linked data paths are not supported: $ancestor"
            }
        }
        $ancestor = Split-Path -Parent $ancestor
    }
    $queue = New-Object 'System.Collections.Generic.Queue[string]'
    if (Test-Path -LiteralPath $dataPath) { $queue.Enqueue($dataPath) }
    while ($queue.Count) {
        foreach ($item in Get-ChildItem -LiteralPath $queue.Dequeue() -Force) {
            if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Linked data paths are not supported: $($item.FullName)" }
            if ($item.PSIsContainer) { $queue.Enqueue($item.FullName) }
        }
    }
    return $dataPath
}

function Test-CoopDependencies([string]$Directory) {
    foreach ($name in 'SDL3.dll','avcodec-63.dll','avformat-63.dll','avutil-61.dll','swscale-10.dll',
                      'libgcc_s_seh-1.dll','libstdc++-6.dll','libwinpthread-1.dll','libshaderc_shared.dll','libiconv-2.dll') {
        if (!(Test-Path -LiteralPath (Join-Path $Directory $name) -PathType Leaf)) { return $false }
    }
    return $true
}

function Get-CoopProgram([string]$Root, [string]$Game, [string]$Runtime = 'C:\msys64\ucrt64\bin') {
    $dev = Join-Path $Root 'upstream\build\savagewind.exe'
    $sourceBuild = (Test-Path -LiteralPath $dev -PathType Leaf) -and (Test-CoopDependencies $Runtime)
    # The packaged copy must keep the name savagewind.exe: swgame.dll imports symbols from a module with that exact
    # name, and any other name loads but leaves them unbound (the game crashes at init).
    $exe = if ($sourceBuild) { $dev } else { Join-Path $Root 'savagewind.exe' }
    $dlls = if ($sourceBuild) { $Runtime } else { $Game }
    if (!(Test-Path -LiteralPath $exe -PathType Leaf) -or !(Test-CoopDependencies $dlls)) {
        throw 'Co-op program or required DLLs are missing. Extract the latest co-op ZIP inside a working Savage Wind installation.'
    }
    if (!$sourceBuild) {
        # The program finds its resources next to itself (rt_resource): the fonts for the button icons (without
        # FiraSans-SemiBold.ttf the prompts show empty boxes - seen on the other PC 2026-11-15), colour LUTs, icon.
        Get-ChildItem -LiteralPath $Game -File -Filter *.ttf | ForEach-Object {
            $t = Join-Path $Root $_.Name
            if (!(Test-Path -LiteralPath $t)) { Copy-Item -LiteralPath $_.FullName -Destination $t }
        }
        foreach ($n in 'colour-luts', 'icon.png') {
            $s = Join-Path $Game $n
            if ((Test-Path -LiteralPath $s) -and !(Test-Path -LiteralPath (Join-Path $Root $n))) {
                Copy-Item -LiteralPath $s -Destination $Root -Recurse
            }
        }
    }
    $library = if ($sourceBuild) { Join-Path $Root 'upstream\build\swgame.dll' } else { Join-Path $Game 'extracted\swgame.dll' }
    if (!(Test-Path -LiteralPath $library)) { $library = Join-Path $Game 'extracted\swgame.dll' }
    # The zip's program works only with the Savage Wind version it was made for: its game library id must match
    # (gamelib.id from make_share.ps1; a different one crashes or refuses to load).
    $want = Join-Path $Root 'gamelib.id'
    $compat = Join-Path $Root 'gamelib-compat.id'
    $have = "$library.id"
    if (!$sourceBuild -and (Test-Path -LiteralPath $want) -and (Test-Path -LiteralPath $have)) {
        $allowed = @()
        $allowed += ((Get-Content -LiteralPath $want -Raw) -split '\s+' | Where-Object { $_ })
        if (Test-Path -LiteralPath $compat -PathType Leaf) {
            $allowed += ((Get-Content -LiteralPath $compat -Raw) -split '\s+' | Where-Object { $_ })
        }
        $h = (Get-Content -LiteralPath $have -Raw).Trim()
        $matched = $false
        foreach ($tok in $allowed) {
            if ([string]::Equals($tok, $h, [StringComparison]::OrdinalIgnoreCase)) { $matched = $true; break }
        }
        if (!$matched) {
            $w = ($allowed -join ' / ')
            throw ('This co-op zip needs a different Savage Wind version than the one installed (game library ' +
                   "$h, the zip needs $w). Update normal Savage Wind (or use the matching co-op zip), start it " +
                   'once normally, then try again.')
        }
    }
    return @{ Exe = $exe; Library = $library; DllDirectory = $dlls }
}

function New-CoopRoomCode {
    $alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZ234567'
    $bytes = New-Object byte[] 8
    $rng = [Security.Cryptography.RandomNumberGenerator]::Create()
    try { $rng.GetBytes($bytes) } finally { $rng.Dispose() }
    return -join ($bytes | ForEach-Object { $alphabet[$_ -band 31] })
}

# Co-op defaults fullscreen_mode to borderless unless the player opts out (-Exclusive or SAVAGEWIND_COOP_EXCLUSIVE=1).
# Exclusive fullscreen can drop frames or exit after focus loss / minimize on some laptops.
function Set-CoopBorderlessIni {
    param(
        [Parameter(Mandatory)][string]$IniPath,
        [switch]$Exclusive
    )
    if ($Exclusive -or $env:SAVAGEWIND_COOP_EXCLUSIVE -eq '1') { return $false }
    if (!(Test-Path -LiteralPath $IniPath)) { return $false }
    $raw = [IO.File]::ReadAllText($IniPath)
    $nl = if ($raw.Contains("`r`n")) { "`r`n" } elseif ($raw.Contains("`n")) { "`n" } else { "`r`n" }
    $hadTrailingNl = $raw.EndsWith("`n")
    $lines = [System.Collections.Generic.List[string]]::new()
    if ($raw.Length -gt 0) {
        $split = $raw -split "\r?\n"
        $limit = if ($hadTrailingNl) { $split.Length - 1 } else { $split.Length }
        for ($i = 0; $i -lt $limit; $i++) { $lines.Add($split[$i]) }
    }
    $found = $false
    $changed = $false
    $fullscreenIdx = -1
    for ($i = 0; $i -lt $lines.Count; $i++) {
        $line = $lines[$i]
        if ($fullscreenIdx -lt 0 -and $line -match '^\s*fullscreen\s*=') { $fullscreenIdx = $i }
        if ($line -match '^\s*fullscreen_mode\s*=\s*(.*)$') {
            $found = $true
            $val = $Matches[1].Trim().ToLowerInvariant()
            if ($val -eq '' -or $val -eq 'auto' -or $val -eq 'exclusive') {
                $lines[$i] = 'fullscreen_mode = borderless'
                $changed = $true
            }
        }
    }
    if (!$found) {
        if ($fullscreenIdx -ge 0) { $lines.Insert($fullscreenIdx + 1, 'fullscreen_mode = borderless') }
        else { $lines.Add('fullscreen_mode = borderless') }
        $changed = $true
    }
    if (!$changed) { return $false }
    $out = [string]::Join($nl, $lines)
    if ($hadTrailingNl -or $lines.Count -gt 0) { $out += $nl }
    [IO.File]::WriteAllText($IniPath, $out, (New-Object Text.UTF8Encoding $false))
    return $true
}

function Initialize-CoopIni {
    param(
        [Parameter(Mandatory)][string]$DataDir,
        [string]$GameDir = '',
        [switch]$Exclusive,
        [switch]$CreateIfMissing
    )
    $ini = Join-Path $DataDir 'savagewind.ini'
    if (!(Test-Path -LiteralPath $ini) -and $GameDir) {
        $src = Join-Path $GameDir 'savagewind.ini'
        if (Test-Path -LiteralPath $src) {
            if (!(Test-Path -LiteralPath $DataDir)) { New-Item -ItemType Directory -Path $DataDir | Out-Null }
            Copy-Item -LiteralPath $src -Destination $ini
        }
    }
    if (!(Test-Path -LiteralPath $ini)) {
        if (!$CreateIfMissing -or $Exclusive -or $env:SAVAGEWIND_COOP_EXCLUSIVE -eq '1') { return $false }
        if (!(Test-Path -LiteralPath $DataDir)) { New-Item -ItemType Directory -Path $DataDir | Out-Null }
        $nl = "`r`n"
        [IO.File]::WriteAllText($ini, "settings_version = 4${nl}fullscreen_mode = borderless${nl}", (New-Object Text.UTF8Encoding $false))
        return $true
    }
    return Set-CoopBorderlessIni -IniPath $ini -Exclusive:$Exclusive
}

function Test-CoopSwmmIniDisabled([string]$DataDir, [string]$GameDir) {
    $ini = ''
    if ($DataDir) {
        $cand = Join-Path $DataDir 'savagewind.ini'
        if (Test-Path -LiteralPath $cand -PathType Leaf) { $ini = $cand }
    }
    if (!$ini -and $GameDir) {
        $cand = Join-Path $GameDir 'savagewind.ini'
        if (Test-Path -LiteralPath $cand -PathType Leaf) { $ini = $cand }
    }
    if (!$ini) { return $false }
    $disabled = $false
    foreach ($line in Get-Content -LiteralPath $ini) {
        if ($line -match '^\s*swmm_mods\s*=\s*(.*?)\s*$') {
            $v = $Matches[1].Trim().ToLowerInvariant()
            $disabled = $v -in @('0','false','off','no')
        }
    }
    return $disabled
}

function Test-CoopSwmmActiveMods([string]$Dir) {
    if (!$Dir) { return $false }
    $list = Join-Path $Dir 'savagewind-mods.txt'
    if (!(Test-Path -LiteralPath $list -PathType Leaf)) { return $false }
    foreach ($line in Get-Content -LiteralPath $list) {
        $t = $line.Trim()
        if ($t.Length -gt 0 -and !$t.StartsWith('#')) { return $true }
    }
    return $false
}

function Get-CoopSwmmDeployDir([string]$YmlPath) {
    if (!$YmlPath -or !(Test-Path -LiteralPath $YmlPath -PathType Leaf)) { return '' }
    $depth = 0
    foreach ($raw in Get-Content -LiteralPath $YmlPath) {
        $line = $raw.TrimEnd("`r", "`n")
        $trimmedLeft = $line.TrimStart(' ')
        if ($trimmedLeft.Length -eq 0 -or $trimmedLeft.StartsWith('#')) { continue }
        $ind = $line.Length - $trimmedLeft.Length
        $key = $trimmedLeft.TrimEnd()
        if ($ind -eq 0) {
            $depth = if ($key -eq 'switch_config:') { 1 } else { 0 }
        } elseif ($depth -ge 1 -and $ind -eq 2) {
            $depth = if ($key -eq 'deploy_config:') { 2 } else { 1 }
        } elseif ($depth -eq 2 -and $ind -eq 4 -and $key.StartsWith('output:')) {
            $v = $key.Substring(7).Trim()
            if ($v.Length -ge 2 -and $v.StartsWith("'") -and $v.EndsWith("'")) {
                $v = $v.Substring(1, $v.Length - 2).Replace("''", "'")
            } elseif ($v.Length -ge 2 -and $v.StartsWith('"') -and $v.EndsWith('"')) {
                $inner = $v.Substring(1, $v.Length - 2)
                $sb = New-Object System.Text.StringBuilder
                for ($i = 0; $i -lt $inner.Length; $i++) {
                    if ($inner[$i] -eq '\' -and ($i + 1) -lt $inner.Length) { $i++ }
                    [void]$sb.Append($inner[$i])
                }
                $v = $sb.ToString()
            } elseif ($v -eq 'null' -or $v -eq '~') {
                $v = ''
            }
            if ($v.Length -gt 3) { $v = $v.TrimEnd('\', '/') }
            return $v
        }
    }
    return ''
}

function Get-CoopSwmmPlusDir([string]$GameDir, [string]$DataDir = '') {
    if ($env:SAVAGEWIND_COOP_SWMMPLUS -eq '0') { return '' }
    if (Test-CoopSwmmIniDisabled $DataDir $GameDir) { return '' }

    $coopDir = if ($DataDir) { Split-Path -Parent $DataDir } elseif ($PSScriptRoot) { $PSScriptRoot } else { '' }
    if ($env:SWMM_LAUNCHED -eq '1' -and $env:SAVAGEWIND_ROMFS_OVERLAY) {
        $inc = $env:SAVAGEWIND_ROMFS_OVERLAY.TrimEnd('\', '/')
        $ownOv = if ($coopDir) { [IO.Path]::GetFullPath((Join-Path $coopDir 'local\overlay')).TrimEnd('\', '/') } else { '' }
        $incFull = try { [IO.Path]::GetFullPath($inc).TrimEnd('\', '/') } catch { $inc }
        $isOwn = $ownOv -and [string]::Equals($incFull, $ownOv, [StringComparison]::OrdinalIgnoreCase)
        if (!$isOwn -and (Test-Path -LiteralPath $inc -PathType Container) -and (Test-CoopSwmmActiveMods $inc)) {
            return $inc
        }
    }

    $cands = New-Object 'System.Collections.Generic.List[string]'
    if ($env:SAVAGEWIND_COOP_SWMM_YML) { $cands.Add($env:SAVAGEWIND_COOP_SWMM_YML) }
    if ($env:SAVAGEWIND_SWMM) {
        $swDir = Split-Path -Parent $env:SAVAGEWIND_SWMM
        if ($swDir -and (Test-Path -LiteralPath (Join-Path $swDir 'config') -PathType Container)) {
            $cands.Add((Join-Path $swDir 'config\settings.yml'))
        }
    }
    if ($GameDir) {
        $cands.Add((Join-Path $GameDir 'SWMM+\config\settings.yml'))
        $gParent = Split-Path -Parent $GameDir
        if ($gParent) { $cands.Add((Join-Path $gParent 'SWMM+\config\settings.yml')) }
    }
    if ($coopDir) { $cands.Add((Join-Path $coopDir 'SWMM+\config\settings.yml')) }
    if ($env:APPDATA -and ($env:SAVAGEWIND_COOP_SWMM_YML -or !$env:SAVAGEWIND_COOP_SWMM_INI)) {
        $cands.Add((Join-Path $env:APPDATA 'SWMM\settings.yml'))
    }

    foreach ($yml in $cands) {
        if (!$yml -or !(Test-Path -LiteralPath $yml -PathType Leaf)) { continue }
        $out = Get-CoopSwmmDeployDir $yml
        if ($out -and (Test-Path -LiteralPath $out -PathType Container)) {
            if (Test-CoopSwmmActiveMods $out) { return $out }
            return ''
        }
    }
    return ''
}

# (2026-12-01) A mod source that changes the player's character look: only its look files may enter the co-op overlay.
# Merging the rest (UI/Voice/Event, e.g. Zelda's Ballad all-in-one) makes every co-op instance crash at boot
# (c0000005 at Pack/Bootup_Graphics.pack; local/dev-1201-150050-17777 on this PC after Zelda was added).
function Test-CoopLookDir([string]$Dir) {
    if (!$Dir) { return $false }
    foreach ($root in @($Dir, (Join-Path $Dir 'romfs'))) {
        foreach ($rel in 'Model\Link.sbfres', 'Model\Link.Tex.sbfres', 'Model\Player_Animation.sbfres',
                         'Actor\Pack\GameROMPlayer.sbactorpack', 'Model\Armor_Default.sbfres') {
            if (Test-Path -LiteralPath (Join-Path $root $rel) -PathType Leaf) { return $true }
        }
        # (the Link model lives inside Pack\TitleBG.pack; a character mod still ships loose armor models)
        foreach ($pat in 'Armor_*.sbfres', 'Link*.sbfres', 'Player_Animation*.sbfres') {
            if (Get-ChildItem -LiteralPath (Join-Path $root 'Model') -Filter $pat -ErrorAction SilentlyContinue | Select-Object -First 1) { return $true }
        }
    }
    return $false
}
# (2026-12-01, per-mod looks) SWMM deploys ONE merged overlay, so two character mods (Linkle + Zelda) overwrite each
# other and the co-op menu gets a single mashed-up "Mod look". SWMM keeps each installed mod's converted package
# (tmp\*.bnp / *.7z, 7z archives) and its profile (profiles\<profile>\profile.yml lists the mods and which are on).
# Extract each enabled mod's package into <data>\looks-cache\<slug> (again only when the archive changes) and hand
# build_overlay.py one --look NAME=DIR per character mod and one --world-mod DIR per other mod.
function Find-CoopArchiveTool {
    foreach ($n in '7z.exe', '7zr.exe', '7za.exe') {
        $c = Get-Command $n -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($c) { return $c.Source }
    }
    foreach ($p in (Join-Path $env:ProgramFiles '7-Zip\7z.exe'), (Join-Path ${env:ProgramFiles(x86)} '7-Zip\7z.exe'),
                   (Join-Path $env:WINDIR 'System32\7zr.exe')) {
        if ($p -and (Test-Path -LiteralPath $p -PathType Leaf)) { return $p }
    }
    return ''
}
function Get-CoopSwmmStorage([string]$MergedOverlay) {
    $cands = @()
    if ($MergedOverlay) { $cands += (Split-Path -Parent $MergedOverlay.TrimEnd('\', '/')) }
    if ($env:APPDATA) {
        $yml = Join-Path $env:APPDATA 'SWMM\settings.yml'
        if (Test-Path -LiteralPath $yml -PathType Leaf) {
            foreach ($line in Get-Content -LiteralPath $yml) {
                if ($line -match '^storage_dir:\s*(.+?)\s*$') { $cands += $Matches[1].Trim('"', "'"); break }
            }
        }
    }
    if ($env:LOCALAPPDATA) { $cands += (Join-Path $env:LOCALAPPDATA 'SWMM') }
    foreach ($c in $cands) {
        if ($c -and (Test-Path -LiteralPath (Join-Path $c 'profiles') -PathType Container) -and (Test-Path -LiteralPath (Join-Path $c 'tmp') -PathType Container)) { return $c }
    }
    return ''
}
function Get-CoopSwmmProfileName {
    $yml = if ($env:APPDATA) { Join-Path $env:APPDATA 'SWMM\settings.yml' } else { '' }
    if ($yml -and (Test-Path -LiteralPath $yml -PathType Leaf)) {
        $inSwitch = $false
        foreach ($line in Get-Content -LiteralPath $yml) {
            if ($line -match '^switch_config:') { $inSwitch = $true; continue }
            if ($inSwitch -and $line -match '^\S') { break }
            if ($inSwitch -and $line -match '^\s+profile:\s*(\S+)') { return $Matches[1].Trim('"', "'") }
        }
    }
    return 'Default'
}
# The enabled mods of a SWMM profile.yml (Id, Name). Line based: there is no YAML library on the players' PCs.
function Get-CoopSwmmEnabledMods([string]$ProfileYml) {
    $mods = New-Object 'System.Collections.Generic.List[object]'
    $cur = $null; $inMods = $false; $inOpts = $false
    foreach ($line in Get-Content -LiteralPath $ProfileYml) {
        if ($line -match '^mods:\s*$') { $inMods = $true; continue }
        if ($inMods -and $line -match '^\S') { break }
        if (!$inMods) { continue }
        if ($line -match '^  (\d+):\s*$') { $cur = [pscustomobject]@{ Id = $Matches[1]; Name = ''; Enabled = $false; Options = (New-Object 'System.Collections.Generic.List[string]') }; $mods.Add($cur); $inOpts = $false; continue }
        if (!$cur) { continue }
        # (2026-12-02) the options ticked in SWMM (enabled_options: "- name/path" entries; Linkle's Umbrella Glider)
        if ($line -match '^    enabled_options:') { $inOpts = $true; continue }
        if ($inOpts -and $line -match '^ {0,4}[^ -]') { $inOpts = $false }
        if ($inOpts -and $line -match '^ {4,6}-? *path:\s*(.+?)\s*$') { $cur.Options.Add($Matches[1].Trim('"', "'")); continue }
        if ($line -match '^      name:\s*(.+?)\s*$' -and !$cur.Name) { $cur.Name = $Matches[1].Trim('"', "'"); continue }
        if ($line -match '^    enabled:\s*(\w+)\s*$') { $cur.Enabled = ($Matches[1] -eq 'true') }
    }
    return @($mods | Where-Object { $_.Enabled -and $_.Name })
}
function Get-CoopNormName([string]$s) { return ($s.ToLowerInvariant() -replace '[^a-z0-9]', '') }
function Get-CoopLookName([string]$ModName) {
    $n = ($ModName -replace '\s*[\(\[].*$', '') -replace '\s*&.*$', ''
    $n = $n -replace '(?i)\s+mod\s*$', ''
    $n = $n -replace '(?i)^the\s+', ''  # ("The Linkle Mod" -> Linkle; two mods of one name get "Linkle 2" in the caller)
    $n = ($n -replace '[^A-Za-z0-9 _-]', '').Trim()
    if ($n.Length -gt 24) { $n = $n.Substring(0, 24).Trim() }
    if (!$n) { $n = 'Mod look' }
    return $n
}
function Resolve-CoopRomfsRoot([string]$BaseDir) {
    foreach ($sub in '01007EF00011E000\romfs', 'romfs') {
        $p = Join-Path $BaseDir $sub
        if (Test-Path -LiteralPath $p -PathType Container) { return $p }
    }
    foreach ($d in 'Actor', 'Model', 'Pack', 'Event', 'Sound', 'UI', 'System', 'Map', 'Physics', 'Message', 'Effect') {
        if (Test-Path -LiteralPath (Join-Path $BaseDir $d) -PathType Container) { return $BaseDir }
    }
    return ''
}
function Expand-CoopModPackage([string]$Archive, [string]$CacheDir, [string[]]$Options = @()) {
    # (2026-12-02) also the SWMM options ticked for this mod (options\<path>\01007EF00011E000\romfs in the package).
    # Returns @(main romfs dir, option romfs dirs...) or @() when the package could not be unpacked.
    $fi = Get-Item -LiteralPath $Archive
    $isZip = [string]::Equals($fi.Extension, '.zip', [StringComparison]::OrdinalIgnoreCase)
    $Options = @($Options | Where-Object { $_ -and $_ -notmatch '[\\/:*?"<>|]|^\.' })
    $stampText = "$($fi.Length)|$($fi.LastWriteTimeUtc.Ticks)|4|$($Options -join ';')"
    $stampFile = Join-Path $CacheDir '.stamp'
    $optDirs = @($Options | ForEach-Object { Join-Path $CacheDir "options\$_\01007EF00011E000\romfs" })
    if ((Test-Path -LiteralPath $stampFile -PathType Leaf) -and ((Get-Content -LiteralPath $stampFile -TotalCount 1) -eq $stampText)) {
        $cachedRomfs = Resolve-CoopRomfsRoot $CacheDir
        if ($cachedRomfs) {
            return @(@($cachedRomfs) + @($optDirs | Where-Object { Test-Path -LiteralPath $_ -PathType Container }))
        }
    }
    $tool = Find-CoopArchiveTool
    if (!$tool -and !$isZip) {
        Write-Host "mods: 7-Zip (7z.exe) is required to unpack $([IO.Path]::GetFileName($Archive)) (Windows tar.exe does not support LZMA). Install 7-Zip from https://www.7-zip.org/ and restart."
        return @()
    }
    $tmp = $CacheDir + '.part'
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $CacheDir -Recurse -Force -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force -Path $tmp | Out-Null
    $rc = 0
    if ($tool) {
        if ($isZip) {
            & $tool x -y -bd "-o$tmp" $Archive | Out-Null
        } else {
            $incl = @('-ir!01007EF00011E000\romfs\*', '-i!logs\*') + @($Options | ForEach-Object { "-ir!options\$_\01007EF00011E000\romfs\*" })
            & $tool x -y -bd "-o$tmp" $Archive @incl | Out-Null
        }
        $rc = $LASTEXITCODE
    } else {
        try {
            Add-Type -AssemblyName System.IO.Compression.FileSystem
            [System.IO.Compression.ZipFile]::ExtractToDirectory($Archive, $tmp)
        } catch {
            $rc = 1
        }
    }
    $foundRomfs = if (!$rc) { Resolve-CoopRomfsRoot $tmp } else { '' }
    if ($rc -or !$foundRomfs) {
        Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
        return @()
    }
    Move-Item -LiteralPath $tmp -Destination $CacheDir
    Set-Content -LiteralPath $stampFile -Value $stampText -Encoding ASCII
    $romfs = Resolve-CoopRomfsRoot $CacheDir
    $have = @($optDirs | Where-Object { Test-Path -LiteralPath $_ -PathType Container })
    if ($have.Count -lt $optDirs.Count) { Write-Host "mods: $($optDirs.Count - $have.Count) ticked SWMM option(s) not found in $([IO.Path]::GetFileName($Archive))" }
    return @(@($romfs) + $have)
}
# Returns the build_overlay.py arguments (--look NAME=DIR ..., --world-mod DIR ...) or @() when no per-mod sources could
# be found (the caller then keeps the old single merged look).
function Get-CoopSwmmPerModArgs([string]$MergedOverlay, [string]$DataDir) {
    if ($env:SAVAGEWIND_COOP_PERMOD -eq '0' -or !$DataDir) { Write-Host 'mods: per-mod looks are off (SAVAGEWIND_COOP_PERMOD=0)'; return @() }
    $storage = Get-CoopSwmmStorage $MergedOverlay
    if (!$storage) { Write-Host "mods: no SWMM storage (profiles + tmp folders) found next to $MergedOverlay; using its merged look"; return @() }
    $yml = Join-Path $storage ('profiles\' + (Get-CoopSwmmProfileName) + '\profile.yml')
    if (!(Test-Path -LiteralPath $yml -PathType Leaf)) { Write-Host "mods: no SWMM profile file $yml; using the merged look"; return @() }
    $mods = @(Get-CoopSwmmEnabledMods $yml)
    Write-Host "mods: SWMM storage $storage, $($mods.Count) enabled mod(s): $(($mods | ForEach-Object { $_.Name }) -join '; ')"
    if (!$mods.Count) { return @() }
    $pkgs = @(Get-ChildItem -LiteralPath (Join-Path $storage 'tmp') -File -ErrorAction SilentlyContinue |
        Where-Object { $_.Extension -in '.bnp', '.7z', '.zip' })
    # package -> the enabled mod whose name starts the same way (longest common start, at least 8 letters)
    $byMod = @{}
    foreach ($pk in $pkgs) {
        $stem = Get-CoopNormName (([IO.Path]::GetFileNameWithoutExtension($pk.Name) -replace '^install_', '') -replace '_[0-9a-f]{5}$', '')
        $best = $null; $bestLen = 7
        foreach ($m in $mods) {
            $nn = Get-CoopNormName $m.Name
            $k = 0
            while ($k -lt $stem.Length -and $k -lt $nn.Length -and $stem[$k] -eq $nn[$k]) { $k++ }
            if ($k -gt $bestLen) { $best = $m; $bestLen = $k }
        }
        if (!$best) { continue }
        # two packages of one mod (a standalone and an all-in-one): keep the bigger one
        if (!$byMod.ContainsKey($best.Id) -or $byMod[$best.Id].Length -lt $pk.Length) { $byMod[$best.Id] = $pk }
    }
    Write-Host "mods: converted packages in tmp: $(($pkgs | ForEach-Object { $_.Name }) -join '; ')"
    $cache = Join-Path $DataDir 'looks-cache'
    $lookArgs = @(); $worldArgs = @(); $used = @{}; $skipped = 0
    foreach ($m in $mods) {
        if (!$byMod.ContainsKey($m.Id)) {
            # (a mod of the same family as one that has a package, e.g. Zelda's standalone and all-in-one: one look is enough)
            $nn = Get-CoopNormName $m.Name
            $fam = @($mods | Where-Object { $_.Id -ne $m.Id -and $byMod.ContainsKey($_.Id) -and (Get-CoopNormName $_.Name).StartsWith($nn.Substring(0, [Math]::Min(8, $nn.Length))) })
            if (!$fam.Count) { Write-Host "mods: no converted package found for SWMM mod '$($m.Name)'; will fall back to merged overlay"; $skipped++ }
            continue
        }
        $pk = $byMod[$m.Id]
        $slug = Get-CoopNormName $m.Name
        if (!$slug) { $slug = $m.Id }
        $dirs = @(Expand-CoopModPackage $pk.FullName (Join-Path $cache $slug) @($m.Options))
        $dir = if ($dirs.Count) { $dirs[0] } else { '' }
        if (!$dir) { Write-Host "mods: could not unpack $($pk.Name) for '$($m.Name)'; will fall back to merged overlay"; $skipped++; continue }
        if (Test-CoopLookDir $dir) {
            $nm = Get-CoopLookName $m.Name
            $base = $nm; $i = 2
            while ($used.ContainsKey($nm.ToLowerInvariant())) { $nm = "$base $i"; $i++ }
            $used[$nm.ToLowerInvariant()] = $true
            Write-Host "mods: '$($m.Name)' <- $($pk.Name): character look '$nm'"
            $lookArgs += @('--look', "$nm=$dir")
            foreach ($od in @($dirs | Select-Object -Skip 1)) { $lookArgs += @('--look-option', "$nm=$od") }
            if ($dirs.Count -gt 1) { Write-Host "mods: '$nm' with its ticked SWMM option(s): $(($m.Options) -join '; ')" }
        } else {
            Write-Host "mods: '$($m.Name)' <- $($pk.Name): world mod"
            $worldArgs += @('--world-mod', $dir)
        }
    }
    if (!$lookArgs.Count) { Write-Host 'mods: no character look among the SWMM mods; using the merged overlay'; return @() }
    $extra = @()
    if ($skipped -gt 0 -and $MergedOverlay -and (Test-Path -LiteralPath $MergedOverlay -PathType Container)) {
        Write-Host "mods: $skipped SWMM mod(s) had no standalone romfs package; merging their non-look files from $MergedOverlay"
        $extra += @('--world-mod-fallback', $MergedOverlay)
    }
    $manifest = if ($MergedOverlay) { Join-Path $MergedOverlay 'savagewind-mods.txt' } else { '' }
    if ($manifest -and (Test-Path -LiteralPath $manifest -PathType Leaf)) {
        $extra += @('--swmm-manifest', $manifest)
    }
    return @($lookArgs + $worldArgs + $extra)
}
function Get-CoopModArgs([string]$GameDir, [string]$DataDir = '') {
    $modArgs = @()
    if ($env:SAVAGEWIND_COOP_MODS -eq '0') { return $modArgs }
    $swmmPlus = Get-CoopSwmmPlusDir $GameDir $DataDir
    $perMod = if ($swmmPlus) { @(Get-CoopSwmmPerModArgs $swmmPlus $DataDir) } else { @() }
    if ($perMod.Count) {
        $modArgs += $perMod  # (one look per character mod; see Get-CoopSwmmPerModArgs)
    } elseif ($swmmPlus) {
        $modArgs += @('--mods', $swmmPlus)
        if (Test-CoopLookDir $swmmPlus) { $modArgs += '--looks-only' }
    } elseif (!(Test-CoopSwmmIniDisabled $DataDir $GameDir)) {
        $ini = if ($env:SAVAGEWIND_COOP_SWMM_INI) { $env:SAVAGEWIND_COOP_SWMM_INI } elseif (!$env:SAVAGEWIND_COOP_SWMM_YML -and $env:APPDATA) { Join-Path $env:APPDATA 'SWMM\loader.ini' } else { '' }
        if ($ini -and (Test-Path -LiteralPath $ini -PathType Leaf)) {
            $enabled = $true; $ov = ''
            foreach ($line in Get-Content -LiteralPath $ini) {
                if ($line -match '^\s*([^=]+?)\s*=\s*(.*?)\s*$') {
                    $k = $Matches[1].Trim().ToLowerInvariant(); $v = $Matches[2].Trim()
                    if ($k -eq 'enabled') { $enabled = $v.ToLowerInvariant() -notin @('0','false','off','no') }
                    elseif ($k -eq 'overlay') { $ov = $v.TrimEnd('\','/') }
                }
            }
            if ($enabled -and $ov -and (Test-Path -LiteralPath $ov -PathType Container)) {
                $modArgs += @('--mods', $ov)
                if (Test-CoopLookDir $ov) { $modArgs += '--looks-only' }
            }
        }
    }
    if ($env:SAVAGEWIND_COOP_MODSTAB -ne '0') {
        if ($DataDir -and ![string]::Equals($DataDir, $GameDir, [StringComparison]::OrdinalIgnoreCase) -and (Test-Path -LiteralPath (Join-Path $DataDir 'mods.txt') -PathType Leaf)) {
            $modArgs += @('--mods-root', $DataDir)
        }
        if ($GameDir -and (Test-Path -LiteralPath (Join-Path $GameDir 'mods.txt') -PathType Leaf)) {
            $modArgs += @('--mods-root', $GameDir)
        }
        if ($modArgs -contains '--mods-root') { $modArgs += '--split-mods' }  # (a character mod in the Mods tab gets its own look)
    }
    return $modArgs
}
