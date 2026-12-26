#!/usr/bin/env bash
# Savage Wind co-op (experimental) - start the game on Linux or macOS (Apple Silicon) for playing together online.
#
#   Host:  ./play_coop.sh --code <join code>
#   Join:  ./play_coop.sh --join 1.2.3.4 --code <join code>
#   Menu:  ./play_coop.sh --menu
#          co-op set up in the game (title screen > Co-op, or Options > Co-op); --join/--port/--code are ignored.
#
# Uses the co-op build (savagewind + swgame.so on Linux, swgame.dylib on macOS) and the co-op actor overlay (local/overlay next to this
# script), with its own data folder "play" next to it: settings, shader cache and a CO-OP COPY of the save (copied
# from the normal game the first time; the normal save is never written).
# Split screen (players 2-4 on this PC, one window): ./play_coop.sh --split, then Co-op > Split screen > Add player 2.
# Linux: split screen needs X11: on a Wayland desktop (and the Steam Deck) the game runs through XWayland
# (SDL_VIDEO_DRIVER=x11, the default here; --wayland keeps native Wayland, without split screen).
# macOS: split screen needs no X11 (every player gets a window of their own); --wayland does nothing there.
set -euo pipefail

# pwd -P: the real path (atomic distros link /home to /var/home; the linked-path check below would refuse it, issue #130)
COOP_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
GAME_DIR="$(dirname "$COOP_DIR")"

# (macOS, Apple Silicon: bash 3.2 and BSD tools, so no bash-4 syntax and no GNU-only options below)
IS_MAC=0; [[ "$(uname -s)" == Darwin ]] && IS_MAC=1
STAT_GNU=0; stat --version >/dev/null 2>&1 && STAT_GNU=1
if (( IS_MAC )); then
    PLATFORM_NAME="macOS"
    # where the base game keeps extracted/, save/, savagewind.ini ... on a Mac
    XDG_SW="$HOME/Library/Application Support/local.savagewind"
    LIB_EXT="dylib"
    STEAM_LIB="libsteam_api.dylib"
else
    PLATFORM_NAME="Linux"
    XDG_SW="${XDG_DATA_HOME:-$HOME/.local/share}/savagewind"
    LIB_EXT="so"
    STEAM_LIB="libsteam_api.so"
fi
# portable helpers (GNU tools on Linux, BSD tools on macOS)
sha256_of() {  # <file>: only the hash
    if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | awk '{print $1}'; else shasum -a 256 "$1" | awk '{print $1}'; fi
}
sha256_stdin() {  # the hash of stdin
    if command -v sha256sum >/dev/null 2>&1; then sha256sum | awk '{print $1}'; else shasum -a 256 | awk '{print $1}'; fi
}
# canon_path <path>: the real path of an existing folder (realpath -m where there is one), else the path as given
canon_path() {
    local p="$1" r
    if r="$(realpath -m "$p" 2>/dev/null)" && [[ -n "$r" ]]; then printf '%s' "$r"; return 0; fi
    if [[ -d "$p" ]] && r="$(cd "$p" 2>/dev/null && pwd -P)" && [[ -n "$r" ]]; then printf '%s' "$r"; return 0; fi
    printf '%s' "$p"
}
# mod_manifest <dir>: "relative path<TAB>size<TAB>mtime" per file (hidden paths left out), unsorted; only a fingerprint
if find /dev/null -maxdepth 0 -printf '' >/dev/null 2>&1; then
    mod_manifest() { find "$1" -type f ! -path '*/.*' -printf '%P\t%s\t%T@\n' 2>/dev/null; }
else
    mod_manifest() {
        local sflag=-f fmt=$'%N\t%z\t%m'
        if (( STAT_GNU )); then sflag=-c; fmt=$'%n\t%s\t%Y'; fi
        (cd "$1" 2>/dev/null && find . -type f ! -path '*/.*' -exec stat "$sflag" "$fmt" {} + 2>/dev/null) | sed -e 's|^\./||'
    }
fi
# force_borderless <ini>: rewrite an "fullscreen_mode = (auto|exclusive|nothing)" line (any case) to borderless
force_borderless() {
    local ini="$1" tmp
    tmp="$(mktemp "${ini}.XXXXXX")"
    awk '{ if (tolower($0) ~ /^[[:space:]]*fullscreen_mode[[:space:]]*=[[:space:]]*(auto|exclusive)?[[:space:]]*$/) print "fullscreen_mode = borderless"; else print }' "$ini" > "$tmp" \
        && cat "$tmp" > "$ini"
    rm -f "$tmp"
}

