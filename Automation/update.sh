#!/usr/bin/env bash
# Regenerate the modkit's dump files from the installed game.
#
# The jmap dump has to read the running game's memory, and the game runs inside Proton's
# pressure-vessel container, so the Windows dump tools are injected into that container with
# steam-runtime-launch-client. There they share the game's wineserver, which as the parent of
# every wine process can read the game.
#
# The game must be installed through Steam and have run once before. The script starts the game
# itself and closes it when the dumps are done.
#
# WW_PROTON and WW_SLR override the Proton and the Steam Linux Runtime used to run the game.

set -euo pipefail

APP_ID=2489330                                  # game's steam app id
ENGINE_VERSION=GAME_UE5_8                       # game's engine version in cue4parse format
GAME_EXE_NAME=Whiskerwood-Win64-Shipping.exe    # game's windows executable name

here=$(cd "$(dirname "$0")" && pwd)
JMAP_DUMPER="$here/jmap_dumper/jmap_dumper.exe"
TABLEGRAPH="$here/TableGraph/TableGraph.exe"
COOKEDEXPORT="$here/CookedExport/CookedExport.exe"

die() { echo "update.sh: $*" >&2; exit 1; }

# Convert a path to the Windows path wine exposes it as.
winpath() { printf 'Z:%s' "$(readlink -m "$1")"; }

# Find the Steam directory.
STEAM_DIR=""
for d in "$HOME/.local/share/Steam" "$HOME/.steam/steam" "$HOME/.steam/root"; do
  [ -d "$d/steamapps" ] && { STEAM_DIR=$(cd "$d" && pwd); break; }
done
[ -n "$STEAM_DIR" ] || die "no Steam install under ~/.local/share/Steam or ~/.steam"

# Derive the game directory.
GAME_DIR="$STEAM_DIR/steamapps/common/Whiskerwood"
[ -d "$GAME_DIR" ] || die "no game at $GAME_DIR"

# Derive the game's paks directory.
PAKS_DIR="$GAME_DIR/Whiskerwood/Content/Paks"

# Read the game's version.
VERSION_FILE="$GAME_DIR/Whiskerwood/Content/Movies/Version.txt"
[ -f "$VERSION_FILE" ] || die "no Version.txt at $VERSION_FILE"
VERSION=$(tr -d ' \r\n' < "$VERSION_FILE")
[ -n "$VERSION" ] || die "$VERSION_FILE is empty"

# Derive the game's Proton prefix.
COMPAT_DATA="$STEAM_DIR/steamapps/compatdata/$APP_ID"
WINEPREFIX_DIR="$COMPAT_DATA/pfx"
[ -d "$WINEPREFIX_DIR" ] || die "no Proton prefix at $WINEPREFIX_DIR; run the game in Steam and try again"

# Read the Proton the game last ran under.
if [ -n "${WW_PROTON:-}" ]; then
  PROTON="$WW_PROTON"
  [ -x "$PROTON/proton" ] || die "no Proton at $PROTON; check WW_PROTON and try again"
else
  CONFIG_INFO="$COMPAT_DATA/config_info"
  [ -f "$CONFIG_INFO" ] || die "no config_info at $CONFIG_INFO; run the game in Steam and try again"
  PROTON=$(sed -n '2s|/files/share/fonts/$||p' "$CONFIG_INFO")
  [ -n "$PROTON" ] || die "cannot read a Proton path from $CONFIG_INFO"
  [ -x "$PROTON/proton" ] || die "no Proton at $PROTON; run the game in Steam and try again"
fi

# Derive the Steam Linux Runtime that Proton requires.
if [ -n "${WW_SLR:-}" ]; then
  SLR="$WW_SLR"
  [ -x "$SLR/_v2-entry-point" ] || die "no Steam Linux Runtime at $SLR; check WW_SLR and try again"
