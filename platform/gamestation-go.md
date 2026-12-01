# Yamagi Quake II on the Atari GameStation Go (software renderer)

Software-renderer-only build of Yamagi Quake II for the Atari GameStation Go
(ARMv7-A hard-float NEON, Debian Stretch / glibc <= 2.26, SDL 2.28.5 KMSDRM).
The device has no GLES3, so `gl1`, `gl3` and GLES renderers are **not built**
and the package links no libGL/libGLES/libEGL.

## Build

From WSL Ubuntu, with the same SDK and GCC 6.3 toolchain wrappers used by the
other AGSG ports:

```sh
platform/gamestation-go-build.sh
```

Defaults (override with `SDK`, `TOOLS`, `CROSS`, `OUTPUT_DIR`, `JOBS`):

- `SDK=/mnt/d/Development/SDKs/gamestation-go-dice-stretch-armhf`
- `TOOLS=/mnt/d/Development/AGSG/eduke32/obj/gamestation-go-tools`

The script runs the plain Makefile with `YQ2_ARCH=arm`,
`ARM_MARCH="-march=armv7-a -mfpu=neon -mfloat-abi=hard"`, `WITH_SDL3=no`
(SDL2), `WITH_CURL=no`, `WITH_EXECINFO=no`, `WITH_RPATH=no`, `WITH_OPENAL=no`
(SDL sound backend) and `WITH_XDG=no`, building only `client server game
ref_soft`. `-DYQ2_ALLOW_ROOT` disables the "don't run as root" refusal, since
the device runs launchers as root.

It then strips and stages the package and validates every ELF: 32-bit ARM
EABI5 hard-float, no GL/GLES/EGL `DT_NEEDED`, highest `GLIBC_` symbol version
<= 2.26. Unstripped binaries remain in `release/`.

Remember to `rm -rf build release` after editing the Makefile; the script only
detects changes to the SDK, compiler and flags.

## Package layout

`package/gamestation-go/` (not tracked by git):

```
quake2                 client
q2ded                  dedicated server
ref_soft.so            software renderer
baseq2/game.so         game module
lib/libSDL2-2.0.so.0   SDK SDL 2.28.5 (KMSDRM)
gamecontrollerdb.txt   controller mappings
run-quake2.sh          launcher
```

To enable the debug log, create an empty `gsg-debug` file next to `quake2`.

## Install

Copy the package directory to the device as `/sdcard/bin/quake2/`. Game data
is not included; keep it anywhere and pass it with `-j`:

```
/sdcard/bin/quake2/run-quake2.sh -j /sdcard/Games/Quake/GAMEDATAQuake2/baseq2
```

`/sdcard/Games/Quake/GAMEDATAQuake2/baseq2/pak0.pak` (and `pak1.pak`, ...)
must exist. `game.so` stays in the package's `baseq2/` folder: the game looks
for it in the executable's directory (`<package>/baseq2/`) and in the data and
user `baseq2` folders, so nothing has to be copied into the data folder.

## Launcher

`run-quake2.sh` takes `-j DIR` (also `-j=DIR`/`-jDIR`), either the `baseq2`
folder or its parent, and passes `-datadir <parent>` to the game. Without `-j`
the package folder is used. `/sdcard/...` is mapped to `/mnt/sdcard/...` when
that exists.

Config, savegames, screenshots and console history are kept in
`<parent of baseq2>/yq2/` (`HOME` is pointed at the data folder and
`-cfgdir yq2` is used), so `/root/.yq2` is never created.

It also prepends `lib/` to `LD_LIBRARY_PATH`, loads `gamecontrollerdb.txt`
into `SDL_GAMECONTROLLERCONFIG`, switches audio to HDMI when a display is
connected, and starts the game with `+set vid_renderer soft`. On the first run
(no saved `yq2/*/config.cfg`) it also passes `+set r_mode 7 +set
vid_fullscreen 2` (960x720, fullscreen window; with `Q2_GSG_WIDTH`/`HEIGHT` a
custom size is used instead); after that
the saved config (video menu choices such as "Native fullscreen") is kept,
because `+set` arguments would override it on every start. Delete
`<data>/yq2/baseq2/config.cfg` to get the defaults again. Other arguments are
passed on.

