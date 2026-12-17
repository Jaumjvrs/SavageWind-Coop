#!/usr/bin/env bash
# Savage Wind co-op setup for Linux and macOS (once per PC): builds the co-op actor overlay (local/overlay next to this script)
# from THIS PC's own game files using system python3 + oead from pip.
#
# Usage:
#   ./setup_coop.sh [--game <extracted/romfs>] [--out <overlay-dir>] [--exclusive]
set -euo pipefail

# pwd -P: the real path (atomic distros link /home to /var/home; the linked-path check below would refuse it, issue #130)
COOP_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
GAME_DIR="$(dirname "$COOP_DIR")"

# (macOS, Apple Silicon: bash 3.2 and BSD tools, so no bash-4 syntax and no GNU-only options below)
IS_MAC=0; [[ "$(uname -s)" == Darwin ]] && IS_MAC=1
STAT_GNU=0; stat --version >/dev/null 2>&1 && STAT_GNU=1
if (( IS_MAC )); then
    # where the base game keeps extracted/, save/, savagewind.ini ... on a Mac
    XDG_DEFAULT="$HOME/Library/Application Support/local.savagewind"
    STEAM_LIB="libsteam_api.dylib"
    STEAM_DEPTH=12  # (.app/Contents/... bundles sit deeper)
else
    XDG_DEFAULT="${XDG_DATA_HOME:-$HOME/.local/share}/savagewind"
    STEAM_LIB="libsteam_api.so"
    STEAM_DEPTH=9
fi
XDG_SW="${SAVAGEWIND_DATA_ROOT:-$XDG_DEFAULT}"

# portable helpers (GNU tools on Linux, BSD tools on macOS)
file_size() { if (( STAT_GNU )); then stat -c %s "$1"; else stat -f %z "$1"; fi; }
file_mtime() { if (( STAT_GNU )); then stat -c %Y "$1"; else stat -f %m "$1"; fi; }
# canon_path <path>: the real path of an existing folder (realpath -m where there is one), else the path as given
canon_path() {
    local p="$1" r
    if r="$(realpath -m "$p" 2>/dev/null)" && [[ -n "$r" ]]; then printf '%s' "$r"; return 0; fi
    if [[ -d "$p" ]] && r="$(cd "$p" 2>/dev/null && pwd -P)" && [[ -n "$r" ]]; then printf '%s' "$r"; return 0; fi
    printf '%s' "$p"
}
# force_borderless <ini>: rewrite an "fullscreen_mode = (auto|exclusive|nothing)" line (any case) to borderless
force_borderless() {
    local ini="$1" tmp
    tmp="$(mktemp "${ini}.XXXXXX")"
    awk '{ if (tolower($0) ~ /^[[:space:]]*fullscreen_mode[[:space:]]*=[[:space:]]*(auto|exclusive)?[[:space:]]*$/) print "fullscreen_mode = borderless"; else print }' "$ini" > "$tmp" \
        && cat "$tmp" > "$ini"
    rm -f "$tmp"
}

ROMFS="${SAVAGEWIND_ROMFS:-}"
OUT_DIR="${COOP_OVERLAY_DIR:-$COOP_DIR/local/overlay}"
PROFILE="play"
EXCLUSIVE=0
EXPLICIT_MODS=0
MOD_ARGS=()
MODS_STAMP=""

usage() {
    cat <<'EOF'
Usage: ./setup_coop.sh [options]

Builds the co-op RomFS actor overlay (local/overlay next to this script) from your
own Savage Wind game files (extracted/romfs).

Options:
  --game <dir>       Path to extracted/romfs (or parent folder containing extracted/romfs)
  --out <dir>        Output directory for the overlay (default: local/overlay next to this script)
  --profile <name>   Co-op data folder name next to this script (default: play)
  --mods <dir>       Optional SWMM overlay folder to build on top of
  --mods-root <dir>  Optional Savage Wind 0.7.0 Mods-tab root (repeatable; <dir>/mods.txt + mods/)
  --mods-stamp <fp>  Optional fingerprint written to coop_mods_stamp.txt
  --exclusive        Do not force fullscreen_mode = borderless in play/savagewind.ini
  -h, --help         Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --game|-Game)
            ROMFS="$2"; shift 2 ;;
        --out|-Out)
            OUT_DIR="$2"; shift 2 ;;
        --profile|-Profile)
            PROFILE="$2"; shift 2 ;;
        --mods|-Mods)
            EXPLICIT_MODS=1; MOD_ARGS+=(--mods "$2"); shift 2 ;;
        --mods-root|-ModsRoot)
            EXPLICIT_MODS=1; MOD_ARGS+=(--mods-root "$2"); shift 2 ;;
        --mods-stamp|-ModsStamp)
            MODS_STAMP="$2"; shift 2 ;;
        --exclusive|-Exclusive)
            EXCLUSIVE=1; shift ;;
        -h|--help|-Help)
            usage; exit 0 ;;
        *)
            echo "setup_coop.sh: unknown option: $1" >&2
            usage >&2
            exit 1 ;;
    esac
done

if [[ -n "$ROMFS" && -d "$ROMFS/extracted/romfs" ]]; then
    ROMFS="$ROMFS/extracted/romfs"
elif [[ -n "$ROMFS" && -d "$ROMFS/romfs" ]]; then
    ROMFS="$ROMFS/romfs"
fi

if [[ -z "$ROMFS" ]]; then
    for candidate in \
        "$GAME_DIR/extracted/romfs" \
        "$COOP_DIR/upstream/extracted/romfs" \
        "$COOP_DIR/upstream-avatar/extracted/romfs" \
        "$XDG_SW/extracted/romfs" \
        "$XDG_DEFAULT/extracted/romfs"; do
        if [[ -f "$candidate/Pack/TitleBG.pack" ]]; then
            ROMFS="$candidate"
            break
        fi
    done
fi

if [[ -z "$ROMFS" || ! -f "$ROMFS/Pack/TitleBG.pack" ]]; then
    echo "Error: No game files found (looked for Pack/TitleBG.pack under extracted/romfs)." >&2
    echo "Put your extracted/ folder next to the source (see docs/coop-linux.md), or pass --game /path/to/extracted/romfs." >&2
    exit 1
fi

init_coop_ini() {
    local data_dir="$1"
    local ini="$data_dir/savagewind.ini"
    mkdir -p "$data_dir"
    if [[ ! -f "$ini" ]]; then
        for src in "$GAME_DIR/savagewind.ini" "$XDG_SW/savagewind.ini"; do
            if [[ -f "$src" ]]; then
                cp "$src" "$ini"
                break
            fi
        done
    fi
    if [[ "$EXCLUSIVE" -eq 1 || "${SAVAGEWIND_COOP_EXCLUSIVE:-}" == "1" ]]; then
        return 0
    fi
    if [[ ! -f "$ini" ]]; then
        printf 'settings_version = 4\nfullscreen_mode = borderless\n' > "$ini"
        return 0
    fi
    if grep -qE '^[[:space:]]*fullscreen_mode[[:space:]]*=' "$ini"; then
        force_borderless "$ini"
    else
        printf '\nfullscreen_mode = borderless\n' >> "$ini"
    fi
}