else
  TOOL_MANIFEST="$PROTON/toolmanifest.vdf"
  [ -f "$TOOL_MANIFEST" ] || die "no toolmanifest.vdf at $TOOL_MANIFEST"
  SLR_APP_ID=$(sed -n 's/.*"require_tool_appid"[[:space:]]*"\([0-9]*\)".*/\1/p' "$TOOL_MANIFEST")
  [ -n "$SLR_APP_ID" ] || die "cannot read a required runtime from $TOOL_MANIFEST"
  SLR_MANIFEST="$STEAM_DIR/steamapps/appmanifest_$SLR_APP_ID.acf"
  [ -f "$SLR_MANIFEST" ] || die "no manifest for the Steam Linux Runtime that Proton requires at $SLR_MANIFEST"
  SLR_NAME=$(sed -n 's/.*"installdir"[[:space:]]*"\([^"]*\)".*/\1/p' "$SLR_MANIFEST")
  [ -n "$SLR_NAME" ] || die "cannot read an install directory from $SLR_MANIFEST"
  SLR="$STEAM_DIR/steamapps/common/$SLR_NAME"
  [ -x "$SLR/_v2-entry-point" ] || die "no Steam Linux Runtime at $SLR"
fi

# Derive the client that runs commands inside the game's container.
LAUNCH_CLIENT="$SLR/pressure-vessel/bin/steam-runtime-launch-client"
[ -x "$LAUNCH_CLIENT" ] || die "no steam-runtime-launch-client at $LAUNCH_CLIENT"

# Derive the output file paths.
OUT_JMAP="$here/../Content/DynamicClasses/Whiskerwood-$VERSION.jmap.gz"
OUT_USMAP="$here/Whiskerwood-$VERSION.usmap"
OUT_HEADERS="$here/diff.hpp"
OUT_INDEX="$here/DataTableIndex.json"
OUT_SNAPSHOT="$here/AssetSnapshot.txt"
OUT_AR="$here/../AssetRegistry.bin"

echo "game version : $VERSION"
echo "steam        : $STEAM_DIR"
echo "proton       : $PROTON"
echo "runtime      : $SLR"

# Derive the path of UE4SS's DLL.
UE4SS_DLL="$GAME_DIR/Whiskerwood/Binaries/Win64/dwmapi.dll"

# Record what needs undoing on exit.
UE4SS_DISABLED=""
GAME_PID=""

# Close the game, and restore UE4SS if it was disabled.
cleanup() {
  [ -n "$GAME_PID" ] && kill "$GAME_PID" 2>/dev/null || true
  pkill -f "$GAME_EXE_NAME" 2>/dev/null || true
  pkill -f "$GAME_DIR/Whiskerwood.exe" 2>/dev/null || true
  [ -n "$UE4SS_DISABLED" ] && mv -f "$UE4SS_DLL.bak" "$UE4SS_DLL" || true
}
trap cleanup EXIT

# Disable UE4SS for the dump.
if [ -f "$UE4SS_DLL" ]; then
  echo "disabling UE4SS for the dump"
  mv -f "$UE4SS_DLL" "$UE4SS_DLL.bak"
  UE4SS_DISABLED=1
fi

# Delete the previous version's dumps.
rm -f "$here"/../Content/DynamicClasses/Whiskerwood*.jmap.gz "$here"/Whiskerwood*.usmap

# Start the game in its container, as Steam would, with the container set to accept commands.
echo "launching the game..."
env \
  SteamAppId="$APP_ID" SteamGameId="$APP_ID" STEAM_COMPAT_APP_ID="$APP_ID" \
  STEAM_COMPAT_CLIENT_INSTALL_PATH="$STEAM_DIR" \
  STEAM_COMPAT_DATA_PATH="$COMPAT_DATA" \
  STEAM_COMPAT_INSTALL_PATH="$GAME_DIR" \
  STEAM_COMPAT_LIBRARY_PATHS="$STEAM_DIR/steamapps" \
  STEAM_COMPAT_MOUNTS="$GAME_DIR" \
  STEAM_COMPAT_LAUNCHER_SERVICE=container-runtime \
  "$SLR/_v2-entry-point" --verb=waitforexitandrun -- \
    "$PROTON/proton" waitforexitandrun "$GAME_DIR/Whiskerwood.exe" \
  >/dev/null 2>&1 &