JOIN=""
ASK_JOIN=0
FROM_WINDOW=0
PORT=47000
CODE=""
FRESH_SAVE=0
PROFILE="play"
PAD=""
MUTE=0
MENU=0
EXCLUSIVE=0
WAYLAND=0

usage() {
    cat <<EOF
Usage: ./play_coop.sh [options]

Start Savage Wind co-op on $PLATFORM_NAME (Host, Join, or in-game Co-op menu).

Options:
  --join <ip[:port]>     Join the host at IPv4 address (or ip:port); omit to host
  --ask-join             Prompt interactively for the host IPv4 address and room code
  --port <1024..65535>   UDP port (default: 47000)
  --code <code>          Room code (both players must use the same code)
  --menu                 Configure co-op inside the game (title screen > Co-op or Options > Co-op)
  --fresh-save           Archive the current co-op save and copy the normal save again
  --profile <name>       Data folder name next to this script (default: play, or play-NAME)
  --pad <1..4|none>      Controller number (1..4) or 'none' (keyboard and mouse only)
  --mute                 Start with audio muted (SAVAGEWIND_NO_AUDIO=1)
  --exclusive            Do not force fullscreen_mode = borderless in play/savagewind.ini
  --foreground           Wait for the game process in the foreground instead of backgrounding
  --split                Split screen on this PC: like --menu; add players in Co-op > Split screen
EOF
    if (( IS_MAC )); then
        cat <<'EOF'
  --wayland              (no effect on macOS)
  -h, --help             Show this help message

Split screen on macOS: every player gets a window of their own (no X11 needed).
Each extra player has a data folder play/split-playerN (a copy of player 1's save, made once).
EOF
    else
        cat <<'EOF'
  --wayland              Native Wayland instead of XWayland (no split screen then)
  -h, --help             Show this help message

Split screen needs X11 (on Wayland desktops and the Steam Deck: XWayland, used by default).
Each extra player has a data folder play/split-playerN (a copy of player 1's save, made once).
EOF
    fi
}

FOREGROUND=0
while [[ $# -gt 0 ]]; do
    case "$1" in
        --join|-Join)
            JOIN="$2"; shift 2 ;;
        --ask-join|-AskJoin)
            ASK_JOIN=1; shift ;;
        --from-window|-FromWindow)
            FROM_WINDOW=1; shift ;;
        --port|-Port)
            PORT="$2"; shift 2 ;;
        --code|-Code)
            CODE="$2"; shift 2 ;;
        --fresh-save|-FreshSave)
            FRESH_SAVE=1; shift ;;
        --profile|-Profile)
            PROFILE="$2"; shift 2 ;;
        --pad|-Pad)
            PAD="$2"; shift 2 ;;
        --mute|-Mute)
            MUTE=1; shift ;;
        --menu|-Menu)
            MENU=1; shift ;;
        --exclusive|-Exclusive)
            EXCLUSIVE=1; shift ;;
        --foreground|-Foreground)
            FOREGROUND=1; shift ;;
        --split|-Split)
            MENU=1; shift
            # (an old Windows-style half argument, e.g. --split top: not needed, the game lays the panes out)
            [[ ${1:-} =~ ^(top|bottom|left|right)$ ]] && shift
            ;;
        --wayland|-Wayland)
            WAYLAND=1; shift ;;
        --play|--skip-launcher|--no-launcher|--game|run)
            shift ;;
        -h|--help|-Help)
            usage; exit 0 ;;
        *)
            if [[ "$1" != -* && -d "$1" ]]; then
                if [[ -d "$1/romfs" ]]; then
                    export SAVAGEWIND_EXTRACTED="$1"
                elif [[ -d "$1/extracted/romfs" ]]; then
                    export SAVAGEWIND_EXTRACTED="$1/extracted"
                fi
                shift
            else
                echo "play_coop.sh: unknown option: $1" >&2
                usage >&2
                exit 1
            fi ;;
    esac
done

if [[ "${SWMM_LAUNCHED:-}" == "1" && -z "$JOIN" && -z "$CODE" && "$ASK_JOIN" -eq 0 ]]; then
    MENU=1
    FOREGROUND=1
fi

if [[ "$FROM_WINDOW" -eq 1 ]]; then
    JOIN="${SW_WINDOW_JOIN:-}"
    CODE="${SW_WINDOW_CODE:-}"
    unset SW_WINDOW_JOIN SW_WINDOW_CODE
