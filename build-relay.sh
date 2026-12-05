#!/bin/sh
# Builds the TV relay behind jazcash.com/jca/live-test (wftv_server) natively, into build/.
# This tree is Warfork 2.15 (commit 82128e31, the live server's build), so the relay speaks the
# server's protocol. Changes from stock: tv_server/tv_relay.h (no minimum delay) and qcommon/snap_write.c
# (multiview viewers also get the relay's own game commands, so viewer chat shows up, 2026-12-05).
# The 2.15 CMake setup wants desktop libraries the relay never uses, so this compiles the relay's
# own file list (source/tv_server/CMakeLists.txt) directly. curl is loaded at runtime (LIBCURL_RUNTIME).
set -e
cd "$(dirname "$0")"
S=source
OUT=build/relay
mkdir -p "$OUT"
DEFS='-DAPPLICATION_VERSION_HEADER=\"version.h\" -DPUBLIC_BUILD -DLIBCURL_RUNTIME -DOGGLIB_RUNTIME -DVORBISLIB_RUNTIME
 -DFREETYPELIB_RUNTIME -D_LARGEFILE64_SOURCE -D_LARGEFILE_SOURCE -DDEDICATED_ONLY -DTV_SERVER_ONLY -DTV_MODULE_HARD_LINKED -DNDEBUG'
INCS="-I third-party/miniz -I libsrcs/src/libcurl/include"
FLAGS="-pipe -O2 -fno-strict-aliasing -ffast-math -funroll-loops -msse2 -fvisibility=hidden -w"
CSRC="$(for f in asyncstream autoupdate cm_main cm_q3bsp cm_trace compression bsp patch common files cmd mem net net_chan msg \
	cvar dynvar l10n library svnrev snap_demos snap_read snap_write wswcurl threads steam; do echo $S/qcommon/$f.c; done)
	$S/tv_server/*.c $S/tv_server/tv_module/*.c $S/null/cl_null.c $S/null/ascript_null.c $S/null/mm_null.c
	$S/gameshared/q_*.c $S/qalgo/*.c third-party/miniz/miniz.c
	$S/unix/unix_fs.c $S/unix/unix_net.c $S/unix/unix_sys.c $S/unix/unix_console.c $S/unix/unix_time.c
	$S/unix/unix_lib.c $S/unix/unix_threads.c $S/null/sys_vfs_null.c"
CXXSRC="$S/steamshim/src/*.cpp $S/steamshim/src/parent/*.cpp"
objs=""
pids=""
for f in $CSRC $CXXSRC; do
	[ -f "$f" ] || continue # the CMake list globs, so it names a few files 2.15 lacks
	o="$OUT/$(echo "$f" | tr / _ | sed 's/\.[a-z]*$/.o/')"
	objs="$objs $o"
	case "$f" in
		*.cpp) set -- g++ -std=c++11 '-DSTEAM_BLOB_LAUNCH_NAME=\"wf_steam.x86_64\"' ;;
		*) set -- gcc -std=gnu99 -D_POSIX_C_SOURCE=200112L -D_XOPEN_SOURCE=500 ;;
	esac
	if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || [ $S/tv_server/tv_relay.h -nt "$o" ]; then
		eval nice "$@" $FLAGS $DEFS $INCS -c "$f" -o "$o" &
		pids="$pids $!"
		[ "$(echo $pids | wc -w)" -ge 4 ] && { for p in $pids; do wait $p; done; pids=""; }
	fi
done
for p in $pids; do wait $p; done
for o in $objs; do [ -f "$o" ] || { echo "failed: $o"; exit 1; }; done
g++ -s -o build/wftv_server.x86_64 $objs -lpthread -ldl -lm
ls -l build/wftv_server.x86_64
