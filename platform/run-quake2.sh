#!/bin/sh
# Atari GameStation Go launcher for Yamagi Quake II (software renderer only).
#
# Usage: run-quake2.sh [-j /sdcard/Games/Quake/GAMEDATAQuake2/baseq2] [quake2 args...]
#
# -j (also -j=DIR / -jDIR) names the game-data directory, either the baseq2
# folder itself or its parent. The game then reads pak0.pak etc. from it and
# keeps its config, savegames, screenshots and console history in
# <parent of baseq2>/yq2/ so nothing is written to $HOME (/root/.yq2).
# Without -j the package folder is used for both.
# game.so is loaded from <package>/baseq2/ (the executable's own directory).

APP_DIR=$(cd "$(dirname "$0")" && pwd)
cd "$APP_DIR" || exit 1

if [ ! -x ./quake2 ] || [ ! -d ./lib ]; then
    echo "run-quake2: missing quake2 executable or lib/ directory in $APP_DIR" >&2
    exit 1
fi

# Extract -j and the launcher's own debug options; pass everything else
# through unchanged.
game_dir=
expect_dir=0
debug=0
# Debug log is enabled by an empty file named gsg-debug next to the executable.
if [ -e "$APP_DIR/gsg-debug" ]; then
    debug=1
fi
count=$#
while [ "$count" -gt 0 ]; do
    argument=$1
    shift
    count=$((count - 1))
    if [ "$expect_dir" -eq 1 ]; then
        game_dir=$argument
        expect_dir=0
        continue
    fi
    case $argument in
        -j) expect_dir=1 ;;
        -j=*) game_dir=${argument#-j=} ;;
        -j?*) game_dir=${argument#-j} ;;
        *) set -- "$@" "$argument" ;;
    esac
done

