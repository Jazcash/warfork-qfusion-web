#!/bin/sh
# Builds the browser client and puts it live: web/build.sh, then web/stage.sh --no-bundles,
# then web/install.sh. Run it on the web server from this checkout.
#
# Usage: web/deploy.sh
#
# The asset bundles (maps, models, sounds) are built separately, after adding or changing maps
# or the jca pk3s:
#   nice python3 web/bundles.py /var/www/jca-webclient --pk3-dir ~/warfork/server/basewf \
#     --always "jca_*.pk3" all
set -e
WEB=$(cd "$(dirname "$0")" && pwd)
"$WEB/build.sh"
"$WEB/stage.sh" --no-bundles
"$WEB/install.sh"
