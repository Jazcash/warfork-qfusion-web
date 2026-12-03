#!/bin/sh
# Installs a staged browser build (web/stage.sh output) into the folder the web server serves,
# without ever serving a half-written file. A page that loads mid-install could otherwise cache
# a truncated warfork-data.data or .wasm and stay stuck on "Loading the game..." until it reloads.
#
# Usage: web/install.sh [staged www dir] [served dir]
# Defaults: build-web/www in this checkout, /var/www/jca-webclient.
#
# Each file and its gzip copy (the web server serves those precompressed) is written to a
# staging folder inside the served one, then moved into place with a rename, which replaces it
# in one step. Data and code go in first and index.html last, so a page never gets a loader
# newer than its files. site.js (this server's settings) and assets/ (the asset bundles,
# web/bundles.py) are left alone.
set -e

ROOT=$(cd "$(dirname "$0")/.." && pwd)
WWW=${1:-$ROOT/build-web/www}
DEST=${2:-/var/www/jca-webclient}
FILES="warfork-data.data warfork-data.js warfork.wasm warfork.js assets.js index.html"
INC=$DEST/.incoming   # inside it, so the moves are renames on one filesystem

for f in $FILES; do
  [ -f "$WWW/$f" ] || { echo "missing $WWW/$f" >&2; exit 1; }
done

rm -rf "$INC"
mkdir -p "$INC"
for f in $FILES; do
  cp "$WWW/$f" "$INC/$f"
  nice gzip -9c "$INC/$f" > "$INC/$f.gz"
done
for f in $FILES; do
  mv -f "$INC/$f.gz" "$DEST/$f.gz"
  mv -f "$INC/$f" "$DEST/$f"
done
rmdir "$INC"
echo "installed into $DEST"