# The launcher may run from /mnt/sdcard even when a /sdcard path is supplied.
case $game_dir in
    /sdcard/*)
        if [ -d "/mnt$game_dir" ]; then
            game_dir=/mnt$game_dir
        fi
        ;;
esac

data_root=$APP_DIR
if [ -n "$game_dir" ]; then
    while [ "${game_dir%/}" != "$game_dir" ] && [ "$game_dir" != "/" ]; do
        game_dir=${game_dir%/}
    done
    if [ ! -d "$game_dir" ]; then
        echo "run-quake2: game data directory not found: $game_dir" >&2
        exit 66
    fi
    if [ "${game_dir##*/}" = "baseq2" ]; then
        data_root=${game_dir%/*}
        [ -n "$data_root" ] || data_root=/
    elif [ -d "$game_dir/baseq2" ]; then
        data_root=$game_dir
    else
        echo "run-quake2: $game_dir is not a baseq2 folder and has no baseq2/ inside" >&2
        exit 66
    fi
fi

if [ ! -f "$APP_DIR/baseq2/game.so" ] && [ ! -f "$data_root/baseq2/game.so" ]; then
    echo "run-quake2: baseq2/game.so not found; copy the package's baseq2/ folder next to quake2 ($APP_DIR/baseq2/game.so)" >&2
    exit 66
fi

LD_LIBRARY_PATH="$APP_DIR/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export LD_LIBRARY_PATH

# Yamagi stores user files in $HOME/<-cfgdir>/. Point HOME at the game data so
# they land in <data_root>/yq2/ and /root/.yq2 is never created.
HOME=$data_root
export HOME
unset XDG_DATA_HOME

if [ -z "$SDL_GAMECONTROLLERCONFIG" ] && [ -f gamecontrollerdb.txt ]; then
    SDL_GAMECONTROLLERCONFIG=$(sed -e 's/\r$//' -e '/^[[:space:]]*#/d' -e '/^[[:space:]]*$/d' gamecontrollerdb.txt)
    export SDL_GAMECONTROLLERCONFIG
fi

# Route video/audio to HDMI when a display is connected.
for status in /sys/class/drm/card*-HDMI-* /sys/class/drm/card*-DP-* \
              /sys/class/drm/card*-DisplayPort-* /sys/class/drm/card*-DVI-* \
              /sys/class/drm/card*-VGA-*; do
    [ -f "$status/status" ] || continue
    if [ "$(cat "$status/status" 2>/dev/null)" = "connected" ]; then
        for state in off on detect; do
            echo "$state" > "$status/status" 2>/dev/null
        done
        AUDIODEV=hdmi
        ALSA_CARD=0
        ALSA_DEVICE=1
        export AUDIODEV ALSA_CARD ALSA_DEVICE
        [ -f /sdcard/asound.state ] && alsactl restore -f /sdcard/asound.state 2>/dev/null
        break
    fi
done

# Software renderer. The video defaults (16:9 render size, fullscreen) are
# only passed on the first run, or when Q2_GSG_WIDTH/HEIGHT/FULLSCREEN are set;
# otherwise the saved config (video menu, "Native fullscreen") is kept, because
# +set arguments override it on every start.
video_args="+set vid_renderer soft"
saved_config=0
for cfg in "$data_root"/yq2/*/config.cfg; do
    [ -f "$cfg" ] && saved_config=1
done
if [ "$saved_config" -eq 0 ] || [ -n "$Q2_GSG_WIDTH$Q2_GSG_HEIGHT$Q2_GSG_FULLSCREEN" ]; then
    FULLSCREEN=${Q2_GSG_FULLSCREEN:-2}
    if [ -n "$Q2_GSG_WIDTH$Q2_GSG_HEIGHT" ]; then
        WIDTH=${Q2_GSG_WIDTH:-960}
        HEIGHT=${Q2_GSG_HEIGHT:-720}
        mode_args="+set r_mode -1 +set r_customwidth $WIDTH +set r_customheight $HEIGHT"
    else
        mode_args="+set r_mode 7"
    fi
    video_args="$video_args $mode_args +set vid_fullscreen $FULLSCREEN"
fi
[ -n "$Q2_GSG_RENDER_DRIVER" ] && SDL_RENDER_DRIVER=$Q2_GSG_RENDER_DRIVER && export SDL_RENDER_DRIVER

if [ "$debug" -eq 1 ]; then
    debug_log=$APP_DIR/gsg-debug.log
    if ! (: > "$debug_log") 2>/dev/null; then
        echo "run-quake2: cannot write debug log $debug_log" >&2
        exit 73
    fi

    # Unbuffered stdout/stderr in the game, library loads into a separate
    # file ($debug_log.ld.<pid>). Verbose SDL logging slows the game down a
    # lot, so it is only enabled when the gsg-debug file contains "verbose".
    Q2_GSG_DEBUG=1
    if grep -q verbose "$APP_DIR/gsg-debug" 2>/dev/null; then
        SDL_LOGGING='*=verbose'
        export SDL_LOGGING
    fi
    export Q2_GSG_DEBUG

    {
        echo "GSGDBG launcher: date=$(date 2>/dev/null)"
        echo "GSGDBG launcher: package=$APP_DIR"
        echo "GSGDBG launcher: game_dir=$game_dir data_root=$data_root"
        echo "GSGDBG launcher: HOME=$HOME LD_LIBRARY_PATH=$LD_LIBRARY_PATH"
        echo "GSGDBG launcher: AUDIODEV=${AUDIODEV:-} Q2_GSG_NO_DIRECT_DRM=${Q2_GSG_NO_DIRECT_DRM:-} Q2_GSG_STRETCH=${Q2_GSG_STRETCH:-}"
        echo "GSGDBG launcher: video_args=$video_args saved_config=$saved_config"
        echo "GSGDBG launcher: argc=$# args=$*"
        for status in /sys/class/drm/card*-*; do
            [ -f "$status/status" ] || continue
            echo "GSGDBG drm: $status $(cat "$status/status" 2>/dev/null) modes=$(tr '\n' ' ' < "$status/modes" 2>/dev/null)"
        done
        ls -l /dev/dri 2>&1 | sed 's/^/GSGDBG dri: /'
        cksum ./quake2 ./ref_soft.so baseq2/game.so 2>&1 | sed 's/^/GSGDBG cksum: /'
        echo "GSGDBG launcher: starting quake2"
    } >> "$debug_log" 2>&1
    echo "run-quake2: debug log: $debug_log" >&2

    LD_DEBUG=libs LD_DEBUG_OUTPUT=$debug_log.ld ./quake2 -datadir "$data_root" -cfgdir yq2 \
        $video_args \
        "$@" >> "$debug_log" 2>&1
    status=$?
    echo "GSGDBG launcher: quake2 exited with status=$status" >> "$debug_log"
    # Kernel messages (DRM/Mali faults) from around the crash, if readable.
    { echo "GSGDBG dmesg tail:"; dmesg 2>/dev/null | tail -n 40; } >> "$debug_log" 2>&1
    sync
    exit "$status"
fi

exec ./quake2 -datadir "$data_root" -cfgdir yq2 \
    $video_args \
    "$@"
