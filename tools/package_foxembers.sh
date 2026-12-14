#!/bin/sh
# Builds the shareable Fox & Embers zip from a Windows cross-build.
#
#   cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-win --target FoxEmbers
#   sh tools/package_foxembers.sh            -> dist/FoxEmbers-1.0.zip
#
# The zip holds FoxEmbers.exe (every asset is inside it), README.txt, CREDITS.txt and the
# licence texts of the fonts and libraries in the game.
set -e
cd "$(dirname "$0")/.."
VERSION=1.0
BUILD=${1:-build-win}
OUT=dist/FoxEmbers
DEPS=$BUILD/_deps

rm -rf "$OUT" "dist/FoxEmbers-$VERSION.zip"
mkdir -p "$OUT/licenses"
x86_64-w64-mingw32-strip -o "$OUT/FoxEmbers.exe" "$BUILD/games/foxembers/FoxEmbers.exe"
cp games/foxembers/dist/README.txt games/foxembers/dist/CREDITS.txt "$OUT/"

L="$OUT/licenses"
cp games/foxembers/assets/fonts/OFL.txt "$L/Nunito-OFL.txt"
cp games/foxembers/assets/fonts/LICENSE-luckiest.txt "$L/LuckiestGuy-Apache-2.0.txt"
cp "$DEPS/sdl2-src/LICENSE.txt" "$L/SDL2.txt"
cp "$DEPS/glm-src/copying.txt" "$L/GLM.txt"
cp "$DEPS/cgltf-src/LICENSE" "$L/cgltf.txt"
cp "$DEPS/entt-src/LICENSE" "$L/EnTT.txt"
cp "$DEPS/joltphysics-src/LICENSE" "$L/JoltPhysics.txt"
cp "$DEPS/miniaudio-src/LICENSE" "$L/miniaudio.txt"
cp "$DEPS/sol2-src/LICENSE.txt" "$L/sol2.txt"
cp "$DEPS/json-src/LICENSE.MIT" "$L/nlohmann-json.txt"
cp "$DEPS/imgui-src/LICENSE.txt" "$L/DearImGui.txt"
cp "$DEPS/imguizmo-src/LICENSE" "$L/ImGuizmo.txt"
cp "$DEPS/stb-src/LICENSE" "$L/stb.txt"
# Lua keeps its MIT notice at the end of lua.h
sed -n '/^\* Copyright (C) 1994/,/^\*\*\*\*/p' "$DEPS/lua-src/lua.h" > "$L/Lua.txt"
cat > "$L/models.txt" <<'EOF'
Fox: model CC0 1.0 (PixelMannen); rig and animation CC BY 4.0 (tomkranis); glTF conversion CC BY 4.0 (@AsoboStudio, @scurest)
Cesium Man: CC BY 4.0 (Cesium GS, Inc.; the Cesium logo is a trademark)
Both from https://github.com/KhronosGroup/glTF-Sample-Assets
CC BY 4.0: https://creativecommons.org/licenses/by/4.0/legalcode
EOF

# Windows-friendly line endings for the text files
for f in "$OUT"/*.txt "$L"/*.txt; do sed -i 's/\r*$/\r/' "$f"; done

(cd dist && zip -qr "FoxEmbers-$VERSION.zip" FoxEmbers)
ls -la "dist/FoxEmbers-$VERSION.zip"
unzip -l "dist/FoxEmbers-$VERSION.zip"