find_or_create_python() {
    if command -v python3 >/dev/null 2>&1; then
        if python3 -c "import importlib.metadata; assert importlib.metadata.version('oead') == '1.3.0'" >/dev/null 2>&1; then
            echo "python3"
            return 0
        fi
    else
        if (( IS_MAC )); then
            echo "Error: python3 not found. Run 'xcode-select --install' (or install Python 3.10-3.13 from python.org), then run setup_coop.sh again." >&2
        else
            echo "Error: python3 not found. Install Python 3.10-3.13 and python3-venv, then run setup_coop.sh again." >&2
        fi
        exit 1
    fi

    local venv="$COOP_DIR/tools-ext/oead-venv"
    if (( IS_MAC )); then
        venv="$COOP_DIR/tools-ext/oead-venv-mac"
    elif [[ -f "$venv/Scripts/python.exe" && ! -x "$venv/bin/python" ]]; then
        venv="$COOP_DIR/tools-ext/oead-venv-linux"
    fi
    local py="$venv/bin/python"
    if [[ ! -x "$py" ]]; then
        echo "Creating Python environment at $venv..." >&2
        mkdir -p "$(dirname "$venv")"
        python3 -m venv "$venv"
    fi
    if ! "$py" -c "import importlib.metadata; assert importlib.metadata.version('oead') == '1.3.0'" >/dev/null 2>&1; then
        echo "Installing oead==1.3.0 into $venv..." >&2
        "$py" -m pip install 'oead==1.3.0' >&2
    fi
    # (#78) zstandard reads SWMM's packed copies of character mods; without it the setup still works, without those
    "$py" -c 'import zstandard' >/dev/null 2>&1 || "$py" -m pip install 'zstandard==0.26.0' >&2 || true
    echo "$py"
}

swmm_ini_disabled() {
    local ini=""
    if [[ -n "${1:-}" && -f "$1/savagewind.ini" ]]; then
        ini="$1/savagewind.ini"
    elif [[ -n "${2:-}" && -f "$2/savagewind.ini" ]]; then
        ini="$2/savagewind.ini"
    else
        return 1
    fi
    local dis=1 line val
    while IFS= read -r line || [[ -n "$line" ]]; do
        line="${line%$'\r'}"
        line="${line#$'\xef\xbb\xbf'}"
        if [[ "$line" =~ ^[[:space:]]*[Ss][Ww][Mm][Mm]_[Mm][Oo][Dd][Ss][[:space:]]*=[[:space:]]*(.*)[[:space:]]*$ ]]; then
            val="$(printf '%s' "${BASH_REMATCH[1]}" | sed -e 's/[[:space:]]*$//' | tr '[:upper:]' '[:lower:]')"
            case "$val" in
                0|false|off|no) dis=0 ;;
                *) dis=1 ;;
            esac
        fi
    done < "$ini"
    return "$dis"
}