fi

if [[ "$ASK_JOIN" -eq 1 ]]; then
    read -r -p "Host IPv4 address: " JOIN
    JOIN="$(printf '%s' "$JOIN" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//')"
    if [[ -z "$JOIN" ]]; then
        echo "Error: Enter the host address to join." >&2
        exit 1
    fi
    read -r -p "Room code: " CODE
fi

if ! [[ "$PORT" =~ ^[0-9]+$ ]] || (( PORT < 1024 || PORT > 65535 )); then
    echo "Error: Port must be between 1024 and 65535." >&2
    exit 1
fi

if [[ -n "$JOIN" ]]; then
    if ! [[ "$JOIN" =~ ^([0-9]{1,3}(\.[0-9]{1,3}){3})(:([0-9]+))?$ ]]; then
        echo "Error: Enter an IPv4 address, optionally followed by :port." >&2
        exit 1
    fi
    ip_part="${BASH_REMATCH[1]}"
    port_part="${BASH_REMATCH[4]:-}"
    IFS='.' read -r o1 o2 o3 o4 <<< "$ip_part"
    for oct in "$o1" "$o2" "$o3" "$o4"; do
        if (( 10#$oct < 0 || 10#$oct > 255 )); then
            echo "Error: Invalid host IP address." >&2
            exit 1
        fi
    done
    if [[ -n "$port_part" ]] && (( 10#$port_part < 1 || 10#$port_part > 65535 )); then
        echo "Error: Invalid host port." >&2
        exit 1
    fi
fi

if [[ -n "$PAD" ]] && ! [[ "$PAD" =~ ^([1-4]|none)$ ]]; then
    echo "Error: --pad must be 1..4 or none." >&2
    exit 1
fi

if ! [[ "$PROFILE" =~ ^play(-[a-zA-Z0-9_-]+)?$ ]]; then
    echo "Error: Profile must be play or play-NAME (letters, digits, underscores and hyphens only)." >&2
    exit 1
fi

DATA_DIR="$COOP_DIR/$PROFILE"
# Reject symlinks in ancestors or existing data tree (matches launcher_common.ps1 Get-CoopDataPath).
ancestor="$DATA_DIR"
while [[ -n "$ancestor" && "$ancestor" != "/" ]]; do
    if [[ -L "$ancestor" ]]; then
        echo "Error: Linked data paths are not supported: $ancestor" >&2
        exit 1
    fi
    ancestor="$(dirname "$ancestor")"
done
if [[ -d "$DATA_DIR" ]]; then
    bad_link="$(find "$DATA_DIR" -type l -print -quit 2>/dev/null || true)"
    if [[ -n "$bad_link" ]]; then
        echo "Error: Linked data paths are not supported: $bad_link" >&2
        exit 1
    fi
fi

# Locate extracted/ game files.
EXTRACTED="${SAVAGEWIND_EXTRACTED:-}"
if [[ -z "$EXTRACTED" ]]; then
    for candidate in \
        "$GAME_DIR/extracted" \
        "$COOP_DIR/upstream/extracted" \
        "$COOP_DIR/upstream-avatar/extracted" \
        "$XDG_SW/extracted"; do
        if [[ -d "$candidate/romfs" ]]; then
            EXTRACTED="$candidate"
            break
        fi
    done
fi
if [[ -z "$EXTRACTED" || ! -d "$EXTRACTED/romfs" ]]; then
    echo "Error: Could not find extracted/romfs. Set SAVAGEWIND_EXTRACTED=/path/to/extracted." >&2
    exit 1
fi

# Locate the co-op executable (savagewind) and game library (swgame.so on Linux, swgame.dylib on macOS).
EXE="${SAVAGEWIND_COOP_EXE:-}"
LIBRARY="${SAVAGEWIND_GAME_LIB:-}"
SOURCE_BUILD=0
if [[ -z "$EXE" ]]; then
    # (the public repository: this script is in Co-op/, the build in the folder above; then the developer layout)
    for candidate in \
        "$GAME_DIR/build-linux/savagewind" \
        "$GAME_DIR/build/savagewind" \
        "$COOP_DIR/upstream/build-linux/savagewind" \
        "$COOP_DIR/upstream/build/savagewind" \
        "$COOP_DIR/upstream-avatar/build-linux/savagewind" \
        "$COOP_DIR/upstream-avatar/build/savagewind" \
        "$COOP_DIR/savagewind"; do
        if [[ -x "$candidate" ]]; then
            EXE="$candidate"
            [[ "$candidate" != "$COOP_DIR/savagewind" ]] && SOURCE_BUILD=1
            break
        fi
    done
fi
if [[ -z "$EXE" || ! -x "$EXE" ]]; then
    echo "Error: Co-op $PLATFORM_NAME executable (savagewind) not found. Build it first or set SAVAGEWIND_COOP_EXE." >&2
    exit 1
fi

if [[ -z "$LIBRARY" ]]; then
    exe_dir="$(dirname "$EXE")"
    if [[ -f "$exe_dir/swgame.$LIB_EXT" ]]; then
        LIBRARY="$exe_dir/swgame.$LIB_EXT"
    elif [[ -f "$EXTRACTED/swgame.$LIB_EXT" ]]; then
        LIBRARY="$EXTRACTED/swgame.$LIB_EXT"
    fi
fi
if [[ -z "$LIBRARY" || ! -f "$LIBRARY" ]]; then
    echo "Error: Missing swgame.$LIB_EXT - the $PLATFORM_NAME game library is not built or set up on this PC." >&2
    exit 1
fi

if [[ "$SOURCE_BUILD" -eq 0 && -f "$COOP_DIR/gamelib.id" && -f "$LIBRARY.id" ]]; then
    # (one id per line: the normal one and the one Savage Wind builds for CPUs without AVX2)
    have="$(tr -d '[:space:]' < "$LIBRARY.id")"
    if ! tr -d '\r' < "$COOP_DIR/gamelib.id" | grep -qxF -- "$have"; then
        echo "Error: This co-op build doesn't match your Savage Wind game library ($have)." >&2
        echo "Set up the normal Savage Wind release this co-op version asks for (see coop-linux.md), then try again." >&2
        echo "A nightly build or a newer version does not work, even if its number looks the same." >&2
        exit 1
    fi
fi

OVERLAY="$COOP_DIR/local/overlay"
if [[ -n "${COOP_OVERLAY_DIR:-}" && -d "${COOP_OVERLAY_DIR}" ]]; then
    OVERLAY="$COOP_OVERLAY_DIR"
fi

# Discover active mods (SWMM+ settings.yml / incoming SWMM_LAUNCHED overlay, legacy SWMM via SAVAGEWIND_COOP_SWMM_INI,
# plus Savage Wind 0.7.0 Mods tab <root>/mods.txt + mods/) and fingerprint them so play_coop.sh rebuilds the overlay
# automatically when mods are enabled, disabled, reordered, or edited.
# Off switches match Windows: SAVAGEWIND_COOP_MODS=0 (all mods), SAVAGEWIND_COOP_SWMMPLUS=0 (SWMM+ only),
# SAVAGEWIND_COOP_MODSTAB=0 (Mods tab only), or swmm_mods = 0 in savagewind.ini.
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
                local i=0 ch next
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
    if swmm_ini_disabled "$DATA_DIR" "$GAME_DIR"; then return 1; fi
    if [[ "${SWMM_LAUNCHED:-}" == "1" && -n "${SAVAGEWIND_ROMFS_OVERLAY:-}" && -d "${SAVAGEWIND_ROMFS_OVERLAY}" ]]; then
        local inc="${SAVAGEWIND_ROMFS_OVERLAY%/}"
        local c_inc c_own
        c_inc="$(canon_path "$inc")"
        c_own="$(canon_path "$OVERLAY")"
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

MOD_ARGS=()
MOD_SWMM_DIR=""
MOD_ROOTS=()
if [[ "${SAVAGEWIND_COOP_MODS:-}" != "0" ]]; then
    swmm_plus_dir="$(find_swmm_plus_dir || true)"
    if [[ -n "$swmm_plus_dir" ]]; then
        MOD_SWMM_DIR="$swmm_plus_dir"
        MOD_ARGS+=(--mods "$swmm_plus_dir")
    elif ! swmm_ini_disabled "$DATA_DIR" "$GAME_DIR" && [[ -n "${SAVAGEWIND_COOP_SWMM_INI:-}" && -f "${SAVAGEWIND_COOP_SWMM_INI}" ]]; then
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
            MOD_SWMM_DIR="$swmm_ov"
            MOD_ARGS+=(--mods "$swmm_ov")
        fi
    fi
    if [[ "${SAVAGEWIND_COOP_MODSTAB:-}" != "0" ]]; then
        ext_root=""
        [[ "$(basename "$EXTRACTED")" == "extracted" ]] && ext_root="$(dirname "$EXTRACTED")"
        seen_roots=()
        for cand in "$DATA_DIR" "$GAME_DIR" "$XDG_SW" "$ext_root"; do
            [[ -n "$cand" && -f "$cand/mods.txt" ]] || continue
            canon="$(canon_path "$cand")"
            dup=0
            for s in "${seen_roots[@]:-}"; do [[ "$s" == "$canon" ]] && dup=1 && break; done
            (( dup )) && continue
            seen_roots+=("$canon")
            MOD_ROOTS+=("$cand")
            MOD_ARGS+=(--mods-root "$cand")
        done
    fi
fi

modstab_find_romfs() {
    local mod_dir="$1"
    local d base lower found=""
    for d in "$mod_dir/romfs" "$mod_dir/RomFS"; do
        [[ -d "$d" ]] && { printf '%s' "$d"; return 0; }
    done
    while IFS= read -r d; do
        base="$(basename "$d")"
        lower="$(printf '%s' "$base" | tr '[:upper:]' '[:lower:]')"
        if [[ "$lower" == "romfs" ]]; then
            found="$d"; break
        fi
    done < <(find "$mod_dir" -mindepth 1 -maxdepth 1 -type d 2>/dev/null | LC_ALL=C sort)
    printf '%s' "$found"
}

modstab_is_ignored_top() {
    local lower
    lower="$(printf '%s' "$1" | tr '[:upper:]' '[:lower:]')"
    case "$lower" in
        readme*|license*|info.json|meta.json|rules.txt|.ds_store|thumbs.db|*.md|*.py|*.bat|*.sh|*.ps1) return 0 ;;
        *) return 1 ;;
    esac
}

compute_mods_fp() {
    local layers=0
    local manifest=""
    if [[ -n "$MOD_SWMM_DIR" ]]; then
        layers=$((layers + 1))
        manifest+="SWMM|$MOD_SWMM_DIR"$'\n'
        manifest+="$(mod_manifest "$MOD_SWMM_DIR" | LC_ALL=C sort)"$'\n'
        if [[ -f "$MOD_SWMM_DIR/savagewind-mods.txt" ]]; then
            manifest+="SWMMLIST|$(sha256_of "$MOD_SWMM_DIR/savagewind-mods.txt")"$'\n'
        fi
    fi
    local root line first_line state id mod_dir romfs_sub rel top
    for root in "${MOD_ROOTS[@]:-}"; do
        [[ -n "$root" && -f "$root/mods.txt" ]] || continue
        local seen_ids=()
        first_line=1
        while IFS= read -r line || [[ -n "$line" ]]; do
            line="${line%$'\r'}"
            if (( first_line )); then
                line="${line#$'\xef\xbb\xbf'}"
                first_line=0
            fi
            line="$(printf '%s' "$line" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//')"
            [[ -z "$line" || "$line" == \#* || "$line" == \;* ]] && continue
            if [[ "$line" =~ ^([01])[[:space:]]+(.+)$ ]]; then
                state="${BASH_REMATCH[1]}"
                id="${BASH_REMATCH[2]}"
                local dup=0 s
                for s in "${seen_ids[@]:-}"; do [[ "$s" == "$id" ]] && dup=1 && break; done
                (( dup )) && continue
                seen_ids+=("$id")
                [[ "$state" == "1" ]] || continue
                mod_dir="$root/mods/$id"
                [[ -d "$mod_dir" ]] || continue
                layers=$((layers + 1))
                romfs_sub="$(modstab_find_romfs "$mod_dir")"
                manifest+="MODSTAB|$root|$id|${romfs_sub:+romfs}"$'\n'
                if [[ -n "$romfs_sub" ]]; then
                    manifest+="$(mod_manifest "$romfs_sub" | LC_ALL=C sort)"$'\n'
                else
                    while IFS= read -r rel; do
                        [[ -z "$rel" ]] && continue
                        top="${rel%%$'\t'*}"
                        if [[ "$top" != */* ]] && modstab_is_ignored_top "$top"; then continue; fi
                        manifest+="$rel"$'\n'
                    done < <(mod_manifest "$mod_dir" | LC_ALL=C sort)
                fi
            fi
        done < "$root/mods.txt"
    done
    if (( layers == 0 )); then
        printf 'none'
    else
        printf '%s' "$manifest" | sha256_stdin
    fi
}

MODS_FP="$(compute_mods_fp)"
STAMP="$OVERLAY/coop_overlay_version.txt"
MODS_STAMP_FILE="$OVERLAY/coop_mods_stamp.txt"
STAMP_OK=0
# (2026-12-16) the version the setup writes, read from build_overlay.py like the Windows launcher does (a fixed
# '2026-12-10-noshield' here no longer matched OVERLAY_VERSION '2026-12-15-lookpacks': Linux rebuilt at every start)
WANT_STAMP="$(sed -n "s/^OVERLAY_VERSION = '\([^']*\)'.*/\1/p" "$COOP_DIR/build_overlay.py" 2>/dev/null | head -n 1)"
if [[ -n "$WANT_STAMP" && -f "$STAMP" ]] && [[ "$(head -n 1 "$STAMP" | tr -d '\r\n')" == "$WANT_STAMP" ]]; then
    STAMP_OK=1
fi
MODS_STAMP_OK=0
if [[ -f "$MODS_STAMP_FILE" ]] && [[ "$(head -n 1 "$MODS_STAMP_FILE" | tr -d '\r\n')" == "$MODS_FP" ]]; then
    MODS_STAMP_OK=1
fi
if [[ "$STAMP_OK" -ne 1 || "$MODS_STAMP_OK" -ne 1 || ! -f "$OVERLAY/coop_astree.dat" || ! -f "$OVERLAY/Actor/Pack/Dm_CoopLinkE.sbactorpack" ]]; then
    echo "Setting up the co-op files from your game files (a few minutes, more with mods)..."
    setup_args=(--game "$EXTRACTED/romfs" --out "$OVERLAY" --profile "$PROFILE" --mods-stamp "$MODS_FP")
    (( ${#MOD_ARGS[@]} )) && setup_args+=("${MOD_ARGS[@]}")
    (( EXCLUSIVE )) && setup_args+=(--exclusive)
    # (2026-12-09, #98) also saved beside the overlay folder (as on Windows; the problem report includes it)
    SETUP_LOG="$(dirname "${OVERLAY%/}")/overlay-setup.log"
    mkdir -p "$(dirname "$SETUP_LOG")"
    bash "$COOP_DIR/setup_coop.sh" "${setup_args[@]}" 2>&1 | tee "$SETUP_LOG"
fi

for f in "$EXE" "$LIBRARY" "$OVERLAY/Actor/Pack/Dm_CoopLinkE.sbactorpack" "$OVERLAY/Actor/Pack/Dm_CoopSword.sbactorpack"; do
    if [[ ! -f "$f" ]]; then
        echo "Error: Missing $f - the co-op build or overlay is not set up on this PC." >&2
        exit 1
    fi
done

if pgrep -x savagewind >/dev/null 2>&1; then
    echo "Warning: Savage Wind is already running." >&2
fi

# Prepare the co-op data folder once from the normal game's settings and save.
mkdir -p "$DATA_DIR"

shopt -s nullglob
for ttf in "$COOP_DIR"/*.ttf "$GAME_DIR"/*.ttf "$XDG_SW"/*.ttf; do
    base="$(basename "$ttf")"
    [[ -f "$DATA_DIR/$base" ]] || cp "$ttf" "$DATA_DIR/$base"
done
shopt -u nullglob

if [[ ! -d "$DATA_DIR/colour-luts" ]]; then
    if [[ -d "$GAME_DIR/colour-luts" ]]; then
        cp -R "$GAME_DIR/colour-luts" "$DATA_DIR/colour-luts"
    elif [[ -d "$XDG_SW/colour-luts" ]]; then
        cp -R "$XDG_SW/colour-luts" "$DATA_DIR/colour-luts"
    elif [[ -d "$COOP_DIR/colour-luts" ]]; then
        cp -R "$COOP_DIR/colour-luts" "$DATA_DIR/colour-luts"
    fi
fi

INI="$DATA_DIR/savagewind.ini"
if [[ ! -f "$INI" ]]; then
    for src in "$GAME_DIR/savagewind.ini" "$XDG_SW/savagewind.ini"; do
        if [[ -f "$src" ]]; then
            cp "$src" "$INI"
            break
        fi
    done
fi
if [[ "$EXCLUSIVE" -eq 0 && "${SAVAGEWIND_COOP_EXCLUSIVE:-}" != "1" ]]; then
    if [[ ! -f "$INI" ]]; then
        printf 'settings_version = 4\nfullscreen_mode = borderless\n' > "$INI"
    elif grep -qE '^[[:space:]]*fullscreen_mode[[:space:]]*=' "$INI"; then
        force_borderless "$INI"
    else
        printf '\nfullscreen_mode = borderless\n' >> "$INI"
    fi
fi

SAVE_DIR="$DATA_DIR/save"
if [[ "$FRESH_SAVE" -eq 1 && -d "$SAVE_DIR" ]]; then
    old="$SAVE_DIR-old-$(date +%Y%m%d-%H%M%S)"
    mv "$SAVE_DIR" "$old"
    echo "Previous co-op save kept as $old"
fi
if [[ ! -d "$SAVE_DIR" ]]; then
    if [[ -d "$GAME_DIR/save" ]]; then
        cp -R "$GAME_DIR/save" "$SAVE_DIR"
        echo "Co-op save created from your normal save (your normal save stays untouched)."
    elif [[ -d "$XDG_SW/save" ]]; then
        cp -R "$XDG_SW/save" "$SAVE_DIR"
        echo "Co-op save created from your normal save (your normal save stays untouched)."
    else
        mkdir -p "$SAVE_DIR"
        echo "No normal save on this PC yet: the co-op game starts a new adventure."
    fi
fi

if [[ ! -d "$DATA_DIR/cache" ]]; then  # (after the save: a full disk must not cut it short)
    mkdir -p "$DATA_DIR/cache"
    for cdir in "$GAME_DIR/cache" "$XDG_SW/cache"; do
        if [[ -d "$cdir" ]]; then
            find "$cdir" -maxdepth 1 -type f -exec cp {} "$DATA_DIR/cache/" \;
            for sub in xlate spirv text; do  # (folders: without them the pipeline list names shaders this one does not have)
                [[ -d "$cdir/$sub" ]] || continue
                cp -RL "$cdir/$sub" "$DATA_DIR/cache/" || {  # (-L: no link here, see "Linked data paths" above)
                    rm -rf "${DATA_DIR:?}/cache/$sub"
                    echo "Note: the shader cache could not be copied: the game makes it again as you play." >&2
                }
            done
            break
        fi
    done
fi

new_room_code() {
    local alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZ234567"
    local out=""
    local byte idx
    for _ in 1 2 3 4 5 6 7 8; do
        byte="$(od -An -N1 -tu1 /dev/urandom | tr -d '[:space:]')"
        idx=$(( byte & 31 ))
        out="${out}${alphabet:$idx:1}"
    done
    printf '%s' "$out"
}

export SAVAGEWIND_DATA_ROOT="$DATA_DIR"
if [[ "$MENU" -eq 1 ]]; then
    unset SAVAGEWIND_SAVE_DIR
    export SAVAGEWIND_DEFAULT_SAVE_DIR="$SAVE_DIR"
else
    export SAVAGEWIND_SAVE_DIR="$SAVE_DIR"
fi
export SAVAGEWIND_SETTINGS="$INI"
export SAVAGEWIND_GAME_LIB="$LIBRARY"
export SAVAGEWIND_NO_LAUNCHER="1"
export SAVAGEWIND_ROMFS_OVERLAY="$OVERLAY"
export SAVAGEWIND_DLL_DIR="${SAVAGEWIND_DLL_DIR:-$COOP_DIR}"
# (coop-steam) the optional Steam connection mode loads the libsteam_api.so (macOS: .dylib) that setup copied from the player's own Steam game
[[ -f "$COOP_DIR/$STEAM_LIB" && -z "${SAVAGEWIND_STEAM_DLL:-}" ]] && export SAVAGEWIND_STEAM_DLL="$COOP_DIR/$STEAM_LIB"
export SWMM_MODS="0"

if (( IS_MAC )); then
    # macOS: split screen needs no X11 (a window per player), so SDL's video driver is left alone. The Vulkan driver
    # (MoltenVK) ships in the package: point the Vulkan loader at its manifest unless the player set one.
    if [[ -f "$COOP_DIR/vulkan/icd.d/MoltenVK_icd.json" && -z "${VK_DRIVER_FILES:-}" && -z "${VK_ICD_FILENAMES:-}" ]]; then
        export VK_DRIVER_FILES="$COOP_DIR/vulkan/icd.d/MoltenVK_icd.json"
        export VK_ICD_FILENAMES="$COOP_DIR/vulkan/icd.d/MoltenVK_icd.json"
    fi
else
    # Split screen puts every player's window into one X11 window: SDL on its x11 driver (XWayland on a Wayland desktop)
    if [[ "$WAYLAND" -eq 1 ]]; then
        unset SDL_VIDEO_DRIVER
    elif [[ -n "${DISPLAY:-}" ]]; then
        export SDL_VIDEO_DRIVER=x11
    elif [[ -n "${WAYLAND_DISPLAY:-}" ]]; then
        echo "Note: no X display (XWayland) found: split screen is unavailable." >&2
    fi
fi

unset SAVAGEWIND_CONTROL SAVAGEWIND_HIDDEN SAVAGEWIND_TEST_WARP SAVAGEWIND_INPUT SAVAGEWIND_LOG_FILES \
      SAVAGEWIND_SPLIT SAVAGEWIND_PAD SAVAGEWIND_NO_AUDIO SAVAGEWIND_WINDOW SAVAGEWIND_COOP_MENU
if [[ -n "${SAVAGEWIND_DEV_CONTROL:-}" ]]; then
    export SAVAGEWIND_CONTROL="$SAVAGEWIND_DEV_CONTROL"
    export SAVAGEWIND_COOP_SPLIT_CONTROL="$((SAVAGEWIND_DEV_CONTROL + 1))"
fi

if [[ "$MENU" -eq 1 ]]; then
    unset SAVAGEWIND_COOP_PORT SAVAGEWIND_COOP_PEER SAVAGEWIND_COOP_CODE SAVAGEWIND_COOP_NAME
    [[ -n "$PAD" ]] && export SAVAGEWIND_PAD="$PAD"
    [[ "$MUTE" -eq 1 ]] && export SAVAGEWIND_NO_AUDIO="1"
    echo "Co-op is set up in the game: title screen > Co-op (or Options > Co-op), then Start."
    echo "Split screen: Co-op > Split screen > Add player 2 (Ctrl+Tab or a click moves the keyboard between players)."
else
    CODE="$(printf '%s' "$CODE" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//')"
    if [[ -z "$JOIN" && -z "$CODE" && "${SAVAGEWIND_COOP_OPEN:-}" != "1" ]]; then
        CODE="$(new_room_code)"
    fi
    if [[ -n "$CODE" ]]; then
        export SAVAGEWIND_COOP_CODE="$CODE"
    else
        unset SAVAGEWIND_COOP_CODE
    fi
    [[ -n "$PAD" ]] && export SAVAGEWIND_PAD="$PAD"
    [[ "$MUTE" -eq 1 ]] && export SAVAGEWIND_NO_AUDIO="1"
    if [[ -n "$JOIN" ]]; then
        if [[ "$JOIN" =~ :[0-9]+$ ]]; then
            PEER="$JOIN"
        else
            PEER="${JOIN}:${PORT}"
        fi
        unset SAVAGEWIND_COOP_PORT
        export SAVAGEWIND_COOP_PEER="$PEER"
        echo "Joining $PEER"
    else
        unset SAVAGEWIND_COOP_PEER
        export SAVAGEWIND_COOP_PORT="$PORT"
        echo "Hosting on UDP port $PORT."
        [[ -n "$CODE" ]] && echo "Room code: $CODE"
        [[ -z "$CODE" ]] && echo "Open room: anyone who can reach this port can join."
        echo "Give the other player this PC's public IP address (your router must forward UDP port $PORT to this PC)."
    fi
fi

LOG="$DATA_DIR/savagewind.log"
if [[ -f "$LOG" ]]; then
    mv -f "$LOG" "$DATA_DIR/savagewind.prev.log"
fi

cd "$DATA_DIR"
if [[ "$FOREGROUND" -eq 1 ]]; then
    exec "$EXE" "$EXTRACTED" --play >"$DATA_DIR/stdout.log" 2>"$LOG"
fi

"$EXE" "$EXTRACTED" --play >"$DATA_DIR/stdout.log" 2>"$LOG" &
PID=$!
sleep 2.5
if ! kill -0 "$PID" 2>/dev/null; then
    wait "$PID" || EXIT_CODE=$?
    echo "Error: The game exited during startup (code ${EXIT_CODE:-1}). See $LOG" >&2
    exit 1
fi
echo "Game process started (PID $PID). Log: $LOG"
(
    wait "$PID" 2>/dev/null
    code=$?
    printf '%s game exited, code %d (0x%08X)\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$code" "$code" >> "$DATA_DIR/exit.log"
) >/dev/null 2>&1 &