Environment overrides (these force the video settings on every start):
`Q2_GSG_WIDTH`, `Q2_GSG_HEIGHT`, `Q2_GSG_FULLSCREEN`,
`Q2_GSG_RENDER_DRIVER` (sets `SDL_RENDER_DRIVER`, only used by the SDL
fallback), `Q2_GSG_NO_DIRECT_DRM=1` (disable the direct DRM presenter) and
`Q2_GSG_STRETCH=1` (fill the display instead of keeping the aspect ratio).

## Display output (HDMI)

The stock SDL KMSDRM renderer does not work reliably on the Gamestation (it
can drive the panel instead of HDMI, and is slow/unstable at 1080p). The
build therefore uses `WITH_GSG_DRM=yes`, which compiles a direct DRM
dumb-buffer presenter into `ref_soft.so` (`sw_gsg_drm.c`, ported from the
presenter in the other AGSG ports). It borrows the DRM fd of SDL's KMSDRM
window, prefers a connected HDMI/DP connector (otherwise the panel), uses that
connector's preferred mode, scales the 8-bit software frame to it (RGB565,
aspect ratio kept, black bars) and page-flips two buffers on vblank. The
original CRTC is restored on exit. If anything fails it falls back to the SDL
renderer. The log line `GameStation: direct DRM presenter on connector ...`
shows which output was taken.

"Auto" (`r_mode -2`) uses the size of the output (e.g. 1920x1080 on HDMI,
1024x600 on the panel) as the render resolution, not SDL's desktop size (SDL
only sees the panel). All other video modes render at the chosen resolution,
which is scaled to fit. Choosing "fullscreen window" in the video menu keeps
the selected mode (stock Yamagi resets it to auto). Software rendering at
1080p is too slow and makes the sound stutter, so on an output taller than 600
lines "auto" renders 960x720 and the presenter scales it up; the 1024x600
panel stays native. Set `Q2_GSG_NATIVE_MAX_HEIGHT=0` for the true native size
or to N for an integer fraction of the output at most N lines high (e.g. 480
gives 640x360 on 1080p). The log shows `GameStation: native output WxH.`.

## Mission packs

`xatrix/game.so` (The Reckoning), `rogue/game.so` (Ground Zero) and
`zaero/game.so` (Zaero, unofficial) are built from the Yamagi repositories
`yquake2/xatrix`, `yquake2/rogue` and `yquake2/zaero` (pinned commits) by
`platform/gamestation-go-build-addons.sh`, run after the main build, with the
same toolchain and flags. Copy the whole package to the device, put each
pack's data (its `pak0.pak` etc.) in `<data>/xatrix`, `<data>/rogue` or
`<data>/zaero` next to `baseq2`, and start it with `+set game <name>`:

```
/sdcard/bin/quake2/run-quake2.sh -j /sdcard/Games/Quake/GAMEDATAQuake2/baseq2 +set game rogue
```

Each pack keeps its config and saves in `<data>/yq2/<name>/`.

## Debug log

An empty file named `gsg-debug` next to `quake2` (the package does not ship
one) makes `run-quake2.sh` write `gsg-debug.log` in the same folder; delete the
file to turn logging off. Logging slows the game down (unbuffered writes to the
SD card, `LD_DEBUG`), so leave the file out for normal play. No command-line
option is needed. If the file contains the word `verbose`, SDL verbose logging
is added, which is much slower still. The log holds a launcher header (paths, DRM connector
status/modes, checksums), the game's unbuffered stdout/stderr (including the
`GameStation: ...` presenter stages), the exit status
and the `dmesg` tail. Library loads go to `gsg-debug.log.ld.<pid>`. On a
crash the game prints the signal, fault address, ARM registers, a backtrace
and `/proc/self/maps`; with the unstripped binaries from `release/` this
resolves via `addr2line`.

## Home button

The built-in Home button (`misc1`/`b25` on `agpio-keys`) saves the
configuration and exits while the top-level main menu is active. Everywhere
else it is an ordinary controller button (`BTN_MISC1`) that can be bound in
the controller menus. The wireless gamepad's Home (`misc1`/`b29` on
`LiteStar PC-GamePad`) does the same.

## Keypad

SDL's KMSDRM input never delivers the keypad to the game, so the `agpio-keys`
evdev nodes are read directly in `src/client/input/sdl2.c` (passively, no
grab; nodes that appear late are picked up by a periodic rescan) and
turned into Quake II keys, all bindable in the controls menu or with `bind`:

| Keypad | Key | Bind in |
|---|---|---|
| `0`-`9` | `0`-`9` | keys menu or controller buttons menu (default config binds `1`-`9` to the weapons) |
| `*`, `#` | `*`, `#` | keys menu or controller buttons menu |
| SETTINGS | `BTN_GUIDE` | controller buttons menu |
| CREDIT | `PADDL_RIGHT1` | controller buttons menu |
| HOME | `BTN_MISC1` | controller buttons menu |

The digits, `*` and `#` also type text in the console and menus. The controller
buttons menu accepts them too (they show up there as `1`, `*`, ...); they have
no ALT variants, since the ALT selector only applies to gamepad buttons. The wireless
gamepad's keypad ("LiteStar PC-GamePad") provides digits, `*` and `#` the same
way; it has no SETTINGS or CREDIT. The log shows `GameStation: keypad on ...`
for each node found. The volume buttons are never turned into input (see
below).

## Volume buttons

The volume buttons are ignored by the game. They live on the separate
`zadc-keys` evdev device (`KEY_VOLUMEDOWN` 114 / `KEY_VOLUMEUP` 115), but in
game mode the OS also remaps them to other inputs (e.g. a side-step or the
fire button). `zadc-keys` is watched read-only (no grab) to timestamp real
volume presses; `SDL_SCANCODE_VOLUME*`/`SDLK_VOLUME*` key events are dropped,
and any new key, controller-button or stick/trigger press arriving while a
volume button is held (up to 1 s) or within 250 ms after it is dropped.
Releases always pass so nothing sticks; Home and the digit keys are exempt.
`zadc-keys` is opened at startup and polled every frame, and a candidate
press waits up to 4 ms for the real volume event, so a press during the
attract-loop demo does not break into the menu.

## Wireless gamepad

Yamagi opens a single controller, but the built-in buttons (`agpio-keys`) and
the paired wireless gamepad (`LiteStar PC-GamePad`, mapping in
`gamecontrollerdb.txt`) are separate devices, and the wireless one creates no
hotplug event. On GameStation builds every game controller found at startup
is opened and their events are merged, so both work at once with the same
bindings. Pair the pad before starting the game; the log shows
`Also enabled game controller N, 'LiteStar PC-GamePad'`. Its keypad is read
as described above; its trackball as described below.

## Trackball

SDL's KMSDRM input never turns the built-in trackball ("XC Track Ball",
which reports on `REL_Z`/`REL_RX` instead of `REL_X`/`REL_Y`) into mouse
events, so `src/client/input/sdl2.c` reads the evdev node directly and feeds
the mouse accumulators: free look works with the stock `sensitivity`,
`m_yaw`, `m_pitch` and `freelook 1` settings. The node is grabbed so SDL
cannot count the motion twice. The ball's left/right/middle buttons are
MOUSE1/MOUSE2/MOUSE3 in game (bindable). In menus the ball moves the
selection (arrow keys), left is Enter and right is Escape. The wireless pad's
ball is read passively the same way (motion only).

The ball only reports while its LED ring is switched on. Set
`Q2_GSG_TRACKBALL_DEVICE=/dev/input/eventN` to force a node. The log shows
`GameStation: trackball on ...` when it is found.

## Default controller bindings

The pad has no analog sticks, so on first start (while `gsg_padbinds` is 0)
unbound buttons get defaults: D-pad up/down = forward/back, left/right = turn;
A = attack, B = jump, X = use item, Y = inventory; L/R shoulder = strafe
left/right; L/R trigger = previous/next weapon; Back = help computer.
Existing bindings are kept and later changes in the menu stick; "Reset to
defaults" in the controls menu restores these.

## Caveats

- Not tested on hardware. The 960x720 default is a guess: the panel is
  1024x600 and HDMI goes up to 1080p, scaled by the presenter. 640x480 is
  known to run smoothly on HDMI; pick it in the video menu if 960x720 lags.
- The direct presenter does not show 32-bit cinematics in full colour (they
  are shown through the 8-bit palette path) and gives no hardware overlay
  scaling.
- The trackball support is untested on hardware, as is the keypad reader (the
  key codes follow the other AGSG ports: `KEY_KP0`-`KEY_KP9`, `KEY_9` = `*`,
  `KEY_0` = `#`, `KEY_Q` = SETTINGS, `BTN_MODE` = CREDIT).
- No other device-specific input patches; only SDL gamecontroller/keyboard input with the shared controller DB.
- No OpenAL and no libcurl (downloads disabled).