swmm_has_active_mods() {
    local list="${1:-}/savagewind-mods.txt"
    [[ -f "$list" ]] || return 1
    local line trimmed
    while IFS= read -r line || [[ -n "$line" ]]; do
        line="${line%$'\r'}"
        line="${line#$'\xef\xbb\xbf'}"
        trimmed="$(printf '%s' "$line" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//')"
        [[ -n "$trimmed" && "$trimmed" != \#* ]] && return 0
    done < "$list"
    return 1
}

swmm_parse_deploy_dir() {
    local yml="$1" depth=0 line stripped ind key v out=""
    [[ -f "$yml" ]] || return 1
    while IFS= read -r line || [[ -n "$line" ]]; do
        line="${line%$'\r'}"
        line="${line#$'\xef\xbb\xbf'}"
        stripped="${line#"${line%%[! ]*}"}"
        [[ -z "$stripped" || "$stripped" == \#* ]] && continue
        ind=$(( ${#line} - ${#stripped} ))
        key="$(printf '%s' "$stripped" | sed -e 's/[[:space:]]*$//')"
        if (( ind == 0 )); then
            [[ "$key" == "switch_config:" ]] && depth=1 || depth=0
        elif (( depth >= 1 && ind == 2 )); then
            [[ "$key" == "deploy_config:" ]] && depth=2 || depth=1
        elif (( depth == 2 && ind == 4 )) && [[ "$key" == output:* ]]; then
            v="${key#output:}"
            v="$(printf '%s' "$v" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//')"
            if [[ ${#v} -ge 2 && "${v:0:1}" == "'" && "${v: -1}" == "'" ]]; then
                v="${v:1:${#v}-2}"
                local sq="'"
                out="${v//"$sq$sq"/$sq}"
            elif [[ ${#v} -ge 2 && "${v:0:1}" == '"' && "${v: -1}" == '"' ]]; then
                v="${v:1:${#v}-2}"
                local i=0 ch
                out=""
                while (( i < ${#v} )); do
                    ch="${v:i:1}"
                    if [[ "$ch" == '\' && $((i + 1)) -lt ${#v} ]]; then
                        i=$((i + 1))
                        ch="${v:i:1}"
                    fi
                    out+="$ch"
                    i=$((i + 1))
                done
            elif [[ "$v" == "null" || "$v" == "~" ]]; then
                out=""
            else
                out="$v"
            fi
            break
        fi
    done < "$yml"
    while [[ ${#out} -gt 3 && ( "${out: -1}" == "/" || "${out: -1}" == '\' ) ]]; do
        out="${out%?}"
    done
    [[ -n "$out" ]] || return 1
    printf '%s' "$out"
}

find_swmm_plus_dir() {
    [[ "${SAVAGEWIND_COOP_SWMMPLUS:-}" == "0" ]] && return 1
    if swmm_ini_disabled "$COOP_DIR/$PROFILE" "$GAME_DIR"; then return 1; fi
    if [[ "${SWMM_LAUNCHED:-}" == "1" && -n "${SAVAGEWIND_ROMFS_OVERLAY:-}" && -d "${SAVAGEWIND_ROMFS_OVERLAY}" ]]; then
        local inc="${SAVAGEWIND_ROMFS_OVERLAY%/}"
        local c_inc c_own
        c_inc="$(canon_path "$inc")"
        c_own="$(canon_path "$OUT_DIR")"
        if [[ "$c_inc" != "$c_own" ]] && swmm_has_active_mods "$inc"; then
            printf '%s' "$inc"
            return 0
        fi
    fi
    local cands=()
    [[ -n "${SAVAGEWIND_COOP_SWMM_YML:-}" ]] && cands+=("$SAVAGEWIND_COOP_SWMM_YML")
    if [[ -n "${SAVAGEWIND_SWMM:-}" ]]; then
        local sw_dir="$(dirname "$SAVAGEWIND_SWMM")"
        [[ -d "$sw_dir/config" ]] && cands+=("$sw_dir/config/settings.yml")
    fi
    cands+=(
        "$GAME_DIR/SWMM+/config/settings.yml"
        "$(dirname "$GAME_DIR")/SWMM+/config/settings.yml"
        "$COOP_DIR/SWMM+/config/settings.yml"
    )
    if [[ -n "${SAVAGEWIND_COOP_SWMM_YML:-}" || -z "${SAVAGEWIND_COOP_SWMM_INI:-}" ]]; then
        cands+=("${XDG_CONFIG_HOME:-$HOME/.config}/SWMM/settings.yml")
        if [[ -n "${APPDATA:-}" ]] && command -v cygpath >/dev/null 2>&1; then
            cands+=("$(cygpath -u "$APPDATA")/SWMM/settings.yml")
        fi
    fi
    local yml out
    for yml in "${cands[@]}"; do
        [[ -n "$yml" && -f "$yml" ]] || continue
        out="$(swmm_parse_deploy_dir "$yml" || true)"
        if [[ -n "$out" && -d "$out" ]]; then
            if swmm_has_active_mods "$out"; then
                printf '%s' "$out"
                return 0
            fi
            return 1
        fi
    done
    return 1
}

# (2026-12-02, per-mod looks; the Linux side of launcher_common.ps1 Get-CoopSwmmPerModArgs) SWMM deploys ONE merged
# overlay, so two character mods (Linkle + Zelda) overwrite each other and give one mashed-up look. SWMM keeps each
# installed mod's converted package (<storage>/tmp/*.bnp or *.7z, 7z archives) and its profile
# (<storage>/profiles/<profile>/profile.yml lists the mods and which are on). Unpack each enabled mod's package into
# <data>/looks-cache/<slug> (again only when the archive changes) and pass --look NAME=DIR per character mod and
# --world-mod DIR per other mod. Needs 7z/7za/7zr or bsdtar; without one, the merged look is kept.
# Off switch: SAVAGEWIND_COOP_PERMOD=0.
permod_log() { echo "mods: $*" >&2; }
permod_norm() { printf '%s' "$1" | tr '[:upper:]' '[:lower:]' | tr -cd 'a-z0-9'; }
permod_settings_ymls() {
    [[ -n "${SAVAGEWIND_COOP_SWMM_YML:-}" ]] && printf '%s\n' "$SAVAGEWIND_COOP_SWMM_YML"
    if [[ -n "${SAVAGEWIND_SWMM:-}" ]]; then printf '%s\n' "$(dirname "$SAVAGEWIND_SWMM")/config/settings.yml"; fi
    printf '%s\n' "$GAME_DIR/SWMM+/config/settings.yml" "$(dirname "$GAME_DIR")/SWMM+/config/settings.yml" \
        "$COOP_DIR/SWMM+/config/settings.yml" "${XDG_CONFIG_HOME:-$HOME/.config}/SWMM/settings.yml"
    if [[ -n "${APPDATA:-}" ]] && command -v cygpath >/dev/null 2>&1; then printf '%s\n' "$(cygpath -u "$APPDATA")/SWMM/settings.yml"; fi
}
permod_yml_value() {  # <yml> <top-level key>: its plain value (quotes removed)
    sed -n -e "s/^$2:[[:space:]]*\(.*[^[:space:]]\)[[:space:]]*\$/\1/p" "$1" 2>/dev/null | head -n 1 | tr -d '\r' | sed -e "s/^[\"']//" -e "s/[\"']\$//"
}
permod_profile_name() {
    local yml
    while IFS= read -r yml; do
        [[ -n "$yml" && -f "$yml" ]] || continue
        local p
        p="$(awk '/^switch_config:/{s=1;next} s&&/^[^ ]/{exit} s&&/^[ ]+profile:/{sub(/^[ ]+profile:[ ]*/,""); gsub(/["\047\r]/,""); print; exit}' "$yml")"
        [[ -n "$p" ]] && { printf '%s' "$p"; return; }
    done < <(permod_settings_ymls)
    printf 'Default'
}
permod_storage() {  # <merged overlay>
    local cands=("$(dirname "${1%/}")") yml s
    while IFS= read -r yml; do
        [[ -n "$yml" && -f "$yml" ]] || continue
        s="$(permod_yml_value "$yml" storage_dir)"
        [[ -n "$s" ]] && cands+=("$s")
    done < <(permod_settings_ymls)
    cands+=("${XDG_DATA_HOME:-$HOME/.local/share}/SWMM")
    for s in "${cands[@]}"; do
        [[ -n "$s" && -d "$s/profiles" && -d "$s/tmp" ]] && { printf '%s' "$s"; return 0; }
    done
    return 1
}
permod_enabled_mods() {  # <profile.yml> -> lines "<id>\t<name>\t<opt|opt..>" of enabled mods (same rules as Windows)
    # (#69) highest priority first: SWMM's "load_order:" ids, first = lowest (later mods override it); ties and mods not
    # in it keep the profile's own order, after the listed ones
    awk -F'\t' '
        FNR == NR { sub(/\r$/, "")
                    if ($0 ~ /^load_order:[ \t]*$/) { lo = 1; next }
                    if (lo && $0 !~ /^[ \t]*-/) { lo = 0 }
                    if (lo && match($0, /[0-9]+/)) pos[substr($0, RSTART, RLENGTH)] = ++n
                    next }
        { print (($1 in pos) ? pos[$1] : 0) "\t" FNR "\t" $0 }
    ' "$1" <(permod_enabled_mods_raw "$1") | sort -t $'\t' -k1,1nr -k2,2n | cut -f3-
}
permod_enabled_mods_raw() {  # <profile.yml> -> the enabled mods in the profile's own order
    awk '
        { sub(/\r$/, "") }
        /^mods:[ \t]*$/ { inm = 1; next }
        inm && /^[^ ]/ { exit }
        !inm { next }
        /^  [0-9]+:[ \t]*$/ { flush(); id = $1; sub(/:$/, "", id); name = ""; en = 0; opts = ""; ino = 0; next }
        id == "" { next }
        # (2026-12-02) the options ticked in SWMM (enabled_options: "- name/path" entries; the Umbrella Glider of Linkle)
        /^    enabled_options:/ { ino = 1; next }
        ino && $0 !~ /^    -/ && $0 !~ /^     / { ino = 0 }
        ino && /^ +-? *path:/ { o = $0; sub(/^ *-? *path:[ \t]*/, "", o); sub(/[ \t]+$/, "", o); gsub(/^["\047]|["\047]$/, "", o)
                                     if (o != "" && o !~ /[|\/\\]/ && o !~ /^\./) opts = (opts == "" ? o : opts "|" o); next }
        /^      name:/ && name == "" { n = $0; sub(/^      name:[ \t]*/, "", n); sub(/[ \t]+$/, "", n); gsub(/^["\047]|["\047]$/, "", n); name = n; next }
        /^    enabled:/ { v = $0; sub(/^    enabled:[ \t]*/, "", v); sub(/[ \t]+$/, "", v); en = (v == "true"); next }
        function flush() { if (id != "" && en && name != "") print id "\t" name "\t" opts }
        END { flush() }
    ' "$1"
}
# (#69) same as Test-CoopZstdTree: one of the first 300 files starts with the Zstandard magic (SWMM slim packages hold
# files packed for SWMM, which converts them when it merges; the game can not read them as they are)
permod_zstd_tree() {
    local f
    while IFS= read -r -d '' f; do
        [[ "$(head -c 4 "$f" 2>/dev/null | od -An -tx1 | tr -d ' \n')" == 28b52ffd ]] && return 0
    done < <(find "$1" -type f -print0 2>/dev/null | tr '\0' '\n' | head -n 300 | tr '\n' '\0')
    return 1
}
permod_model_counts() {  # <dir>: "<models> <player models>" (Get-CoopModelCounts)
    local root all=0 pl=0 n
    for root in "$1" "$1/romfs"; do
        [[ -d "$root/Model" ]] || continue
        while IFS= read -r n; do
            case "$n" in *.sbfres|*.bfres) ;; *) continue ;; esac
            all=$((all + 1))
            case "$n" in Armor_*|Link*|Player_*) pl=$((pl + 1)) ;; esac
        done < <(ls -1 "$root/Model" 2>/dev/null)
    done
    echo "$all $pl"
}
permod_is_look_dir() {  # same files as Test-CoopLookDir
    local root rel
    for root in "$1" "$1/romfs"; do
        for rel in Model/Link.sbfres Model/Link.Tex.sbfres Model/Player_Animation.sbfres \
                   Actor/Pack/GameROMPlayer.sbactorpack Model/Armor_Default.sbfres; do
            [[ -f "$root/$rel" ]] && return 0
        done
        compgen -G "$root/Model/Armor_*.sbfres" >/dev/null && return 0
        compgen -G "$root/Model/Link*.sbfres" >/dev/null && return 0
        compgen -G "$root/Model/Player_Animation*.sbfres" >/dev/null && return 0
    done
    return 1
}
# (#69) SWMM 0.2.6 "swmm-slim-1" zips: the game's paths at the top (Model/, UI/, Pack/...), the DLC's under Aoc/0010/,
# SWMM's manifest.yml / meta.yml beside them. Laid out here as 01007EF00011E000/romfs/<path> (the DLC as romfs/aoc/0010,
# where the overlay keeps add-on files); top-level files (the yml, odd names) are not game files. 0: done.
permod_slim_tree() {  # <unpacked dir> <dest romfs>: moves its folders in (Aoc -> aoc)
    local d n
    mkdir -p "$2"
    for d in "$1"/*/; do
        [[ -d "$d" ]] || continue
        n="$(basename "$d")"
        case "$n" in
            options|logs|[A-Za-z]:|[A-Za-z]_) ;;  # (a drive-path entry, "Q:...", unzip makes Q_)
            [Aa][Oo][Cc]) [[ -e "$2/aoc" ]] || mv "$d" "$2/aoc" ;;
            *) mv "$d" "$2/$n" ;;
        esac
    done
}
permod_slim() {  # <archive> <tmp> <tool> [<opt>...]
    local arc="$1" tmp="$2" tool="$3" raw o
    shift 3
    raw="$tmp/.raw"
    rm -rf "$raw"; mkdir -p "$raw"
    case "$tool" in
        unzip) unzip -qo "$arc" -d "$raw" >/dev/null 2>&1 || true ;;
        bsdtar) bsdtar -xf "$arc" -C "$raw" >/dev/null 2>&1 || true ;;
        *) "$tool" x -y -bd "-o$raw" "$arc" >/dev/null 2>&1 || true ;;
    esac
    if [[ ! -f "$raw/meta.yml" && ! -f "$raw/manifest.yml" ]]; then rm -rf "$raw"; return 1; fi
    permod_slim_tree "$raw" "$tmp/01007EF00011E000/romfs"
    for o in "$@"; do
        [[ -d "$raw/options/$o" ]] && permod_slim_tree "$raw/options/$o" "$tmp/options/$o/01007EF00011E000/romfs"
        [[ -d "$raw/options/$o/logs" ]] && mkdir -p "$tmp/options/$o" && cp -r "$raw/options/$o/logs" "$tmp/options/$o/"
    done
    rm -rf "$raw"
    [[ -d "$tmp/01007EF00011E000/romfs" ]]
}
permod_unpack() {  # <archive> <cache dir> [<opt|opt..>] -> prints the unpacked romfs dir, then each option's, one per line
    local arc="$1" cache="$2" optstr="${3:-}" stamp romfs tmp tool="" o opts=()
    [[ -n "$optstr" ]] && IFS='|' read -r -a opts <<< "$optstr"
    # (stamp 5, 2026-12-08: packed looks are converted again, --swmm-merged)
    # (stamp 6, 2026-12-08: the ticked options' logs/ too, for their deepmerge.aamp; an option with only logs counts)
    # (stamp 9, 2026-12-10: a packed look keeps its own voice bank and gets its hair pack; VOICEPACKED, HAIRMERGED)
    stamp="$(file_size "$arc")|$(file_mtime "$arc")|9|$optstr"
    romfs="$cache/01007EF00011E000/romfs"
    if [[ -f "$cache/.stamp" && "$(head -n 1 "$cache/.stamp")" == "$stamp" && -d "$romfs" ]]; then
        printf '%s\n' "$romfs"
        for o in ${opts[@]+"${opts[@]}"}; do [[ -d "$cache/options/$o" ]] && printf '%s\n' "$cache/options/$o/01007EF00011E000/romfs"; done
        return 0
    fi
    # (2026-12-04, #44) every tool in turn until one unpacks it (.zip "swmm-slim" packages: also unzip; 7zr reads no zip)
    local tools=() ok=0
    for t in 7z 7za 7zr bsdtar unzip; do command -v "$t" >/dev/null 2>&1 && tools+=("$t"); done
    (( ${#tools[@]} )) || { permod_log "no 7z / bsdtar / unzip found to unpack $(basename "$arc") (install p7zip)"; return 1; }
    tmp="$cache.part"
    rm -rf "$cache"
    for tool in "${tools[@]}"; do
        rm -rf "$tmp"; mkdir -p "$tmp"
        if [[ "$tool" == bsdtar ]]; then
            bsdtar -xf "$arc" -C "$tmp" '01007EF00011E000/romfs' >/dev/null 2>&1 || true
            bsdtar -xf "$arc" -C "$tmp" 'logs' >/dev/null 2>&1 || true  # (stamp 3: the BNP logs, e.g. logs/aslist.aamp)
            for o in ${opts[@]+"${opts[@]}"}; do
                bsdtar -xf "$arc" -C "$tmp" "options/$o/01007EF00011E000/romfs" >/dev/null 2>&1 || true
                bsdtar -xf "$arc" -C "$tmp" "options/$o/logs" >/dev/null 2>&1 || true
            done
        elif [[ "$tool" == unzip ]]; then
            local pats=('01007EF00011E000/romfs/*' 'logs/*')
            for o in ${opts[@]+"${opts[@]}"}; do pats+=("options/$o/01007EF00011E000/romfs/*" "options/$o/logs/*"); done
            unzip -qo "$arc" "${pats[@]}" -d "$tmp" >/dev/null 2>&1 || true
        else
            local incl=('-ir!01007EF00011E000/romfs/*' '-i!logs/*')
            for o in ${opts[@]+"${opts[@]}"}; do incl+=("-ir!options/$o/01007EF00011E000/romfs/*" "-ir!options/$o/logs/*"); done
            "$tool" x -y -bd "-o$tmp" "$arc" "${incl[@]}" >/dev/null 2>&1 || true
        fi
        [[ -d "$tmp/01007EF00011E000/romfs" ]] && { ok=1; break; }
        permod_slim "$arc" "$tmp" "$tool" ${opts[@]+"${opts[@]}"} && { ok=1; break; }
        permod_log "$tool could not unpack $(basename "$arc")"
    done
    if (( ! ok )); then rm -rf "$tmp"; return 1; fi
    mv "$tmp" "$cache"
    printf '%s\n' "$stamp" > "$cache/.stamp"
    printf '%s\n' "$romfs"
    local miss=0
    for o in ${opts[@]+"${opts[@]}"}; do
        if [[ -d "$cache/options/$o" ]]; then printf '%s\n' "$cache/options/$o/01007EF00011E000/romfs"; else miss=$((miss + 1)); fi
    done
    (( miss )) && permod_log "$miss ticked SWMM option(s) not found in $(basename "$arc")" >&2
    return 0
}
PERMOD_ARGS=()
# (#89, the Linux side of New-CoopSwmmTargetedLayer) a packed (Zstandard) world mod: only ITS files (manifest.yml
# "content:"/"aoc:"), as SWMM converted them in its merged overlay, go into a folder of their own (hard links when
# possible). The whole merged overlay brought the character mods' text, icons and boot packs back in (boot crash).
permod_manifest_paths() {  # <package dir>: one game path per line (aoc ones as aoc/...)
    local mf
    for mf in "$1/manifest.yml" "$1/metadata/manifest.yml"; do
        [[ -f "$mf" ]] || continue
        tr -d '\r"'"'" < "$mf" | tr '\\' '/' | awk '
            /^(content|aoc)[ \t]*:/ { sect = $1; sub(/:.*/, "", sect); next }
            /^[^ \t-]/ { sect = "" }
            sect != "" && /^[ \t]*-[ \t]*/ {
                p = $0; sub(/^[ \t]*-[ \t]*/, "", p); sub(/[ \t]+$/, "", p); sub(/^\/+/, "", p)
                if (p == "" || index(p, "..")) next
                if (sect == "aoc" && tolower(p) !~ /^0010\//) p = "0010/" p  # (#98: the DLC items are relative to aoc/0010/)
                print (sect == "aoc" ? "aoc/" p : p) }'
        return 0
    done
}
permod_package_paths() {  # <package dir> <merged overlay>: its game paths (manifest + its own files), one per line
    local dir="$1" merged="$2" f rel base ext alt
    {
        permod_manifest_paths "$dir"
        while IFS= read -r -d '' f; do
            rel="${f#"$dir"/}"
            case "$rel" in manifest.yml|meta.yml|swmm-origin.yml) continue ;; esac
            rel="${rel%.zst}"; rel="${rel%.zs}"
            # (SWMM packs Model/X.bfres.zst; its merged overlay holds the converted Model/X.sbfres)
            base="${rel%.*}"; ext="${rel##*.}"
            if [[ "$base" != "$rel" && "$ext" != s* && "$ext" != */* ]]; then
                alt="$base.s$ext"
                if [[ -f "$merged/$alt" || ! -f "$merged/$rel" ]]; then rel="$alt"; fi
            fi
            printf '%s\n' "$rel"
        done < <(find "$dir" -type f -print0 2>/dev/null)
    } | awk '!seen[tolower($0)]++'
}
permod_targeted_layer() {  # <mod name> <package dir> <merged overlay> <cache>: prints the folder, or nothing
    local name="$1" dir="$2" merged="$3" cache="$4" dst p found=0 total=0 missing=0 first_missing=""
    [[ -d "$merged" ]] || return 0
    dst="$cache/$(permod_norm "$name")-merged"
    rm -rf "$dst"
    while IFS= read -r p; do
        [[ -n "$p" ]] || continue
        total=$((total + 1))
        if [[ ! -f "$merged/$p" ]]; then missing=$((missing + 1)); [[ -n "$first_missing" ]] || first_missing="$p"; continue; fi
        mkdir -p "$(dirname "$dst/$p")"
        ln "$merged/$p" "$dst/$p" 2>/dev/null || cp -f "$merged/$p" "$dst/$p"
        (( found < 8 )) && permod_log "'$name': $p (from SWMM's merged overlay)" >&2
        found=$((found + 1))
    done < <(permod_package_paths "$dir" "$merged")
    (( total )) || { permod_log "'$name': no files in its package" >&2; return 0; }
    (( found > 8 )) && permod_log "'$name': ... $((found - 8)) more files" >&2
    (( missing )) && permod_log "'$name': $missing of its $total files are not in SWMM's merged overlay (e.g. $first_missing)" >&2
    (( found )) || return 0
    permod_log "'$name': only its own $found files are taken from SWMM's merged overlay" >&2
    echo "$dst"
}
permod_args() {  # <merged SWMM overlay>: fills PERMOD_ARGS, returns 1 when the merged look should be kept
    PERMOD_ARGS=()
    if [[ "${SAVAGEWIND_COOP_PERMOD:-}" == "0" ]]; then permod_log "per-mod looks are off (SAVAGEWIND_COOP_PERMOD=0)"; return 1; fi
    local storage packedlook=0 permod_merged="$1"
    storage="$(permod_storage "$1")" || { permod_log "no SWMM storage (profiles + tmp folders) found next to $1; using its merged look"; return 1; }
    local yml="$storage/profiles/$(permod_profile_name)/profile.yml"
    [[ -f "$yml" ]] || { permod_log "no SWMM profile file $yml; using the merged look"; return 1; }
    local ids=() names=() norms=() optsof=() id name mopts
    while IFS=$'\t' read -r id name mopts; do ids+=("$id"); names+=("$name"); optsof+=("$mopts"); norms+=("$(permod_norm "$name")"); done < <(permod_enabled_mods "$yml")
    permod_log "SWMM storage $storage, ${#ids[@]} enabled mod(s): $(IFS=';'; echo "${names[*]:-}")"
    (( ${#ids[@]} )) || return 1
    # package -> the enabled mod whose name starts the same way (longest common start, at least 8 letters)
    local pkg_of=() pkg_size=() pkg_len=()  # (indexed by the mod's number; plain arrays: macOS has bash 3.2, no associative arrays)
    local pk base stem i k best bestlen sz nn pkgs=()
    for pk in "$storage"/tmp/*.bnp "$storage"/tmp/*.7z "$storage"/tmp/*.zip; do  # (#44: SWMM+ "swmm-slim" packages are .zip)
        [[ -f "$pk" ]] || continue
        pkgs+=("$(basename "$pk")")
        base="$(basename "$pk")"; base="${base%.*}"; base="${base#install_}"
        [[ "$base" =~ ^(.*)_[0-9a-f]{5}$ ]] && base="${BASH_REMATCH[1]}"
        stem="$(permod_norm "$base")"
        best=-1; bestlen=7
        for i in "${!ids[@]}"; do
            nn="${norms[$i]}"; k=0
            while (( k < ${#stem} && k < ${#nn} )) && [[ "${stem:k:1}" == "${nn:k:1}" ]]; do k=$((k + 1)); done
            (( k > bestlen )) && { best=$i; bestlen=$k; }
        done
        (( best >= 0 )) || continue
        sz="$(file_size "$pk")"
        # (two packages of one mod: the better name match wins (#79: a mod's BCML and UKMM variants both in tmp); the
        # same match, a standalone and an all-in-one: the bigger one)
        if [[ -z "${pkg_of[$best]:-}" ]] || (( ${pkg_len[$best]} < bestlen )) ||
           (( ${pkg_len[$best]} == bestlen && ${pkg_size[$best]} < sz )); then pkg_of[$best]="$pk"; pkg_size[$best]=$sz; pkg_len[$best]=$bestlen; fi
    done
    permod_log "converted packages in tmp: $(IFS=';'; echo "${pkgs[*]:-}")"
    # (#69, 2026-12-06) SWMM 0.2.6 can leave tmp without a mod's package: the original zip it installed stays in its
    # mods folder (mods/<file> or mods/<folder>/<file>). Used for a mod with no package in tmp (tmp's wins); a package
    # there is also matched by the folder it is in.
    local from_mods=()
    local cand from_log=()
    if [[ -d "$storage/mods" ]]; then
        while IFS= read -r -d '' pk; do
            best=-1; bestlen=7
            base="$(basename "$pk")"; base="${base%.*}"; base="${base#install_}"
            [[ "$base" =~ ^(.*)_[0-9a-f]{5}$ ]] && base="${BASH_REMATCH[1]}"
            for cand in "$base" "$(basename "$(dirname "$pk")")"; do
                [[ "$cand" == "mods" && "$(dirname "$pk")" == "$storage/mods" ]] && continue
                stem="$(permod_norm "$cand")"
                for i in "${!ids[@]}"; do
                    nn="${norms[$i]}"; k=0
                    while (( k < ${#stem} && k < ${#nn} )) && [[ "${stem:k:1}" == "${nn:k:1}" ]]; do k=$((k + 1)); done
                    (( k > bestlen )) && { best=$i; bestlen=$k; }
                done
            done
            (( best >= 0 )) || continue
            [[ -n "${pkg_of[$best]:-}" && -z "${from_mods[$best]:-}" ]] && continue
            sz="$(file_size "$pk")"
            if [[ -z "${pkg_of[$best]:-}" ]] || (( ${pkg_len[$best]} < bestlen )) ||
               (( ${pkg_len[$best]} == bestlen && ${pkg_size[$best]} < sz )); then
                pkg_of[$best]="$pk"; pkg_size[$best]=$sz; pkg_len[$best]=$bestlen; from_mods[$best]=1
            fi
        done < <(find "$storage/mods" -maxdepth 4 -type f \( -iname '*.bnp' -o -iname '*.7z' -o -iname '*.zip' \) -print0 2>/dev/null)
        for i in ${from_mods[@]+"${!from_mods[@]}"}; do from_log+=("${names[$i]} <- $(basename "${pkg_of[$i]}")"); done
        (( ${#from_log[@]} )) && permod_log "packages from SWMM's mods folder (none in tmp): $(IFS=';'; echo "${from_log[*]}")"
    fi
    local cache="$COOP_DIR/$PROFILE/looks-cache" looks=() worlds=() targets=() tl dir slug nm lbase n j fam dirs=() od
    local used=$'\n'  # (newline-delimited set of the look names used, lowercase)
    local skipped=() looknames=() worldnames=()
    for i in "${!ids[@]}"; do
        name="${names[$i]}"
        if [[ -z "${pkg_of[$i]:-}" ]]; then
            # (a mod of the same family as one that has a package, e.g. Zelda's standalone and all-in-one: one look is enough)
            fam=0
            for j in "${!ids[@]}"; do
                [[ $j != "$i" && -n "${pkg_of[$j]:-}" && "${norms[$j]}" == "${norms[$i]:0:8}"* ]] && { fam=1; break; }
            done
            (( fam )) || { permod_log "no converted package found for SWMM mod '$name'; taken from SWMM's merged overlay"; skipped+=("$name"); }
            continue
        fi
        pk="${pkg_of[$i]}"
        slug="${norms[$i]}"; [[ -n "$slug" ]] || slug="${ids[$i]}"
        dirs=()
        while IFS= read -r line; do dirs+=("$line"); done < <(permod_unpack "$pk" "$cache/$slug" "${optsof[$i]:-}" && echo OK)
        if (( ${#dirs[@]} < 2 )) || [[ "${dirs[${#dirs[@]}-1]}" != OK ]]; then
            permod_log "could not unpack $(basename "$pk") for '$name' (install p7zip); taken from SWMM's merged overlay"; skipped+=("$name"); continue
        fi
        unset "dirs[$(( ${#dirs[@]} - 1 ))]"; dir="${dirs[0]}"
        islook=0; permod_is_look_dir "$dir" && islook=1
        # (#88) a texture pack has Link/armor models too: a world mod when it has 200+ models and under a third of
        # them are player models (Armor_*, Link*, Player_*), as on Windows (Get-CoopModelCounts)
        read -r mall mpl < <(permod_model_counts "$dir")
        worldpack=0; (( mall >= 200 && mpl * 3 < mall )) && worldpack=1
        hasplayer=$islook
        { compgen -G "$dir/Model/Armor_*.bfres" >/dev/null || compgen -G "$dir/Model/Link*.bfres" >/dev/null; } && hasplayer=1
        if (( hasplayer && worldpack )); then
            permod_log "'$name': a world mod, not a character: only $mpl of its $mall models are Link/armor models (a texture pack retextures those too)"
            islook=0
        elif (( hasplayer )); then
            permod_log "'$name': a character mod: $mpl of its $mall models are Link/armor models"
        fi
        # (#78) SWMM's own packed copy of a character mod (UKMM format, Model/*.bfres): build_overlay.py reads its models
        # back. Like any look, only its look files are used (not added to the merged-overlay fallback: a character mod's
        # UI/Voice/Event from there crash the game at boot, as on Windows).
        zstd=0; permod_zstd_tree "$dir" && zstd=1
        if (( zstd && ! islook && ! worldpack )) && { compgen -G "$dir/Model/Armor_*.bfres" >/dev/null || compgen -G "$dir/Model/Link*.bfres" >/dev/null; }; then
            permod_log "'$name' <- $(basename "$pk"): SWMM's packed copy of a character mod: its models are read from it"
            islook=1; zstd=0
            # (build_overlay.py --swmm-merged: only for the top character mod; the merged copy of a file is the top mod's)
            if (( ${#looknames[@]} == 0 )); then packedlook=1; else permod_log "'$name': under another character mod: its voice and animation lists are not taken from SWMM's merged overlay"; fi
        fi
        if (( zstd )); then
            if (( ! islook )); then
                permod_log "'$name' <- $(basename "$pk"): its files are packed for SWMM (Zstandard); taken from SWMM's merged overlay, where SWMM converted them"
                tl=""
                [[ "${SAVAGEWIND_COOP_TARGETFALLBACK:-}" == "0" ]] || tl="$(permod_targeted_layer "$name" "$dir" "$1" "$cache")"
                if [[ -n "$tl" ]]; then targets+=(--world-fallback "$tl"); worldnames+=("$name"); continue; fi
                skipped+=("$name"); continue
            fi
            permod_log "WARNING: '$name' <- $(basename "$pk"): some files are packed for SWMM (Zstandard); the game can not read those"
        fi
        if (( islook )); then
            # look name as on Windows: "The Linkle Mod (x)" -> Linkle, at most 24 characters, "Linkle 2" for a second one
            nm="$(printf '%s' "$name" | sed -E -e 's/[[:space:]]*[([].*$//' -e 's/[[:space:]]*&.*$//' -e 's/[[:space:]]+[Mm][Oo][Dd][[:space:]]*$//' -e 's/^[Tt][Hh][Ee][[:space:]]+//' | tr -cd 'A-Za-z0-9 _-' | sed -E 's/^[[:space:]]+|[[:space:]]+$//g')"
            nm="${nm:0:24}"; nm="$(printf '%s' "$nm" | sed -E 's/[[:space:]]+$//')"
            [[ -n "$nm" ]] || nm="Mod look"
            lbase="$nm"; n=2
            while [[ "$used" == *$'\n'"$(printf '%s' "$nm" | tr '[:upper:]' '[:lower:]')"$'\n'* ]]; do nm="$lbase $n"; n=$((n + 1)); done
            used+="$(printf '%s' "$nm" | tr '[:upper:]' '[:lower:]')"$'\n'
            permod_log "'$name' <- $(basename "$pk"): character look '$nm'"
            looks+=(--look "$nm=$dir")
            looknames+=("$name")
            for od in ${dirs[@]+"${dirs[@]:1}"}; do looks+=(--look-option "$nm=$od"); done
            if (( ${#dirs[@]} > 1 )); then permod_log "'$nm' with its ticked SWMM option(s): ${optsof[$i]//|/; }"; fi
        else
            permod_log "'$name' <- $(basename "$pk"): world mod"
            worlds+=(--world-mod "$dir")
            worldnames+=("$name")
        fi
    done
    # (#69, 2026-12-06) world mods alone (e.g. the HD Texture Pack) are applied as world mods: falling back to the merged
    # overlay made it "looks only" (its armor textures look like a character mod) and dropped every world file
    if (( ${#looks[@]} == 0 && ${#worlds[@]} == 0 && ${#targets[@]} == 0 && ${#skipped[@]} == 0 )); then permod_log "no character look among the SWMM mods; using the merged overlay"; return 1; fi
    (( ${#looks[@]} == 0 )) && permod_log "no character look among the SWMM mods; ${#worldnames[@]} world mod(s) applied"
    # (2026-12-04, #44) never drop a mod silently: SWMM's merged overlay comes last as a world layer (build_overlay.py
    # leaves out every file the character-look mods ship); the names go to savagewind-mods.txt
    local fall=() names_out=(${looknames[@]+"${looknames[@]}"} ${worldnames[@]+"${worldnames[@]}"})
    if (( ${#skipped[@]} )); then
        if [[ -d "$1" ]]; then
            fall=(--world-fallback "$1"); names_out+=("${skipped[@]}")
            permod_log "WARNING: ${#skipped[@]} mod(s) without a usable package come from SWMM's merged overlay: $(IFS=';'; echo "${skipped[*]}")"
        else
            permod_log "WARNING: ${#skipped[@]} mod(s) left out (no package and no merged overlay): $(IFS=';'; echo "${skipped[*]}")"
        fi
    fi
    local nameargs=()
    local seen_name=$'\n'  # (#78: a packed look is both a look and a merged-overlay mod; newline-delimited set)
    for n in ${names_out[@]+"${names_out[@]}"}; do [[ "$seen_name" == *$'\n'"$n"$'\n'* ]] && continue; seen_name+="$n"$'\n'; nameargs+=(--mod-name "$n"); done
    (( packedlook )) && nameargs+=(--swmm-merged "$permod_merged")
    PERMOD_ARGS=(${looks[@]+"${looks[@]}"} ${worlds[@]+"${worlds[@]}"} ${targets[@]+"${targets[@]}"} ${fall[@]+"${fall[@]}"} ${nameargs[@]+"${nameargs[@]}"})
}

if [[ "$EXPLICIT_MODS" -eq 0 && "${SAVAGEWIND_COOP_MODS:-}" != "0" ]]; then
    swmm_plus_dir="$(find_swmm_plus_dir || true)"
    if [[ -n "$swmm_plus_dir" ]]; then
        MOD_ARGS+=(--mods "$swmm_plus_dir")
    elif ! swmm_ini_disabled "$COOP_DIR/$PROFILE" "$GAME_DIR" && [[ -n "${SAVAGEWIND_COOP_SWMM_INI:-}" && -f "${SAVAGEWIND_COOP_SWMM_INI}" ]]; then
        swmm_en=1; swmm_ov=""
        while IFS= read -r line || [[ -n "$line" ]]; do
            line="${line%$'\r'}"
            if [[ "$line" =~ ^[[:space:]]*([^=]+)=[[:space:]]*(.*)[[:space:]]*$ ]]; then  # (no lazy "+?": BSD regex on macOS)
                k="$(printf '%s' "${BASH_REMATCH[1]}" | sed -e 's/[[:space:]]*$//' | tr '[:upper:]' '[:lower:]')"
                v="$(printf '%s' "${BASH_REMATCH[2]}" | sed -e 's/[[:space:]]*$//')"
                if [[ "$k" == "enabled" ]]; then
                    vl="$(printf '%s' "$v" | tr '[:upper:]' '[:lower:]')"
                    [[ "$vl" == "0" || "$vl" == "false" || "$vl" == "off" || "$vl" == "no" ]] && swmm_en=0 || swmm_en=1
                elif [[ "$k" == "overlay" ]]; then
                    swmm_ov="${v%/}"
                fi
            fi
        done < "${SAVAGEWIND_COOP_SWMM_INI}"
        if [[ "$swmm_en" -eq 1 && -n "$swmm_ov" && -d "$swmm_ov" ]]; then
            MOD_ARGS+=(--mods "$swmm_ov")
        fi
    fi
    if [[ "${SAVAGEWIND_COOP_MODSTAB:-}" != "0" ]]; then
        romfs_root=""
        [[ "$(basename "$(dirname "$ROMFS")")" == "extracted" ]] && romfs_root="$(dirname "$(dirname "$ROMFS")")"
        seen_roots=()
        for cand in "$COOP_DIR/$PROFILE" "$GAME_DIR" "$XDG_SW" "$XDG_DEFAULT" "$romfs_root"; do
            [[ -n "$cand" && -f "$cand/mods.txt" ]] || continue
            canon="$(canon_path "$cand")"
            dup=0
            for s in "${seen_roots[@]:-}"; do [[ "$s" == "$canon" ]] && dup=1 && break; done
            (( dup )) && continue
            seen_roots+=("$canon")
            MOD_ARGS+=(--mods-root "$cand")
        done
    fi
fi

# (per-mod looks) a merged SWMM overlay (found above or passed by play_coop.sh) becomes one look per character mod
if [[ "${SAVAGEWIND_COOP_MODS:-}" != "0" ]] && (( ${#MOD_ARGS[@]} )); then
    new_args=()
    for ((ai = 0; ai < ${#MOD_ARGS[@]}; ai++)); do
        if [[ "${MOD_ARGS[$ai]}" == "--mods" ]] && (( ai + 1 < ${#MOD_ARGS[@]} )); then
            ai=$((ai + 1))
            if permod_args "${MOD_ARGS[$ai]}"; then
                new_args+=(${PERMOD_ARGS[@]+"${PERMOD_ARGS[@]}"})
            else
                new_args+=(--mods "${MOD_ARGS[$ai]}")
            fi
        else
            new_args+=("${MOD_ARGS[$ai]}")
        fi
    done
    MOD_ARGS=(${new_args[@]+"${new_args[@]}"})
fi
if [[ "${SAVAGEWIND_COOP_SETUP_DRYRUN:-}" == "1" ]]; then printf 'builder args:'; printf ' [%s]' "${MOD_ARGS[@]:-}"; echo; exit 0; fi

# (coop-steam, GitHub #29) Optional Steam connection mode: copy the 64-bit libsteam_api.so (macOS: libsteam_api.dylib) from a Steam game the player
# already owns into this folder (the mod never ships Valve's library). Picks the newest copy (file time) that has the
# networking API the mod needs. Never fails the setup: without it Steam mode is just unavailable.
copy_steam_api() {
    local dest="$COOP_DIR/$STEAM_LIB" root vdf lib best="" best_t=0 f t
    local -a roots=() libs=()
    for root in "$HOME/.steam/steam" "$HOME/.steam/root" "$HOME/.local/share/Steam" \
                "$HOME/.var/app/com.valvesoftware.Steam/.local/share/Steam" "$HOME/snap/steam/common/.local/share/Steam" \
                "$HOME/Library/Application Support/Steam"; do
        [[ -d $root ]] && roots+=("$(cd "$root" && pwd -P)")
    done
    for root in ${roots[@]+"${roots[@]}"}; do
        libs+=("$root")
        vdf="$root/steamapps/libraryfolders.vdf"
        [[ -f $vdf ]] && while IFS= read -r lib; do libs+=("$lib"); done < <(sed -n 's/^[[:space:]]*"path"[[:space:]]*"\(.*\)"[[:space:]]*$/\1/p' "$vdf")
    done
    while IFS= read -r lib; do
        [[ -n $lib && -d $lib/steamapps/common ]] || continue
        while IFS= read -r -d '' f; do
            if (( IS_MAC )); then
                # Apple Silicon: an arm64 (or universal) Mach-O with the flat networking API
                if command -v lipo >/dev/null 2>&1; then
                    lipo -archs "$f" 2>/dev/null | grep -qw arm64 || continue
                else
                    [[ "$(head -c 4 "$f" | od -An -tx1 | tr -d ' \n')" == cffaedfe || "$(head -c 4 "$f" | od -An -tx1 | tr -d ' \n')" == cafebabe ]] || continue
                fi
            else
                # 64-bit ELF (EI_CLASS 2) with the flat networking API
                [[ $(head -c 5 "$f" | tail -c 1 | od -An -tu1 | tr -d ' ') == 2 ]] || continue
            fi
            grep -q 'SteamAPI_SteamNetworkingMessages_SteamAPI_v002' "$f" || continue
            t=$(file_mtime "$f" 2>/dev/null || echo 0)
            if (( t > best_t )); then best=$f; best_t=$t; fi
        done < <(find "$lib/steamapps/common" -maxdepth "$STEAM_DEPTH" -name "$STEAM_LIB" -type f -print0 2>/dev/null)
    done < <(printf '%s\n' ${libs[@]+"${libs[@]}"} | sort -u)
    if [[ -z $best ]]; then
        if [[ -f $dest ]]; then echo "Steam mode: keeping the $STEAM_LIB already in this folder."
        else echo "Steam mode unavailable: no Steam game with $STEAM_LIB found (Direct still works)."; fi
        return 0
    fi
    if [[ -f $dest ]] && cmp -s "$best" "$dest"; then echo "Steam mode: $STEAM_LIB is ready."; return 0; fi
    if cp -f -- "$best" "$dest" 2>/dev/null; then
        echo "Steam mode: copied $STEAM_LIB from your Steam game '$(printf '%s' "${best#*/steamapps/common/}" | cut -d/ -f1)'."
    else echo "Steam mode unavailable: could not copy $STEAM_LIB (Direct still works)."; fi
    return 0
}

if [[ -x "$COOP_DIR/overlay-builder/coop-overlay" ]]; then
    # (the ready-made package: the builder with its own Python)
    BUILDER=("$COOP_DIR/overlay-builder/coop-overlay")
else
    PY="$(find_or_create_python)"
    BUILDER=("$PY" "$COOP_DIR/build_overlay.py")
fi
BUILD_ARGS=(--play --game "$ROMFS" --out "$OUT_DIR")
(( ${#MOD_ARGS[@]} )) && BUILD_ARGS+=("${MOD_ARGS[@]}")
[[ -n "$MODS_STAMP" ]] && BUILD_ARGS+=(--mods-stamp "$MODS_STAMP")
copy_steam_api
echo "Building the co-op files from your game files (a few minutes, more with mods)..."
"${BUILDER[@]}" "${BUILD_ARGS[@]}"
init_coop_ini "$COOP_DIR/$PROFILE"
echo 'Co-op setup done. Start the game with play_coop.sh (next to this script).'
