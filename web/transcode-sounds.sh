#!/bin/bash
# Transcode the game's .wav sounds to Ogg Vorbis for the browser build (about 10x smaller).
# The client looks for <name>.wav first and then <name>.ogg, so the browser pack ships only
# the .ogg copies. Results are cached; only new or changed files are re-encoded.
#
# Usage: web/transcode-sounds.sh <sounds dir> ...   (relative to assets/)
# Output: build-web/sound-cache/<same relative path>.ogg
#
# Uses ffmpeg (WSL's, or Windows' through interop).
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)    # the folder holding web/, assets/ and build-web/
A=$ROOT/assets
CACHE=$ROOT/build-web/sound-cache
FFMPEG=$(command -v ffmpeg || echo "/mnt/c/Program Files/ffmpeg/bin/ffmpeg.exe")

encode() {
  local src=$1 dst=$2 in out
  mkdir -p "$(dirname "$dst")"
  if [[ "$FFMPEG" == *.exe ]]; then in=$(wslpath -w "$src"); out=$(wslpath -w "$dst.tmp"); else in=$src; out=$dst.tmp; fi
  # quality 3 (~112 kbps stereo, less for mono) keeps the source channel count and rate
  "$FFMPEG" -nostdin -loglevel error -y -i "$in" -c:a libvorbis -q:a 3 -f ogg "$out" && mv "$dst.tmp" "$dst"
}
export -f encode
export FFMPEG

for dir in "$@"; do
  root=${dir%%/sounds*}           # e.g. data0_000_21pure
  find "$A/$dir" -name '*.wav' | while read -r src; do
    rel=${src#$A/$root/}           # sounds/....wav
    dst=$CACHE/${rel%.wav}.ogg
    if [ ! -f "$dst" ] || [ "$src" -nt "$dst" ]; then printf '%s\0%s\0' "$src" "$dst"; fi
  done
done | xargs -0 -r -n2 -P"$(nproc)" bash -c 'encode "$0" "$1"'
du -sh "$CACHE"
