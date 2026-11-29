#!/bin/sh
# Atari GameStation Go launcher for Yamagi Quake II (software renderer only).
# Install the package as /sdcard/bin/quake2 and put pak0.pak in baseq2/.

APP_DIR=$(cd "$(dirname "$0")" && pwd)
cd "$APP_DIR" || exit 1

if [ ! -x ./quake2 ] || [ ! -d ./lib ]; then
    echo "run-quake2: missing quake2 executable or lib/ directory in $APP_DIR" >&2
    exit 1
fi

LD_LIBRARY_PATH="$APP_DIR/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export LD_LIBRARY_PATH

# Config and savegames live in $HOME/.yq2; keep them next to the game if HOME
# is unset or not writable.
if [ -z "$HOME" ] || [ ! -w "$HOME" ]; then
    HOME="$APP_DIR/home"
    mkdir -p "$HOME"
    export HOME
fi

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

# Software renderer, custom render size (SDL scales it to the screen).
WIDTH=${Q2_GSG_WIDTH:-640}
HEIGHT=${Q2_GSG_HEIGHT:-480}
FULLSCREEN=${Q2_GSG_FULLSCREEN:-1}
[ -n "$Q2_GSG_RENDER_DRIVER" ] && SDL_RENDER_DRIVER=$Q2_GSG_RENDER_DRIVER && export SDL_RENDER_DRIVER

exec ./quake2 -datadir "$APP_DIR" \
    +set vid_renderer soft \
    +set r_mode -1 \
    +set r_customwidth "$WIDTH" \
    +set r_customheight "$HEIGHT" \
    +set vid_fullscreen "$FULLSCREEN" \
    "$@"
