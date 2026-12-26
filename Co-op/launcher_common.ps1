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
    # (dev: COOP_DEV_BUILD = another source build's folder, e.g. a pull request's test build)
    $devDir = if ($env:COOP_DEV_BUILD) { $env:COOP_DEV_BUILD } else { Join-Path $Root 'upstream\build' }
    $dev = Join-Path $devDir 'savagewind.exe'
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
    $library = if ($sourceBuild) { Join-Path $devDir 'swgame.dll' } else { Join-Path $Game 'extracted\swgame.dll' }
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

# (#101, 2026-12-09) %APPDATA% / %LOCALAPPDATA% for the SWMM+ lookups. With a non-ASCII Windows user name
# (a user folder named in Chinese) the paths built from these variables failed Test-Path in the launcher's PowerShell 5.1,
# so SWMM+ looked absent and every start rebuilt the co-op files without its mods, silently. When the variable's
# folder does not answer, the folder Windows itself reports ([Environment]::GetFolderPath) is used instead.
# (Tests point $env:APPDATA at a scratch folder that exists: then nothing changes.) SAVAGEWIND_COOP_APPDIRS=0: off.
function Get-CoopUserDir([string]$Name) {
    $v = [Environment]::GetEnvironmentVariable($Name)
    if ($env:SAVAGEWIND_COOP_APPDIRS -eq '0') { return $v }
    if ($v -and (Test-Path -LiteralPath $v -PathType Container)) { return $v }
    $sf = if ($Name -eq 'APPDATA') { [Environment+SpecialFolder]::ApplicationData } else { [Environment+SpecialFolder]::LocalApplicationData }
    $w = try { [Environment]::GetFolderPath($sf) } catch { '' }
    if ($w -and (Test-Path -LiteralPath $w -PathType Container)) {
        if (!$script:CoopUserDirSaid) { $script:CoopUserDirSaid = @{} }
        if (!$script:CoopUserDirSaid[$Name]) {
            $script:CoopUserDirSaid[$Name] = $true
            Write-Host "mods: %$Name% did not open; using the folder Windows reports for it"
        }
        return $w
    }
    return $v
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
    $appData = Get-CoopUserDir 'APPDATA'
    $useAppData = $env:SAVAGEWIND_COOP_SWMM_YML -or !$env:SAVAGEWIND_COOP_SWMM_INI
    if ($appData -and $useAppData) {
        $cands.Add((Join-Path $appData 'SWMM\settings.yml'))
    }

    foreach ($yml in $cands) {
        if (!$yml -or !(Test-Path -LiteralPath $yml -PathType Leaf)) { continue }
        $out = Get-CoopSwmmDeployDir $yml
        if ($out -and (Test-Path -LiteralPath $out -PathType Container)) {
            if (Test-CoopSwmmActiveMods $out) { return $out }
            return ''
        }
        # (#101) the settings were found but not the folder they name: said, so it is not silent
        if ($out) { Write-Host "mods: WARNING: SWMM+'s settings ($yml) name the output folder $out, which does not open" }
    }
    # (#101, the reporter's suggestion) no settings file answered: SWMM+'s storage folder (profiles + tmp), whose
    # overlay\ is SWMM+'s default output, when it holds an enabled mod list
    if ($useAppData -and $env:SAVAGEWIND_COOP_APPDIRS -ne '0') {
        $st = Get-CoopSwmmStorage ''
        if ($st) {
            $ov = Join-Path $st 'overlay'
            if ((Test-Path -LiteralPath $ov -PathType Container) -and (Test-CoopSwmmActiveMods $ov)) {
                Write-Host "mods: SWMM+'s settings file did not open; its mods come from $ov"
                return $ov
            }
        }
    }
    return ''
}

