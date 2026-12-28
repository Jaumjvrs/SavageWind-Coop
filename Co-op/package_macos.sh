#!/bin/bash
# Builds the ready-made macOS co-op package (Apple Silicon): "Savage Wind Co-op.app" in
#   build/dist/SavageWind-Coop-macos-arm64.zip (+ .sha256)
# No game code or game files are included: the program uses the game library that normal Savage Wind (the official
# macOS app, "Savage Wind.app") builds on the player's Mac from their own game files, in
# ~/Library/Application Support/local.savagewind/extracted.
#
# The app holds the same Co-op folder as the Linux package (Contents/Resources/Co-op: the program, its libraries in
# lib/, MoltenVK, the setup program, the scripts). Its launcher (Contents/MacOS/coop-launcher) copies that folder to
# ~/Library/Application Support/SavageWind-Coop/Co-op (an app downloaded from the internet runs from a read-only
# place; play/ and local/ there are kept across updates) and starts play_coop.sh --menu from there.
#
# Run it from the repository root on an Apple Silicon Mac (or GitHub's macos-15 runner) with the Xcode command line
# tools, cmake and Python 3.12:  bash Co-op/package_macos.sh
# The library part (make deps, as for Savage Wind's own .app) downloads pinned sources; the setup program needs oead
# and PyInstaller from PyPI; MoltenVK comes from Homebrew (brew install molten-vk), as in Savage Wind's .app.
set -euo pipefail
cd "$(dirname "$0")/.."
root=$(pwd)
MIN=15.0
B=build/mac15-coop
L=$root/build/macos
VERSION=$(tr -d '\r\n' < Co-op/VERSION)
dist=$root/build/dist
APP="$L/Savage Wind Co-op.app"
C="$APP/Contents"
out="$C/Resources/Co-op"
name=SavageWind-Coop-macos-arm64.zip
PY=${PYTHON:-python3.12}

