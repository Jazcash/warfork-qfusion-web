#!/bin/bash
# Stage a runnable browser build into build-web/www (next to web/ in this checkout)
#
# Usage: web/stage.sh [--no-bundles] [map ...] [-- demo.wfdz22 ...]
#   e.g. web/stage.sh return -- /mnt/c/.../ca_..._return_....wfdz22
#
# --no-bundles skips the asset bundles, for a server whose bundles are built on their own
# (web/bundles.py ... all, see web/deploy.sh).
#
# The page preloads only the boot data (warfork-data.data: engine modules, shaders, fonts, HUD,
# configs, and any demos given). Game data comes as on-demand bundles in www/assets
# (web/bundles.py): one shared gameplay bundle plus one set per map listed here.
set -e
source "$HOME/emsdk/emsdk_env.sh" >/dev/null 2>&1
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=$ROOT/build-web/warfork-qfusion
OUT=$ROOT/build-web/www
DATA=$ROOT/build-web/data-root
A=$ROOT/assets

MAPS=(); DEMOS=(); seen_sep=0; BUNDLES=1
for arg in "$@"; do
  if [ $seen_sep = 0 ] && [ "$arg" = "--no-bundles" ]; then BUNDLES=0; continue; fi
  if [ "$arg" = "--" ]; then seen_sep=1; continue; fi
  if [ $seen_sep = 1 ]; then DEMOS+=("$arg"); else MAPS+=("$arg"); fi
done

rm -rf "$DATA" && mkdir -p "$DATA/basewf" "$DATA/libs" "$OUT"

# engine side modules: renderer/fonts/sound in /libs, client game in /basewf (loaded like a game lib).
# The ui module is built but not shipped: the browser client runs without menus.
cp -L $BIN/libs/libref_gl_wasm32.so $BIN/libs/libftlib_wasm32.so $BIN/libs/libsnd_openal_wasm32.so "$DATA/libs/"
cp $BIN/basewf/libcgame_wasm32.so "$DATA/basewf/"

# boot data: shaders, scripts, fonts, 2D graphics, HUD, configs
for d in glsl scripts fonts gfx textures progs video; do
  cp -r "$A/data0_21pure/$d" "$DATA/basewf/"
done
for d in huds l10n; do
  cp -r "$A/data0_21/$d" "$DATA/basewf/"
done
cp -r "$A/configs" "$A/profiles" "$DATA/basewf/"
cp "$A"/*.cfg "$DATA/basewf/"
cp "$ROOT/web/autoexec.cfg" "$DATA/basewf/"   # browser defaults (team colours, quality)

# the renderer tries .ktx first; drop ETC-compressed .ktx copies of images that also exist as
# .png/.tga/.jpg (desktop WebGL can't use ETC, so they would be decoded in software)
find "$DATA" -name '*.ktx' | while read -r k; do
  s=${k%.ktx}
  if [ -f "$s.png" ] || [ -f "$s.tga" ] || [ -f "$s.jpg" ]; then rm "$k"; fi
done

if [ ${#DEMOS[@]} -gt 0 ]; then
  mkdir -p "$DATA/basewf/demos"
  for d in "${DEMOS[@]}"; do cp "$d" "$DATA/basewf/demos/"; done
fi

python3 "$EMSDK/upstream/emscripten/tools/file_packager.py" "$OUT/warfork-data.data" \
  --preload "$DATA@/" --use-preload-plugins --js-output="$OUT/warfork-data.js" 2>&1 | grep -v "^Remember\|FORCE_FILESYSTEM" || true

# on-demand game data. Maps can use textures that only ship in another map's pk3; bundles.py
# takes those from the pk3s in $WF_EXTRA_PK3_DIRS (':'-separated), by default the local
# Warfork install's downloads folder
: "${WF_EXTRA_PK3_DIRS:=/mnt/c/Users/jaspe/Documents/My Games/Warfork 2.1/downloads/basewf}"
export WF_EXTRA_PK3_DIRS
if [ $BUNDLES = 1 ]; then
  python3 "$ROOT/web/bundles.py" "$OUT" "${MAPS[@]}"
fi

cp "$BIN/warfork.js" "$BIN/warfork.wasm" "$OUT/"
cp "$ROOT/web/index.html" "$ROOT/web/assets.js" "$ROOT/web/site.js" "$OUT/"
du -sh "$OUT"/* "$OUT"/assets/* 2>/dev/null || true