# (#69, 2026-12-06) SWMM's slim packages (e.g. the HD Texture Pack) hold files packed for SWMM: Zstandard-compressed and
# renamed (Model/X.Tex.bfres for the game's Yaz0 Model/X.Tex.sbfres). SWMM converts them when it merges; the game can
# not read them as they are. $true when one of the first $Max files under $Dir starts with the Zstandard magic.
# (#89) the game paths an SWMM package declares (manifest.yml "content:" and "aoc:" lists), as @(rel paths); aoc ones
# get an 'aoc/' prefix like SWMM's merged overlay
function Get-CoopSwmmManifestPaths([string]$Dir) {
    $out = @()
    # (#89) a SWMM 0.2.6 slim zip's manifest is kept beside the romfs folder (Expand-CoopZipParts)
    $side = if ($Dir) { Join-Path (Split-Path -Parent $Dir.TrimEnd('\', '/')) 'swmm-manifest.yml' } else { '' }
    foreach ($mf in @((Join-Path $Dir 'manifest.yml'), (Join-Path $Dir 'metadata\manifest.yml'), $side)) {
        if (!$mf) { continue }
        if (!(Test-Path -LiteralPath $mf -PathType Leaf)) { continue }
        $sect = ''
        foreach ($line in [IO.File]::ReadAllLines($mf)) {
            if ($line -match '^(content|aoc)\s*:') { $sect = $Matches[1]; continue }
            # (#89, 2026-12-08) SWMM writes the list items unindented ("- Event/X.sbeventpack"): those are items, not a
            # new key (every SWMM manifest read as empty, so a packed world mod fell back to the whole merged overlay)
            if ($line -match '^[^\s-]') { $sect = ''; continue }
            if ($sect -and $line -match '^\s*-\s*(.+?)\s*$') {
                $p = $Matches[1].Trim('''', '"').Replace('\', '/').TrimStart('/')
                if (!$p -or $p.Contains('..')) { continue }
                # (#98, 2026-12-09) the aoc: items are relative to the DLC folder (Voice/..., Pack/AocMainField.pack), which
                # SWMM's merged overlay keeps as aoc/0010/ ("aoc/Pack/..." was never found there)
                $out += $(if ($sect -eq 'aoc') { $(if ($p -match '^(?i)0010/') { "aoc/$p" } else { "aoc/0010/$p" }) } else { $p })
            }
        }
        break
    }
    return $out
}

# (#89) a packed (Zstandard) world mod: only ITS files, as SWMM converted them in its merged overlay, go into a folder
# of their own (hard links when possible). Taking the whole merged overlay brought the character mods' text, icons
# and boot packs back in and crashed the game at boot. Returns the folder, or '' when none of its files are there.
function New-CoopSwmmTargetedLayer([string]$Name, [string]$Dir, [string]$MergedOverlay, [string]$Cache) {
    if (!$MergedOverlay -or !(Test-Path -LiteralPath $MergedOverlay -PathType Container)) { return '' }
    # its own files, as SWMM packed them (Model/X.bfres.zst), name the merged overlay's converted ones (Model/X.sbfres)
    # (#89, 2026-12-08) the manifest names what SWMM merged the mod's files into (Epona Equipment Unlock: 4
    # Event/*.sbeventpack). Not the shared packs and player/armor files: SWMM's merged copies of those also hold the
    # character mods' changes (that mix crashed the boot, see above); those still come per file as before.
    $paths = @(Get-CoopSwmmManifestPaths $Dir | Where-Object {
        $env:SAVAGEWIND_COOP_MANIFESTLAYER -ne '0' -and
        $_ -notmatch '^(?i)(Pack/|aoc/[^/]+/Pack/|Actor/Pack/(Armor_|GameROMPlayer|Dm_)|Model/(Link|Armor_|Player_)|Sound/Resource/PlayerVoice|System/)' })
    $seen = @{}
    foreach ($p in $paths) { $seen[$p.ToLowerInvariant()] = 1 }
    try {
        foreach ($f in [IO.Directory]::EnumerateFiles($Dir, '*', [IO.SearchOption]::AllDirectories)) {
            $rel = $f.Substring($Dir.TrimEnd('\', '/').Length + 1).Replace('\', '/')
            if ($rel -match '^(manifest|meta|swmm-origin)\.yml$') { continue }
            $rel = $rel -replace '\.zst?$', ''
            $cands = @($rel)
            if ($rel -match '^(.*\.)([^./]+)$' -and !$Matches[2].StartsWith('s')) { $cands = @(($Matches[1] + 's' + $Matches[2]), $rel) }
            $hit = @($cands | Where-Object { Test-Path -LiteralPath (Join-Path $MergedOverlay $_) -PathType Leaf }) | Select-Object -First 1
            $p = if ($hit) { $hit } else { $cands[0] }
            if (!$seen.ContainsKey($p.ToLowerInvariant())) { $seen[$p.ToLowerInvariant()] = 1; $paths += $p }
        }
    } catch {}
    if (!$paths.Count) { Write-Host "mods: '$Name': no files in its package"; return '' }
    $slug = Get-CoopNormName $Name
    if (!$slug) { $slug = 'mod' }
    $dst = Join-Path $Cache "$slug-merged"
    if (Test-Path -LiteralPath $dst) { Remove-Item -LiteralPath $dst -Recurse -Force -ErrorAction SilentlyContinue }
    $found = 0; $missing = @()
    foreach ($p in $paths) {
        $src = Join-Path $MergedOverlay $p
        if (!(Test-Path -LiteralPath $src -PathType Leaf)) { $missing += $p; continue }
        $to = Join-Path $dst $p
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $to) | Out-Null
        try { New-Item -ItemType HardLink -Path $to -Target $src -ErrorAction Stop | Out-Null }
        catch { Copy-Item -LiteralPath $src -Destination $to -Force }
        if ($found -lt 8) { Write-Host "mods: '$Name': $p (from SWMM's merged overlay)" }
        $found++
    }
    if ($found -gt 8) { Write-Host "mods: '$Name': ... $($found - 8) more files" }
    $script:CoopTargetMissing = $missing.Count
    if ($missing.Count) { Write-Host "mods: '$Name': $($missing.Count) of its $($paths.Count) files are not in SWMM's merged overlay (e.g. $($missing[0]))" }
    if (!$found) { return '' }
    Write-Host "mods: '$Name': only its own $found files are taken from SWMM's merged overlay"
    return $dst
}

function Test-CoopZstdTree([string]$Dir, [int]$Max = 300) {
    if (!$Dir -or !(Test-Path -LiteralPath $Dir -PathType Container)) { return $false }
    $n = 0
    try {
        foreach ($f in [IO.Directory]::EnumerateFiles($Dir, '*', [IO.SearchOption]::AllDirectories)) {
            if (++$n -gt $Max) { break }
            $fs = $null
            try {
                $fs = [IO.File]::OpenRead($f)
                $b = New-Object byte[] 4
                if ($fs.Read($b, 0, 4) -eq 4 -and $b[0] -eq 0x28 -and $b[1] -eq 0xB5 -and $b[2] -eq 0x2F -and $b[3] -eq 0xFD) { return $true }
            } catch {} finally { if ($fs) { $fs.Dispose() } }
        }
    } catch {}
    return $false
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
# (#88, HD texture pack read as a character: 2 h build, 49 GiB) A texture pack retextures everything, Link and the
# armors too, so it has the player model files a character mod has. A character mod is mostly player models (on this
# PC: Linkle 97 of 97, Zelda 68 of 107); an HD pack 56 of 1999. A mod with at least 200 models of which under a third
# are player models (Armor_*, Link*, Player_*) is a world mod. Returns @(models, player models).
function Get-CoopModelCounts([string]$Dir) {
    $all = 0; $pl = 0
    if (!$Dir) { return @(0, 0) }
    foreach ($root in @($Dir, (Join-Path $Dir 'romfs'))) {
        $md = Join-Path $root 'Model'
        if (!(Test-Path -LiteralPath $md -PathType Container)) { continue }
        foreach ($f in [System.IO.Directory]::EnumerateFiles($md)) {
            $n = [System.IO.Path]::GetFileName($f)
            if ($n -notmatch '\.s?bfres$') { continue }
            $all++
            if ($n -match '^(Armor_|Link|Player_)') { $pl++ }
        }
    }
    return @($all, $pl)
}
function Test-CoopWorldPack([int[]]$Counts) { return ($Counts[0] -ge 200 -and $Counts[1] * 3 -lt $Counts[0]) }
# (#78) the same for SWMM's packed copy of a mod (UKMM format: Model\X.bfres for the game's Model\X.sbfres)
function Test-CoopSwmmPackedLookDir([string]$Dir) {
    if (!$Dir) { return $false }
    foreach ($pat in 'Armor_*.bfres', 'Link*.bfres') {
        if (Get-ChildItem -LiteralPath (Join-Path $Dir 'Model') -Filter $pat -ErrorAction SilentlyContinue | Select-Object -First 1) { return $true }
    }
    return $false
}
# (2026-12-01, per-mod looks) SWMM deploys ONE merged overlay, so two character mods (Linkle + Zelda) overwrite each
# other and the co-op menu gets a single mashed-up "Mod look". SWMM keeps each installed mod's converted package
# (tmp\*.bnp / *.7z, 7z archives) and its profile (profiles\<profile>\profile.yml lists the mods and which are on).
# Extract each enabled mod's package into <data>\looks-cache\<slug> (again only when the archive changes) and hand
# build_overlay.py one --look NAME=DIR per character mod and one --world-mod DIR per other mod.
# (2026-12-04, #44) every usable tool, best first: a 7-Zip (also one put in coop-dev\tools\), then Windows tar.exe LAST
# (Windows' bsdtar is often built without LZMA and cannot read SWMM's 7z packages: "Not found in archive").
function Find-CoopArchiveTools {
    $found = New-Object 'System.Collections.Generic.List[string]'
    $add = { param($p) if ($p -and (Test-Path -LiteralPath $p -PathType Leaf) -and !($found -contains $p)) { $found.Add($p) } }
    foreach ($n in '7z.exe', '7zr.exe', '7za.exe') {
        $c = Get-Command $n -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($c) { & $add $c.Source }
    }
    $here = if ($PSScriptRoot) { $PSScriptRoot } else { '' }
    $pf = @()
    if ($env:ProgramFiles) { $pf += (Join-Path $env:ProgramFiles '7-Zip\7z.exe') }
    if (${env:ProgramFiles(x86)}) { $pf += (Join-Path ${env:ProgramFiles(x86)} '7-Zip\7z.exe') }
    if ($env:ProgramW6432) { $pf += (Join-Path $env:ProgramW6432 '7-Zip\7z.exe') }
    if ($here) { $pf += (Join-Path $here 'tools\7zr.exe'), (Join-Path $here 'tools\7za.exe'), (Join-Path $here 'tools\7z.exe') }
    if ($env:WINDIR) { $pf += (Join-Path $env:WINDIR 'System32\7zr.exe') }
    foreach ($p in $pf) { & $add $p }
    if ($env:WINDIR) { & $add (Join-Path $env:WINDIR 'System32\tar.exe') }
    return @($found)
}
function Find-CoopArchiveTool { $t = @(Find-CoopArchiveTools); if ($t.Count) { return $t[0] } else { return '' } }
# (#44) why the last Expand-CoopModPackage failed, for the launcher's message
$script:CoopUnpackWhy = ''
function Get-CoopSwmmStorage([string]$MergedOverlay) {
    $cands = @()
    if ($MergedOverlay) { $cands += (Split-Path -Parent $MergedOverlay.TrimEnd('\', '/')) }
    $appData = Get-CoopUserDir 'APPDATA'
    if ($appData) {
        $yml = Join-Path $appData 'SWMM\settings.yml'
        if (Test-Path -LiteralPath $yml -PathType Leaf) {
            foreach ($line in Get-Content -LiteralPath $yml) {
                if ($line -match '^storage_dir:\s*(.+?)\s*$') { $cands += $Matches[1].Trim('"', "'"); break }
            }
        }
    }
    $localAppData = Get-CoopUserDir 'LOCALAPPDATA'
    if ($localAppData) { $cands += (Join-Path $localAppData 'SWMM') }
    foreach ($c in $cands) {
        if ($c -and (Test-Path -LiteralPath (Join-Path $c 'profiles') -PathType Container) -and (Test-Path -LiteralPath (Join-Path $c 'tmp') -PathType Container)) { return $c }
    }
    return ''
}
function Get-CoopSwmmProfileName {
    $appData = Get-CoopUserDir 'APPDATA'
    $yml = if ($appData) { Join-Path $appData 'SWMM\settings.yml' } else { '' }
    if ($yml -and (Test-Path -LiteralPath $yml -PathType Leaf)) {
        $inSwitch = $false
        foreach ($line in Get-Content -LiteralPath $yml) {
            if ($line -match '^switch_config:') { $inSwitch = $true; continue }
            if ($inSwitch -and $line -match '^\S') { break }
            # (2026-12-08) the whole name: a profile with a space ("Coop test") was cut to "Coop", so the per-mod
            # looks were skipped and the merged overlay used
            if ($inSwitch -and $line -match '^\s+profile:\s*(.+?)\s*$') { return $Matches[1].Trim('"', "'") }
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
        if ($line -match '^  (\d+):\s*$') { $cur = [pscustomobject]@{ Id = $Matches[1]; Name = ''; Enabled = $false; Path = ''; Options = (New-Object 'System.Collections.Generic.List[string]') }; $mods.Add($cur); $inOpts = $false; continue }
        if (!$cur) { continue }
        # (2026-12-02) the options ticked in SWMM (enabled_options: "- name/path" entries; Linkle's Umbrella Glider)
        if ($line -match '^    enabled_options:') { $inOpts = $true; continue }
        if ($inOpts -and $line -match '^ {0,4}[^ -]') { $inOpts = $false }
        if ($inOpts -and $line -match '^ {4,6}-? *path:\s*(.+?)\s*$') { $cur.Options.Add($Matches[1].Trim('"', "'")); continue }
        if ($line -match '^      name:\s*(.+?)\s*$' -and !$cur.Name) { $cur.Name = $Matches[1].Trim('"', "'"); continue }
        if ($line -match '^    enabled:\s*(\w+)\s*$') { $cur.Enabled = ($Matches[1] -eq 'true') }
        # (2026-12-08) the package SWMM installed it from (mods\<file>): used before any guess by name
        if ($line -match '^    path:\s*(.+?)\s*$') { $cur.Path = $Matches[1].Trim('"', "'") }
    }
    # (#69) SWMM's priority: the profile's "load_order:" list of mod ids, first = lowest (later mods override it, e.g.
    # an HD texture pack first, the mods that replace some of its files after it). The "mods:" map above is in no set
    # order. Returned highest priority first (build_overlay.py: the first layer with a file wins; savagewind-mods.txt).
    $order = @{}; $inOrder = $false; $i = 0
    foreach ($line in Get-Content -LiteralPath $ProfileYml) {
        if ($line -match '^load_order:\s*$') { $inOrder = $true; continue }
        if ($inOrder -and $line -match '^\S' -and $line -notmatch '^-') { break }
        if ($inOrder -and $line -match '^\s*-\s*(\d+)\s*$') { $order[$Matches[1]] = $i; $i++ }
    }
    $on = @($mods | Where-Object { $_.Enabled -and $_.Name })
    if (!$order.Count) { return $on }
    $k = 0
    $keyed = @($on | ForEach-Object { [pscustomobject]@{ M = $_; P = $(if ($order.ContainsKey($_.Id)) { $order[$_.Id] } else { -1 }); K = $k++ } })
    # (Windows PowerShell 5.1 has no -Stable: the profile's own order breaks ties, mods missing from load_order last)
    return @($keyed | Sort-Object -Property @{ Expression = 'P'; Descending = $true }, @{ Expression = 'K'; Descending = $false } | ForEach-Object { $_.M })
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
# (2026-12-04, #44) unpack the parts of a .zip mod package that per-mod looks use (01007EF00011E000/romfs, logs, the
# ticked options) with .NET. A zip holding a bare top 'romfs/' folder counts as 01007EF00011E000/romfs. $true when the
# romfs folder came out.
function Expand-CoopZipParts([string]$Archive, [string]$Dest, [string[]]$Options = @()) {
    try { Add-Type -AssemblyName System.IO.Compression.FileSystem -ErrorAction Stop } catch { $script:CoopUnpackWhy = 'no .NET zip support'; return $false }
    $root = [IO.Path]::GetFullPath($Dest).TrimEnd('\') + '\'
    $zip = $null
    try {
        $zip = [IO.Compression.ZipFile]::OpenRead($Archive)
        $names = @($zip.Entries | ForEach-Object { $_.FullName.Replace('\', '/') })
        $prefixed = [bool]($names | Where-Object { $_ -like '01007EF00011E000/romfs/*' })
        $bare = !$prefixed -and ($names | Where-Object { $_ -like 'romfs/*' })
        # (#69) SWMM 0.2.6 "swmm-slim-1" zips: the game's paths at the top (Model/..., UI/..., Pack/...), the DLC's under
        # Aoc/0010/, and SWMM's manifest.yml / meta.yml beside them. Read as 01007EF00011E000/romfs/<path> (the DLC as
        # romfs/aoc/0010/, where the overlay keeps add-on files); top-level files (the yml) are not game files.
        $slim = !$prefixed -and !$bare -and (($zip.Comment -like 'swmm-slim*') -or ($names -contains 'meta.yml') -or ($names -contains 'manifest.yml'))
        $want = @('01007EF00011E000/romfs/', 'logs/', '01007EF00011E000/swmm-manifest.yml') + @($Options | ForEach-Object {
            "options/$_/01007EF00011E000/romfs/"; "options/$_/logs/"; "options/$_/01007EF00011E000/swmm-manifest.yml" })
        foreach ($e in $zip.Entries) {
            $n = $e.FullName.Replace('\', '/')
            if ($n -match ':') { continue }  # (#69: an entry named by a drive path, "Q:\...": not a game file)
            if ($bare -and $n -like 'romfs/*') { $n = '01007EF00011E000/' + $n }
            if ($slim) {
                $opt = ''
                foreach ($o in $Options) { if ($n.StartsWith("options/$o/", [StringComparison]::OrdinalIgnoreCase)) { $opt = "options/$o/"; break } }
                $rest = $n.Substring($opt.Length)
                if (!$opt -and $n -like 'options/*') { continue }  # (an option not ticked)
                # (#89, 2026-12-08) SWMM's manifest.yml lists the game files the mod changes as SWMM merged them (Epona
                # Equipment Unlock: its one loose EventFlow file is inside 4 Event/*.sbeventpack): kept beside the romfs
                # folder for New-CoopSwmmTargetedLayer (Get-CoopSwmmManifestPaths)
                if ($rest -like 'logs/*' -and $opt) { $n = $opt + $rest }  # (an option's BNP logs: deepmerge.aamp, discussion 15)
                elseif ($rest -eq 'manifest.yml') { $n = $opt + '01007EF00011E000/swmm-manifest.yml' }
                else {
                    if ($rest -notlike '*/*' -or $rest -like 'logs/*') { continue }  # (manifest.yml, meta.yml, ...)
                    if ($rest -match '^(?i)aoc/') { $rest = 'aoc/' + $rest.Substring(4) }
                    $n = $opt + '01007EF00011E000/romfs/' + $rest
                }
            }
            if (!$e.Name -or !($want | Where-Object { $n.StartsWith($_, [StringComparison]::OrdinalIgnoreCase) })) { continue }
            $target = [IO.Path]::GetFullPath((Join-Path $Dest ($n -replace '/', '\')))
            if (!$target.StartsWith($root, [StringComparison]::OrdinalIgnoreCase)) { continue }  # (no ..\ escapes)
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
            [IO.Compression.ZipFileExtensions]::ExtractToFile($e, $target, $true)
        }
    } catch {
        $script:CoopUnpackWhy = "the zip could not be read: $($_.Exception.Message)"
        return $false
    } finally { if ($zip) { $zip.Dispose() } }
    return (Test-Path -LiteralPath (Join-Path $Dest '01007EF00011E000\romfs') -PathType Container)
}
function Expand-CoopModPackage([string]$Archive, [string]$CacheDir, [string[]]$Options = @()) {
    # (2026-12-02) also the SWMM options ticked for this mod (options\<path>\01007EF00011E000\romfs in the package).
    # Returns @(main romfs dir, option romfs dirs...) or @() when the package could not be unpacked.
    # (#44) 'Continue': setup_coop.ps1 runs with 'Stop', where a tool's stderr line ("Not found in archive") becomes a
    # terminating error in Windows PowerShell 5.1 and ends the whole setup instead of trying the next tool
    $ErrorActionPreference = 'Continue'
    $fi = Get-Item -LiteralPath $Archive
    $Options = @($Options | Where-Object { $_ -and $_ -notmatch '[\\/:*?"<>|]|^\.' })
    # (stamp 5, 2026-12-08: packed looks are converted again to take their voice/animation lists from SWMM's merged overlay)
    # (stamp 6, 2026-12-08: the ticked options' logs\ too, for their deepmerge.aamp; discussion 15)
    # (stamp 8, 2026-12-08: SWMM slim zips' manifest.yml kept as swmm-manifest.yml; #89)
    # (stamp 7, 2026-12-08: a converted folder now keeps its list of packed files for later builds; discussion 15)
    # (stamp 9, 2026-12-10: a packed look keeps its own voice bank, VOICEPACKED; HAIRMERGED writes its hair pack)
    $stampText = "$($fi.Length)|$($fi.LastWriteTimeUtc.Ticks)|9|$($Options -join ';')"
    $stampFile = Join-Path $CacheDir '.stamp'
    $romfs = Join-Path $CacheDir '01007EF00011E000\romfs'
    $optDirs = @($Options | ForEach-Object { Join-Path $CacheDir "options\$_\01007EF00011E000\romfs" })
    if ((Test-Path -LiteralPath $stampFile -PathType Leaf) -and ((Get-Content -LiteralPath $stampFile -TotalCount 1) -eq $stampText) -and (Test-Path -LiteralPath $romfs -PathType Container)) {
        return @(@($romfs) + @($optDirs | Where-Object { Test-Path -LiteralPath (Split-Path (Split-Path $_)) -PathType Container }))
    }
    $script:CoopUnpackWhy = ''
    $tmp = $CacheDir + '.part'
    Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $CacheDir -Recurse -Force -ErrorAction SilentlyContinue
    $magic = ''
    try {
        $fs = [IO.File]::OpenRead($Archive)
        try { $b = New-Object byte[] 4; $n = $fs.Read($b, 0, 4); $magic = (($b[0..([Math]::Max(0, $n - 1))] | ForEach-Object { $_.ToString('x2') }) -join '') } finally { $fs.Dispose() }
    } catch {}
    $ok = $false
    if ($magic.StartsWith('504b')) {
        # (#44) a .zip (SWMM+ "swmm-slim" packages): .NET reads it on every Windows, no 7-Zip needed
        New-Item -ItemType Directory -Force -Path $tmp | Out-Null
        $ok = Expand-CoopZipParts $Archive $tmp $Options
        if (!$ok -and !$script:CoopUnpackWhy) { $script:CoopUnpackWhy = 'the zip has no 01007EF00011E000/romfs folder' }
    } else {
        $tools = @(Find-CoopArchiveTools)
        if (!$tools.Count) { $script:CoopUnpackWhy = 'no 7-Zip found (install 7-Zip from https://www.7-zip.org)' }
        foreach ($tool in $tools) {
            Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
            New-Item -ItemType Directory -Force -Path $tmp | Out-Null
            if ($tool -like '*\tar.exe') {
                $msg = & $tool -xf $Archive -C $tmp '01007EF00011E000/romfs' 2>&1 | Out-String
                $rc = $LASTEXITCODE
                & $tool -xf $Archive -C $tmp 'logs' 2>$null | Out-Null  # (stamp 3: the BNP logs, e.g. logs/aslist.aamp)
                foreach ($o in $Options) { & $tool -xf $Archive -C $tmp "options/$o/01007EF00011E000/romfs" 2>$null | Out-Null; & $tool -xf $Archive -C $tmp "options/$o/logs" 2>$null | Out-Null }
            } else {
                $incl = @('-ir!01007EF00011E000\romfs\*', '-i!logs\*') + @($Options | ForEach-Object { "-ir!options\$_\01007EF00011E000\romfs\*"; "-ir!options\$_\logs\*" })
                $msg = & $tool x -y -bd "-o$tmp" $Archive @incl 2>&1 | Out-String
                $rc = $LASTEXITCODE
            }
            if (!$rc -and (Test-Path -LiteralPath (Join-Path $tmp '01007EF00011E000\romfs') -PathType Container)) { $ok = $true; break }
            $first = (($msg -split "`r?`n") | Where-Object { $_.Trim() } | Select-Object -Last 1)
            Write-Host "mods: $([IO.Path]::GetFileName($tool)) could not unpack $([IO.Path]::GetFileName($Archive)): $first"
            if ($tool -like '*\tar.exe' -and $magic -eq '377abcaf') {
                $script:CoopUnpackWhy = "Windows' tar.exe cannot read 7z (LZMA) packages; install 7-Zip from https://www.7-zip.org"
            } elseif (!$script:CoopUnpackWhy) { $script:CoopUnpackWhy = "$([IO.Path]::GetFileName($tool)) failed: $first" }
        }
    }
    if (!$ok) {
        Remove-Item -LiteralPath $tmp -Recurse -Force -ErrorAction SilentlyContinue
        return @()
    }
    Move-Item -LiteralPath $tmp -Destination $CacheDir
    Set-Content -LiteralPath $stampFile -Value $stampText -Encoding ASCII
    # (an option with no game files, only logs\deepmerge.aamp - the Shield Fix of discussion 15 - counts too)
    $have = @($optDirs | Where-Object { Test-Path -LiteralPath (Split-Path (Split-Path $_)) -PathType Container })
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
        Where-Object { $_.Extension -in '.bnp', '.7z', '.zip' })  # (#44: SWMM+ 0.2.6 "swmm-slim" packages are .zip)
    # (#69, 2026-12-06) SWMM 0.2.6 can leave tmp without a mod's package: the original zip it installed stays in its
    # mods folder (mods\<file> or mods\<folder>\<file>). Used for a mod with no package in tmp (tmp's wins).
    $modsDir = Join-Path $storage 'mods'
    $srcPkgs = @(if (Test-Path -LiteralPath $modsDir -PathType Container) {
        Get-ChildItem -LiteralPath $modsDir -File -Recurse -Depth 3 -ErrorAction SilentlyContinue |
            Where-Object { $_.Extension -in '.bnp', '.7z', '.zip' } })
    # package -> the enabled mod whose name starts the same way (longest common start, at least 8 letters); a package in
    # mods\ is also matched by the folder it is in
    $matchMod = {
        param($pk, [bool]$inMods)
        $stems = @(Get-CoopNormName (([IO.Path]::GetFileNameWithoutExtension($pk.Name) -replace '^install_', '') -replace '_[0-9a-f]{5}$', ''))
        if ($inMods -and $pk.Directory -and $pk.Directory.FullName.TrimEnd('\') -ne $modsDir.TrimEnd('\')) { $stems += (Get-CoopNormName $pk.Directory.Name) }
        $best = $null; $bestLen = 7
        $script:coopMatchLen = 0
        foreach ($stem in $stems) {
            foreach ($m in $mods) {
                $nn = Get-CoopNormName $m.Name
                $k = 0
                while ($k -lt $stem.Length -and $k -lt $nn.Length -and $stem[$k] -eq $nn[$k]) { $k++ }
                if ($k -gt $bestLen) { $best = $m; $bestLen = $k }
            }
        }
        $script:coopMatchLen = $bestLen
        return $best
    }
    $byMod = @{}; $byLen = @{}
    foreach ($pk in $pkgs) {
        $best = & $matchMod $pk $false
        if (!$best) { continue }
        $len = $script:coopMatchLen
        # two packages of one mod: the one whose name matches the mod's better wins (#79: a mod's BCML and UKMM
        # variants both in tmp, the bigger UKMM zip was taken for the enabled BCML mod); the same match: the bigger one
        # (a standalone and an all-in-one)
        if (!$byMod.ContainsKey($best.Id) -or $byLen[$best.Id] -lt $len -or
            ($byLen[$best.Id] -eq $len -and $byMod[$best.Id].Length -lt $pk.Length)) { $byMod[$best.Id] = $pk; $byLen[$best.Id] = $len }
    }
    Write-Host "mods: converted packages in tmp: $(($pkgs | ForEach-Object { $_.Name }) -join '; ')"
    $fromMods = @{}
    foreach ($pk in $srcPkgs) {
        $best = & $matchMod $pk $true
        if (!$best -or ($byMod.ContainsKey($best.Id) -and !$fromMods.ContainsKey($best.Id))) { continue }
        $len = $script:coopMatchLen
        if (!$byMod.ContainsKey($best.Id) -or $byLen[$best.Id] -lt $len -or
            ($byLen[$best.Id] -eq $len -and $byMod[$best.Id].Length -lt $pk.Length)) { $byMod[$best.Id] = $pk; $byLen[$best.Id] = $len; $fromMods[$best.Id] = $true }
    }
    # (#98, 2026-12-09, SWMMTMP) the converted package found in SWMM's tmp for each mod, before the profile's path wins
    # below: when the profile's package turns out packed for SWMM (Zstandard), this readable copy is used instead
    $tmpPk = @{}
    foreach ($id in @($byMod.Keys)) { if (!$fromMods.ContainsKey($id)) { $tmpPk[$id] = $byMod[$id] } }
    # (2026-12-08, discussion 15) the profile names the exact package of each mod (path:): it wins over the name match,
    # which took a bigger 'Zelda's_Ballad_More_...' zip for 'Zelda's Ballad' (its ticked options then not found)
    foreach ($m in $mods) {
        if ($m.Path -and $env:SAVAGEWIND_COOP_SWMMPATH -ne '0' -and [IO.Path]::GetExtension($m.Path) -in '.bnp', '.7z', '.zip' -and
            (Test-Path -LiteralPath $m.Path -PathType Leaf)) {
            $pk = Get-Item -LiteralPath $m.Path
            if (!$byMod.ContainsKey($m.Id) -or $byMod[$m.Id].FullName -ne $pk.FullName) {
                Write-Host "mods: '$($m.Name)' <- $($pk.Name): the package SWMM's profile names"
                $byMod[$m.Id] = $pk; $fromMods[$m.Id] = $true
            }
        }
    }
    if ($fromMods.Count) { Write-Host "mods: packages from SWMM's mods folder (none in tmp): $((@($mods | Where-Object { $fromMods.ContainsKey($_.Id) } | ForEach-Object { "$($_.Name) <- $($byMod[$_.Id].Name)" })) -join '; ')" }
    $cache = Join-Path $DataDir 'looks-cache'
    $lookArgs = @(); $worldArgs = @(); $used = @{}
    $skipped = @(); $lookNames = @(); $worldNames = @(); $whys = @(); $targetArgs = @(); $targetShort = @(); $packedLook = $false
    foreach ($m in $mods) {
        if (!$byMod.ContainsKey($m.Id)) {
            # (a mod of the same family as one that has a package, e.g. Zelda's standalone and all-in-one: one look is enough)
            $nn = Get-CoopNormName $m.Name
            $fam = @($mods | Where-Object { $_.Id -ne $m.Id -and $byMod.ContainsKey($_.Id) -and (Get-CoopNormName $_.Name).StartsWith($nn.Substring(0, [Math]::Min(8, $nn.Length))) })
            if (!$fam.Count) { Write-Host "mods: no converted package found for SWMM mod '$($m.Name)'; taken from SWMM's merged overlay"; $skipped += $m.Name }
            continue
        }
        $pk = $byMod[$m.Id]
        $slug = Get-CoopNormName $m.Name
        if (!$slug) { $slug = $m.Id }
        $dirs = @(Expand-CoopModPackage $pk.FullName (Join-Path $cache $slug) @($m.Options))
        $dir = if ($dirs.Count) { $dirs[0] } else { '' }
        if (!$dir) {
            Write-Host "mods: could not unpack $($pk.Name) for '$($m.Name)': $($script:CoopUnpackWhy); taken from SWMM's merged overlay"
            $skipped += $m.Name
            if ($script:CoopUnpackWhy -and !($whys -contains $script:CoopUnpackWhy)) { $whys += $script:CoopUnpackWhy }
            continue
        }
        $isLook = Test-CoopLookDir $dir
        $mc = Get-CoopModelCounts $dir
        $worldPack = Test-CoopWorldPack $mc
        $hasPlayer = $isLook -or (Test-CoopSwmmPackedLookDir $dir)
        if ($hasPlayer -and $worldPack) {
            Write-Host "mods: '$($m.Name)': a world mod, not a character: only $($mc[1]) of its $($mc[0]) models are Link/armor models (a texture pack retextures those too)"
            $isLook = $false
        } elseif ($hasPlayer) {
            Write-Host "mods: '$($m.Name)': a character mod: $($mc[1]) of its $($mc[0]) models are Link/armor models"
        }
        # (#78) SWMM's own packed copy of a character mod (UKMM format: Model\*.bfres, Zstandard): build_overlay.py reads
        # its models back (with the dictionary in the player's swmm.exe). Like any character look, only its look files
        # are used: NOT added to the merged-overlay fallback (a character mod's UI/Voice/Event from there crashed every
        # co-op game at boot, Pack/Bootup_Graphics.pack, seen in testing). Later runs find the
        # converted .sbfres in the cache: an ordinary look then.
        $zstd = Test-CoopZstdTree $dir
        if ($zstd -and !$isLook -and !$worldPack -and (Test-CoopSwmmPackedLookDir $dir)) {
            Write-Host "mods: '$($m.Name)' <- $($pk.Name): SWMM's packed copy of a character mod: its models are read from it"
            $isLook = $true
            # (its voice / animation lists / armor packs: from SWMM's merged overlay, build_overlay.py --swmm-merged; only
            # when it is the top character mod: the merged copy of a file is the top mod's, e.g. Linkle's above it)
            if (!$lookNames.Count) { $packedLook = $true } else { Write-Host "mods: '$($m.Name)': under another character mod: its voice and animation lists are not taken from SWMM's merged overlay" }
            $zstd = $false
        }
        # (#98, 2026-12-09, SWMMTMP) a packed world mod named by the profile (mods\Better_Link_House.zip) while SWMM's tmp
        # holds a readable converted copy (tmp\better_link_house.zip): that copy, as up to 0.5.7.1. Its packed files
        # matched nothing in the merged overlay, so the WHOLE merged overlay came in, with the character mod's
        # Pack/Title.pack: the plain-Link player's game closed on the title screen.
        $alt = $tmpPk[$m.Id]
        if ($zstd -and !$isLook -and $alt -and $alt.FullName -ne $pk.FullName -and $env:SAVAGEWIND_COOP_SWMMTMP -ne '0') {
            $adirs = @(Expand-CoopModPackage $alt.FullName (Join-Path $cache "$slug-tmp") @($m.Options))
            if ($adirs.Count -and $adirs[0] -and !(Test-CoopZstdTree $adirs[0]) -and !(Test-CoopLookDir $adirs[0])) {
                Write-Host "mods: '$($m.Name)' <- $($alt.Name): the profile's $($pk.Name) is packed for SWMM; its converted copy in SWMM's tmp is used"
                $pk = $alt; $dirs = $adirs; $dir = $adirs[0]; $zstd = $false
            }
        }
        if ($zstd) {
            if (!$isLook) {
                # (#69) its files as SWMM packed them would be new files the game never reads (and broke save loading
                # beside Linkle): SWMM's merged overlay holds them converted. (#89) Only this mod's own files from it.
                Write-Host "mods: '$($m.Name)' <- $($pk.Name): its files are packed for SWMM (Zstandard); taken from SWMM's merged overlay, where SWMM converted them"
                $tl = ''
                $script:CoopTargetMissing = 0
                if ($env:SAVAGEWIND_COOP_TARGETFALLBACK -ne '0') { $tl = New-CoopSwmmTargetedLayer $m.Name $dir $MergedOverlay $cache }
                if ($tl) {
                    $targetArgs += @('--world-fallback', $tl); $worldNames += $m.Name
                    if ($script:CoopTargetMissing -gt 0) { $targetShort += @{ Name = $m.Name; Layer = $tl; Missing = $script:CoopTargetMissing; Dir = $dir } }
                    continue
                }
                $skipped += $m.Name
                continue
            }
            Write-Host "mods: WARNING: '$($m.Name)' <- $($pk.Name): some files are packed for SWMM (Zstandard); the game can not read those"
        }
        if ($isLook) {
            $nm = Get-CoopLookName $m.Name
            $base = $nm; $i = 2
            while ($used.ContainsKey($nm.ToLowerInvariant())) { $nm = "$base $i"; $i++ }
            $used[$nm.ToLowerInvariant()] = $true
            Write-Host "mods: '$($m.Name)' <- $($pk.Name): character look '$nm'"
            $lookArgs += @('--look', "$nm=$dir")
            $lookNames += $m.Name
            foreach ($od in @($dirs | Select-Object -Skip 1)) { $lookArgs += @('--look-option', "$nm=$od") }
            if ($dirs.Count -gt 1) { Write-Host "mods: '$nm' with its ticked SWMM option(s): $(($m.Options) -join '; ')" }
        } else {
            Write-Host "mods: '$($m.Name)' <- $($pk.Name): world mod"
            $worldArgs += @('--world-mod', $dir)
            $worldNames += $m.Name
        }
    }
    # (PACKFALLBACK, 2026-12-15, discussion #15 xmysteriio: Second Wind alone crashed co-op, single player fine) A packed
    # world mod keeps the files that sit INSIDE the game's packs (Actor/ResidentActors.byml is in Pack/Bootup.pack) as
    # loose files; SWMM merges them into its merged Pack/*.pack, which the targeted layer leaves out (character mods'
    # changes ride in those packs). Second Wind: 6023 of its 10078 files dropped, so its other files met stock pack
    # contents. With no character look among the mods there is nothing to keep out: such a mod comes from SWMM's whole
    # merged overlay (as a mod without a package). With a character look it stays as before, with a warning.
    # SAVAGEWIND_COOP_PACKFALLBACK=0: off.
    if ($targetShort.Count -and $env:SAVAGEWIND_COOP_PACKFALLBACK -ne '0') {
        if (!$lookArgs.Count) {
            $drop = @{}
            foreach ($t in $targetShort) {
                $drop[$t.Layer] = 1; $skipped += $t.Name
                $worldNames = @($worldNames | Where-Object { $_ -ne $t.Name })
                Write-Host "mods: '$($t.Name)': $($t.Missing) of its files sit inside the game's packs; no character mod is on, so SWMM's whole merged overlay is used for it"
            }
            $keep = @()
            for ($i = 0; $i -lt $targetArgs.Count; $i += 2) {
                if (!$drop.ContainsKey($targetArgs[$i + 1])) { $keep += @($targetArgs[$i], $targetArgs[$i + 1]) }
            }
            $targetArgs = $keep
        } elseif ($env:SAVAGEWIND_COOP_WORLDPACKS -ne '0' -and $MergedOverlay -and (Test-Path -LiteralPath (Join-Path $MergedOverlay 'Pack') -PathType Container)) {
            # (WORLDPACKS, 2026-12-15, discussion #15: Zelda's Ballad + Second Wind sat on the loading screen for ever)
            # beside a character look the builder takes SWMM's merged game packs with the look's files in them put
            # back to the game's (build_overlay.py world_packs).
            $targetArgs += @('--world-packs', $MergedOverlay)
            foreach ($t in $targetShort) {
                if ($t.Dir) { $targetArgs += @('--world-packs-own', $t.Dir) }  # (its own file list: the files it shares with the look stay merged)
                Write-Host "mods: '$($t.Name)': $($t.Missing) of its files sit inside the game's packs; a character mod is on, so SWMM's merged packs are used with the character's files in them kept as the game's"
            }
        } else {
            foreach ($t in $targetShort) {
                Write-Host "mods: WARNING: '$($t.Name)': $($t.Missing) of its files (inside the game's packs) are left out because a character mod is on; if co-op does not load, try it without the character mod"
            }
        }
    }
    # (#69, 2026-12-06) world mods alone (e.g. the HD Texture Pack) are applied as world mods: falling back to the merged
    # overlay made it "looks only" (its armor textures look like a character mod) and dropped every world file
    if (!$lookArgs.Count -and !$worldArgs.Count -and !$targetArgs.Count -and !$skipped.Count) { Write-Host 'mods: no character look among the SWMM mods; using the merged overlay'; return @() }
    if (!$lookArgs.Count) { Write-Host "mods: no character look among the SWMM mods; $($worldNames.Count) world mod(s) applied, $($skipped.Count) from SWMM's merged overlay" }
    $fallArgs = @()
    if ($skipped.Count) {
        # (2026-12-04, #44) never drop a mod silently: SWMM's merged overlay comes last as a world layer (build_overlay.py
        # leaves out every file the character-look mods ship, so only the other mods' files come from it)
        if (Test-Path -LiteralPath $MergedOverlay -PathType Container) {
            $fallArgs += @('--world-fallback', $MergedOverlay)
            Write-Host "mods: WARNING: $($skipped.Count) mod(s) without a usable package come from SWMM's merged overlay: $($skipped -join '; ')"
        } else {
            Write-Host "mods: WARNING: $($skipped.Count) mod(s) left out (no package and no merged overlay): $($skipped -join '; ')"
        }
        foreach ($w in $whys) { Write-Host "mods: WARNING: $w" }
    }
    $nameArgs = @()  # (savagewind-mods.txt: the looks, then the world mods, then the merged ones; highest priority first)
    foreach ($n in @($lookNames + $worldNames + $(if ($fallArgs.Count) { $skipped } else { @() })) | Select-Object -Unique) { $nameArgs += @('--mod-name', $n) }  # (#78: a packed look is both)
    if ($packedLook -and $MergedOverlay) { $nameArgs += @('--swmm-merged', $MergedOverlay) }
    # (2026-12-09, SETSMERGEDFIRST) a look's animation sets of another mod (Linkle's Custom_Girly_*): SWMM's merged copy
    # first, also when no look is packed (only for that lookup; --swmm-merged changes more)
    elseif ($MergedOverlay -and (Test-Path -LiteralPath (Join-Path $MergedOverlay 'Model') -PathType Container)) {
        $nameArgs += @('--swmm-merged-sets', $MergedOverlay)
    }
    return @($lookArgs + $worldArgs + $targetArgs + $fallArgs + $nameArgs)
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
        $ini = if ($env:SAVAGEWIND_COOP_SWMM_INI) { $env:SAVAGEWIND_COOP_SWMM_INI } elseif (!$env:SAVAGEWIND_COOP_SWMM_YML -and (Get-CoopUserDir 'APPDATA')) { Join-Path (Get-CoopUserDir 'APPDATA') 'SWMM\loader.ini' } else { '' }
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

# (coop-steam, GitHub #29) Steam connection mode: copy steam_api64.dll from a Steam game the player already owns into
# the Co-op folder (it is never shipped with the mod). Picks the newest Valve-signed copy that has the networking API
# the mod needs. Never throws: without it Steam mode is just unavailable and Direct still works.
function Get-CoopSteamLibraries {
    $roots = @()
    try {
        $sp = (Get-ItemProperty -Path 'HKCU:\Software\Valve\Steam' -Name SteamPath -ErrorAction Stop).SteamPath
        if ($sp) { $roots += ($sp -replace '/', '\') }
    } catch {}
    foreach ($d in "${env:ProgramFiles(x86)}\Steam", "$env:ProgramFiles\Steam") { if ($d -and (Test-Path -LiteralPath $d)) { $roots += $d } }
    $libs = @()
    foreach ($r in ($roots | Sort-Object -Unique)) {
        $libs += $r
        $vdf = Join-Path $r 'steamapps\libraryfolders.vdf'
        if (Test-Path -LiteralPath $vdf) {
            foreach ($m in [regex]::Matches((Get-Content -LiteralPath $vdf -Raw), '"path"\s+"([^"]+)"')) {
                $libs += ($m.Groups[1].Value -replace '\\', '\')
            }
        }
    }
    return $libs | Where-Object { Test-Path -LiteralPath (Join-Path $_ 'steamapps\common') } |
        ForEach-Object { (Resolve-Path -LiteralPath $_).Path.TrimEnd('\') } | Sort-Object -Unique
}

function Copy-CoopSteamApi {
    param([Parameter(Mandatory)][string]$CoopDir)
    try {
        $need = [Text.Encoding]::ASCII.GetBytes('SteamAPI_SteamNetworkingMessages_SteamAPI_v002')
        $best = $null; $bestVer = [version]'0.0'; $bestGame = ''
        foreach ($lib in Get-CoopSteamLibraries) {
            $common = Join-Path $lib 'steamapps\common'
            foreach ($f in Get-ChildItem -LiteralPath $common -Filter 'steam_api64.dll' -Recurse -Depth 8 -File -ErrorAction SilentlyContinue) {
                try {
                    $v = $f.VersionInfo
                    $ver = [version]('{0}.{1}.{2}.{3}' -f $v.FileMajorPart, $v.FileMinorPart, $v.FileBuildPart, $v.FilePrivatePart)
                    if ($ver -le $bestVer) { continue }
                    $sig = Get-AuthenticodeSignature -LiteralPath $f.FullName
                    if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notmatch 'O="?Valve') { continue }
                    $bytes = [IO.File]::ReadAllBytes($f.FullName)
                    $text = [Text.Encoding]::ASCII.GetString($bytes)
                    if ($text.IndexOf([Text.Encoding]::ASCII.GetString($need), [StringComparison]::Ordinal) -lt 0) { continue }
                    $best = $f; $bestVer = $ver; $bestGame = $f.FullName.Substring($common.Length).TrimStart('\').Split('\')[0]
                } catch {}
            }
        }
        $dest = Join-Path $CoopDir 'steam_api64.dll'
        if (!$best) {
            if (Test-Path -LiteralPath $dest) { Write-Output 'Steam mode: keeping the steam_api64.dll already in the Co-op folder.'; return }
            Write-Output 'Steam mode unavailable: no Steam game with steam_api64.dll found (Direct still works).'
            return
        }
        if (Test-Path -LiteralPath $dest) {
            $cur = (Get-Item -LiteralPath $dest).VersionInfo
            $curVer = [version]('{0}.{1}.{2}.{3}' -f $cur.FileMajorPart, $cur.FileMinorPart, $cur.FileBuildPart, $cur.FilePrivatePart)
            if ($curVer -ge $bestVer) { Write-Output "Steam mode: steam_api64.dll $curVer is ready."; return }
        }
        Copy-Item -LiteralPath $best.FullName -Destination $dest -Force
        Write-Output "Steam mode: copied steam_api64.dll $bestVer from your Steam game '$bestGame'."
        return
    } catch {
        Write-Output "Steam mode unavailable: could not copy steam_api64.dll ($($_.Exception.Message)). Direct still works."
        return
    }
}

# (2026-12-16) the overlay version build_overlay.py writes (OVERLAY_VERSION), read like the exe launcher does: a
# fixed copy in each launcher went stale ('2026-12-10-noshield' vs '2026-12-15-lookpacks': a rebuild at every start)
function Get-CoopOverlayVersion {
    $py = Join-Path $PSScriptRoot 'build_overlay.py'
    $m = Select-String -LiteralPath $py -Pattern "^OVERLAY_VERSION = '([^']*)'" -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($m) { return $m.Matches[0].Groups[1].Value }
    return ''
}