chmod +x tools/*.sh  # (the public repository keeps no executable bits on upstream's tool scripts)
echo "== 1/5 libraries"
make deps
# Opus (the co-op voice chat), static, as tools/linux/build_deps.sh builds it for the Linux package
if [ ! -f build/deps/lib/libopus.a ]; then
    S=build/deps/src; mkdir -p "$S"
    [ -f "$S/opus-1.5.2.tar.gz" ] || curl -fsSL -o "$S/opus-1.5.2.tar.gz" https://downloads.xiph.org/releases/opus/opus-1.5.2.tar.gz
    echo "65c1d2f78b9f2fb20082c38cbe47c951ad5839345876e46941612ee87f9a7ce1  $S/opus-1.5.2.tar.gz" | shasum -a 256 -c --quiet
    rm -rf "$S/opus" && mkdir -p "$S/opus" && tar -xf "$S/opus-1.5.2.tar.gz" -C "$S/opus" --strip-components 1
    MACOSX_DEPLOYMENT_TARGET=$MIN cmake -S "$S/opus" -B "$S/opus/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$root/build/deps" -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_OSX_DEPLOYMENT_TARGET=$MIN \
        -DBUILD_SHARED_LIBS=OFF -DOPUS_BUILD_SHARED_LIBRARY=OFF -DOPUS_BUILD_PROGRAMS=OFF -DOPUS_BUILD_TESTING=OFF
    cmake --build "$S/opus/build" -j"$(sysctl -n hw.ncpu)" && cmake --install "$S/opus/build"
    mkdir -p build/deps/share/licenses/opus && cp "$S/opus/COPYING" build/deps/share/licenses/opus/COPYING
fi

echo "== 2/5 the game program"
make -j"$(sysctl -n hw.ncpu)" RENDERER=vulkan B=$B MACOS_MIN=$MIN DEPS=build/deps $B/savagewind
if nm "$B/savagewind" | grep ' _f_70' >/dev/null; then echo "game code is linked in: not packaging"; exit 1; fi
ids=$(make -s RENDERER=vulkan B=$B MACOS_MIN=$MIN DEPS=build/deps -f Makefile -f - print-coop-ids \
      <<<'print-coop-ids: ; @printf "%s\n" $(GAMELIB_ID) $(GAMELIB_ID_COMPAT)')
echo "game library ids: $(echo $ids)"

echo "== 3/5 the setup program (builds the co-op files from the player's game files)"
V=$L/coop-venv
[ -x "$V/bin/pyinstaller" ] || { rm -rf "$V" && "$PY" -m venv "$V" &&
    "$V/bin/python" -m pip install -q --disable-pip-version-check oead==1.3.0 zstandard==0.26.0 pyinstaller==6.22.3; }
"$V/bin/python" -m PyInstaller --noconfirm --clean --log-level WARN --onedir --name coop-overlay \
    --paths Co-op --hidden-import astree_tables --hidden-import bfres_rename --hidden-import look_clips --hidden-import armor_dye --hidden-import zstandard \
    --distpath "$L/coop-overlay-dist" --workpath "$L/coop-pyinstaller" \
    --specpath "$L/coop-pyinstaller" Co-op/build_overlay.py

echo "== 4/5 the app"
rm -rf "$APP" && mkdir -p "$C/MacOS" "$out/lib" "$out/colour-luts" "$out/licenses" "$out/vulkan/icd.d" "$dist"
cp "$B/savagewind" "$out/"
strip -S "$out/savagewind"
printf '%s\n' $ids > "$out/gamelib.id"
cp -R "$L/coop-overlay-dist/coop-overlay" "$out/overlay-builder"
cp Co-op/play_coop.sh Co-op/setup_coop.sh Co-op/build_overlay.py Co-op/astree_tables.py Co-op/bfres_rename.py Co-op/look_clips.py Co-op/armor_dye.py \
   Co-op/CHANGELOG.md Co-op/VERSION docs/coop-macos.md "$out/"
chmod +x "$out/play_coop.sh" "$out/setup_coop.sh" "$out/savagewind"
cp docs/icon/icon_1024.png "$out/icon.png"
cp docs/media/wordmark.png docs/media/wordmark_config.png docs/media/wordmark_boot.png docs/media/default_splash.jpg "$out/"
cp runtime/nvn/vulkan/vk_pipelines.seed "$out/"
cp third_party/fonts/FiraSans/FiraSans-SemiBold.ttf third_party/fonts/FiraSans/FiraSans-Medium.ttf \
   third_party/fonts/NotoSansThai/NotoSansThai-Medium.ttf third_party/fonts/NotoSansHebrew/NotoSansHebrew-Medium.ttf \
   third_party/fonts/FontAwesome/fa-solid-900.ttf "$out/"
cp third_party/luts/*.cube third_party/luts/README.md "$out/colour-luts/"
cp LICENSE "$out/LICENSE-SavageWind.txt"
cp README.md "$out/licenses/README.md"  # (licences and source links of the bundled components)
[ -f docs/third-party.md ] && cp docs/third-party.md "$out/licenses/third-party.md"
cp third_party/fonts/FiraSans/OFL.txt "$out/licenses/FiraSans-OFL.txt"
cp third_party/fonts/NotoSansThai/OFL.txt "$out/licenses/NotoSansThai-OFL.txt"
cp third_party/fonts/NotoSansHebrew/OFL.txt "$out/licenses/NotoSansHebrew-OFL.txt"
cp third_party/fonts/FontAwesome/LICENSE.txt "$out/licenses/FontAwesome-LICENSE.txt"
cp third_party/FidelityFX/LICENSE.txt "$out/licenses/FidelityFX-LICENSE.txt"
[ -f build/deps/share/licenses/opus/COPYING ] && cp build/deps/share/licenses/opus/COPYING "$out/licenses/Opus-LICENSE.txt"

# libraries: every non-system dylib the program loads (recursively), into lib/, references rewritten to @rpath (as
# tools/bundle_macos.sh does for Savage Wind's own .app)
is_system() { case "$1" in /usr/lib/*|/System/*) return 0;; esac; return 1; }
find_dep() {  # <reference> <file that has it> -> a real file
    case "$1" in
    @rpath/*|@loader_path/*|@executable_path/*)
        local n=${1#*/} d
        for d in "$(dirname "$2")" "$root/build/deps/lib" /opt/homebrew/lib; do [ -e "$d/$n" ] && { echo "$d/$n"; return; }; done
        echo "cannot resolve $1 (from $2)" >&2; exit 1;;
    *) echo "$1";;
    esac
}
deps_of() { otool -L "$1" | tail -n +2 | awk '{print $1}' | grep -v "^$(otool -D "$1" | tail -n +2 | head -1)\$" || true; }
src_of() { local s; s="$(dirname "$1")/.$(basename "$1").src"; if [ -f "$s" ]; then cat "$s"; else echo "$1"; fi; }
queue="$out/savagewind"
copied=" "
while [ -n "$queue" ]; do
    f=${queue%%|*}; [ "$queue" = "$f" ] && queue= || queue=${queue#*|}
    for dep in $(deps_of "$f"); do
        is_system "$dep" && continue
        n=$(basename "$dep")
        if [[ "$copied" != *" $n "* ]]; then
            real=$(find_dep "$dep" "$(src_of "$f")")
            cp -L "$real" "$out/lib/$n"
            chmod u+w "$out/lib/$n"
            install_name_tool -id "@rpath/$n" "$out/lib/$n" 2>/dev/null
            echo "$real" > "$out/lib/.$n.src"
            copied+="$n "
            queue=${queue:+$queue|}$out/lib/$n
        fi
        [ "$dep" = "@rpath/$n" ] || install_name_tool -change "$dep" "@rpath/$n" "$f" 2>/dev/null
    done
done
rm -f "$out/lib"/.*.src
# MoltenVK, the Vulkan driver: play_coop.sh points the loader at this manifest (VK_DRIVER_FILES)
MVK=${MOLTENVK:-/opt/homebrew/opt/molten-vk/lib/libMoltenVK.dylib}
[ -f "$MVK" ] || { echo "no $MVK (brew install molten-vk, or MOLTENVK=<libMoltenVK.dylib>)"; exit 1; }
cp -L "$MVK" "$out/lib/libMoltenVK.dylib"
chmod u+w "$out/lib/libMoltenVK.dylib"
install_name_tool -id "@rpath/libMoltenVK.dylib" "$out/lib/libMoltenVK.dylib" 2>/dev/null
cat > "$out/vulkan/icd.d/MoltenVK_icd.json" <<'EOF'
{
    "file_format_version": "1.0.0",
    "ICD": {
        "library_path": "../../lib/libMoltenVK.dylib",
        "api_version": "1.4.0",
        "is_portability_driver": true
    }
}
EOF
rpaths() { otool -l "$1" | awk '/LC_RPATH/ {getline; getline; print $2}'; }
for r in $(rpaths "$out/savagewind"); do install_name_tool -delete_rpath "$r" "$out/savagewind"; done
install_name_tool -add_rpath "@executable_path/lib" "$out/savagewind"
for f in "$out/lib"/*.dylib; do
    for r in $(rpaths "$f"); do install_name_tool -delete_rpath "$r" "$f"; done
    install_name_tool -add_rpath "@loader_path" "$f" 2>/dev/null || true
done

# the launcher and the bundle
cat > "$C/MacOS/coop-launcher" <<'EOF'
#!/bin/bash
# Savage Wind Co-op for macOS (Co-op/package_macos.sh). Copies the co-op files out of this app into
# ~/Library/Application Support/SavageWind-Coop/Co-op when they changed (play/ and local/ there are kept), checks that
# normal Savage Wind is set up, then starts the game with the in-game Co-op menu (play_coop.sh --menu). The first start
# also builds the co-op files from your game files (a few minutes). Log: ~/Library/Application Support/SavageWind-Coop/launcher.log
set -u
RES="$(cd "$(dirname "$0")/../Resources" && pwd -P)"
HOMEDIR="$HOME/Library/Application Support/SavageWind-Coop"
DEST="$HOMEDIR/Co-op"
SW="${SAVAGEWIND_DATA_ROOT:-$HOME/Library/Application Support/local.savagewind}"
mkdir -p "$HOMEDIR"
LOG="$HOMEDIR/launcher.log"
[ -f "$LOG" ] && [ "$(stat -f %z "$LOG")" -gt 2000000 ] && mv -f "$LOG" "$LOG.old"
exec >>"$LOG" 2>&1
echo "== $(date '+%Y-%m-%d %H:%M:%S') Savage Wind Co-op $(cat "$RES/Co-op/VERSION" 2>/dev/null), macOS $(sw_vers -productVersion)"
dialog() {  # <message>
    local m=${1//\\/\\\\}; m=${m//\"/\\\"}
    osascript -e "display dialog \"$m\" buttons {\"OK\"} default button 1 with title \"Savage Wind Co-op\"" >/dev/null 2>&1 || true
}
stamp="$(cat "$RES/Co-op/VERSION")-$(stat -f %m "$RES/Co-op/savagewind")-$(stat -f %z "$RES/Co-op/savagewind")"
if [ "$(cat "$DEST/.app-stamp" 2>/dev/null)" != "$stamp" ]; then
    echo "copying the co-op files to $DEST"
    mkdir -p "$DEST"
    for item in "$RES/Co-op/"*; do
        n=$(basename "$item")
        rm -rf "${DEST:?}/$n"
        cp -RX "$item" "$DEST/$n" || { dialog "Could not copy the co-op files to $DEST."; exit 1; }
    done
    xattr -dr com.apple.quarantine "$DEST" 2>/dev/null || true
    echo "$stamp" > "$DEST/.app-stamp"
fi
if [ ! -d "$SW/extracted/romfs" ]; then
    dialog "Set up normal Savage Wind first: open the Savage Wind app once and give it your game files (Breath of the Wild 1.9.0). Then open Savage Wind Co-op again."
    exit 1
fi
if [ ! -f "$SW/extracted/swgame.dylib" ]; then
    dialog "Savage Wind has not built its game code yet: open the Savage Wind app once and let it finish setting up. Then open Savage Wind Co-op again."
    exit 1
fi
if [ ! -d "$DEST/local/overlay" ]; then
    osascript -e 'display notification "First start: building the co-op files from your game files (a few minutes)." with title "Savage Wind Co-op"' >/dev/null 2>&1 || true
fi
/bin/bash "$DEST/play_coop.sh" --menu --foreground
rc=$?
echo "play_coop.sh ended with $rc"
if [ $rc -ne 0 ]; then
    dialog "Savage Wind Co-op stopped with an error ($rc). The details are in $LOG (and $DEST/play/savagewind.log)."
fi
exit $rc
EOF
chmod +x "$C/MacOS/coop-launcher"
cp docs/icon/icon.icns "$C/Resources/icon.icns"
cat > "$C/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleDevelopmentRegion</key><string>en</string>
    <key>CFBundleExecutable</key><string>coop-launcher</string>
    <key>CFBundleIdentifier</key><string>local.savagewind.coop</string>
    <key>CFBundleName</key><string>Savage Wind Co-op</string>
    <key>CFBundleDisplayName</key><string>Savage Wind Co-op</string>
    <key>CFBundleIconFile</key><string>icon</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleShortVersionString</key><string>$(echo "$VERSION" | tr -cd '0-9.')</string>
    <key>CFBundleVersion</key><string>$(echo "$VERSION" | tr -cd '0-9.')</string>
    <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
    <key>LSMinimumSystemVersion</key><string>$MIN</string>
    <key>LSArchitecturePriority</key><array><string>arm64</string></array>
    <key>LSApplicationCategoryType</key><string>public.app-category.games</string>
    <key>NSHighResolutionCapable</key><true/>
</dict>
</plist>
EOF
printf 'APPL????' > "$C/PkgInfo"

echo "== 5/5 signature and zip"
# ad-hoc signatures (Apple Silicon runs no unsigned code; the rewrites above broke the originals): every Mach-O
# inside, then the bundle. Not notarized: the first open needs Control-click > Open (docs/coop-macos.md).
while IFS= read -r f; do
    file -b "$f" | grep -q Mach-O && codesign -f -s - "$f"
done < <(find "$APP" -type f \( -perm -u+x -o -name '*.dylib' -o -name '*.so' \))
codesign -f -s - "$APP"
codesign --verify "$APP" || echo "WARNING: the app's signature does not verify"
if find "$APP" -name 'swgame*' | grep . >/dev/null; then echo "game code inside $APP"; exit 1; fi
rm -f "$dist/$name"
(cd "$L" && ditto -c -k --keepParent "Savage Wind Co-op.app" "$dist/$name")
shasum -a 256 "$dist/$name" | awk '{print $1}' > "$dist/$name.sha256"
echo "$dist/$name: $(du -h "$dist/$name" | cut -f1), $(ls "$out/lib" | wc -l | tr -d ' ') dylibs, sha256 $(cat "$dist/$name.sha256")"