GAME_PID=$!

# Wait for the container to accept commands.
BUS="com.steampowered.App$APP_ID"
printf 'waiting for the game container'
ready=""
for _ in $(seq 1 120); do
  if "$LAUNCH_CLIENT" --list 2>/dev/null | grep -qx -- "--bus-name=$BUS"; then ready=1; break; fi
  kill -0 "$GAME_PID" 2>/dev/null || die "the game exited before its container came up"
  printf .; sleep 2
done
echo
[ -n "$ready" ] || die "the game container did not come up"

# Run a command inside the game's container, with the game's wine and prefix.
inject() {
  # Make the export tools ignore regional settings.
  local dotnet_env=(DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1)

  "$LAUNCH_CLIENT" --bus-name="$BUS" -- env \
    WINEPREFIX="$WINEPREFIX_DIR" PATH="$PROTON/files/bin:/usr/bin:/bin" \
    WINEFSYNC=1 WINELOADERNOEXEC=1 WINEDEBUG=-all "${dotnet_env[@]}" "$@"
}

# Wait for the game's process and read its Windows pid.
printf 'waiting for %s' "$GAME_EXE_NAME"
decpid=""
for _ in $(seq 1 120); do
  hexpid=$(inject wine winedbg --command "info proc" 2>/dev/null | tr -d '\r' \
           | awk -v n="$GAME_EXE_NAME" '$0 ~ n { sub(/^=/,"",$1); print $1; exit }')
  if [ -n "$hexpid" ]; then decpid=$((16#$hexpid)); break; fi
  kill -0 "$GAME_PID" 2>/dev/null || die "the game exited before it opened"
  printf .; sleep 2
done
echo
[ -n "$decpid" ] || die "never saw $GAME_EXE_NAME in the prefix"

# Wait for the game to load.
sleep 15

# Dump the running game's classes to the jmap.
echo "dumping jmap from pid $decpid (0x$hexpid)..."
inject wine "$(winpath "$JMAP_DUMPER")" --pid "$decpid" "$(winpath "$OUT_JMAP")"
[ -s "$OUT_JMAP" ] || die "jmap dump produced nothing"

# Convert the jmap to the usmap and the headers.
echo "deriving usmap..."
inject wine "$(winpath "$JMAP_DUMPER")" --jmap "$(winpath "$OUT_JMAP")" "$(winpath "$OUT_USMAP")"
echo "deriving headers..."
inject wine "$(winpath "$JMAP_DUMPER")" --jmap "$(winpath "$OUT_JMAP")" --no-offsets "$(winpath "$OUT_HEADERS")"

# Export the data table index from the game's paks.
echo "exporting the data-table index..."
inject wine "$(winpath "$TABLEGRAPH")" --pak-dir "$(winpath "$PAKS_DIR")" --mappings "$(winpath "$OUT_USMAP")" \
  --version "$ENGINE_VERSION" --export "$(winpath "$OUT_INDEX")"

# Export the asset snapshot and the asset registry from the game's paks.
echo "exporting the asset snapshot..."
inject wine "$(winpath "$COOKEDEXPORT")" -p "$(winpath "$PAKS_DIR")" -m "$(winpath "$OUT_USMAP")" \
  -dra -ipp "Engine/" -ro "$(winpath "$OUT_SNAPSHOT")" -v "$ENGINE_VERSION"
echo "exporting the asset registry..."
inject wine "$(winpath "$COOKEDEXPORT")" -p "$(winpath "$PAKS_DIR")" -erb -arbo "$(winpath "$OUT_AR")" -v "$ENGINE_VERSION"

echo "done: regenerated the modkit dumps for $VERSION"
