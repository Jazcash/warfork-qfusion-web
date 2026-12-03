#!/bin/bash
# Builds the browser client (emscripten) into build-web/ next to web/ in this checkout.
#
# Usage: web/build.sh [configure]
#   configure  rerun CMake first (it also runs on the first build)
# JOBS=n sets the parallel compile jobs (default 2: the build shares the machine with the game
# server, and runs at the lowest CPU priority).
#
# Needs emsdk in ~/emsdk, and CMake and Ninja on PATH or in ~/tools.
ROOT=$(cd "$(dirname "$0")/.." && pwd)
B=$ROOT/build-web
export PATH="$HOME/tools/bin:$HOME/tools/cmake/bin:$PATH"
source "$HOME/emsdk/emsdk_env.sh" >/dev/null 2>&1 || { echo "emsdk not found in ~/emsdk" >&2; exit 1; }

mkdir -p "$B"
if [ "$1" = "configure" ] || [ ! -f "$B/build.ninja" ]; then
  emcmake cmake -S "$ROOT/source" -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release > "$B/configure.log" 2>&1 \
    || { tail -30 "$B/configure.log"; exit 1; }
fi
[ "$1" = "configure" ] && exit 0

nice -n 19 cmake --build "$B" -j "${JOBS:-2}" > "$B/last.log" 2>&1
rc=$?
if [ $rc != 0 ]; then
  # the distinct errors, most frequent first
  grep -E "error:|undefined symbol" "$B/last.log" | sed -E "s#$ROOT/source/##" | sort | uniq -c | sort -rn | head -40
  echo "build failed (full log: $B/last.log)"
fi
exit $rc
