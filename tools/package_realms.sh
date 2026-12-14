#!/bin/sh
# Builds the shareable Ember Realms zip from a Windows cross-build:
#   cmake --build build-win --target Realms RealmsServer RealmsBots
#   sh tools/package_realms.sh        -> dist/EmberRealms-M4.zip
set -e
cd "$(dirname "$0")/.."
NAME=EmberRealms-M4
BUILD=${1:-build-win}
OUT=dist/EmberRealms
DEPS=$BUILD/_deps
rm -rf "$OUT" "dist/$NAME.zip"
mkdir -p "$OUT/licenses"
for exe in Realms RealmsServer RealmsBots; do
    x86_64-w64-mingw32-strip -o "$OUT/$exe.exe" "$BUILD/games/realms/$exe.exe"
done
cp games/realms/dist/README.txt games/realms/dist/CREDITS.txt "$OUT/"
L="$OUT/licenses"
cp games/realms/assets/KAYKIT_LICENSE.txt "$L/KayKit-CC0.txt"
cp games/realms/assets/fonts/OFL.txt "$L/Nunito-OFL.txt"
cp games/realms/assets/fonts/LICENSE-luckiest.txt "$L/LuckiestGuy-Apache-2.0.txt"
cp "$DEPS/enet-src/LICENSE" "$L/ENet.txt"
cp "$DEPS/sdl2-src/LICENSE.txt" "$L/SDL2.txt"
cp "$DEPS/glm-src/copying.txt" "$L/GLM.txt"
cp "$DEPS/cgltf-src/LICENSE" "$L/cgltf.txt"
cp "$DEPS/entt-src/LICENSE" "$L/EnTT.txt"
cp "$DEPS/joltphysics-src/LICENSE" "$L/JoltPhysics.txt"
cp "$DEPS/miniaudio-src/LICENSE" "$L/miniaudio.txt"
cp "$DEPS/sol2-src/LICENSE.txt" "$L/sol2.txt"
cp "$DEPS/json-src/LICENSE.MIT" "$L/nlohmann-json.txt"
cp "$DEPS/imgui-src/LICENSE.txt" "$L/DearImGui.txt"
cp "$DEPS/stb-src/LICENSE" "$L/stb.txt"
sed -n '/^\* Copyright (C) 1994/,/^\*\*\*\*/p' "$DEPS/lua-src/lua.h" > "$L/Lua.txt"
for f in "$OUT"/*.txt "$L"/*.txt; do sed -i 's/\r*$/\r/' "$f"; done
(cd dist && zip -qr "$NAME.zip" EmberRealms)
ls -la "dist/$NAME.zip"
