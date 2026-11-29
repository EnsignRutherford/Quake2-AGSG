#!/usr/bin/env bash
# Build the Yamagi Quake II mission pack game modules for the Atari GameStation
# Go (ARMv7-A hard-float NEON, Debian Stretch / glibc 2.24 SDK) with the same
# GCC 6.3 cross toolchain as platform/gamestation-go-build.sh, and stage them
# in package/gamestation-go/<mod>/game.so. Run from WSL Ubuntu, after the main
# build (which recreates the package directory):
#   platform/gamestation-go-build-addons.sh
#
#   xatrix  Quake II: The Reckoning      https://github.com/yquake2/xatrix
#   rogue   Quake II: Ground Zero        https://github.com/yquake2/rogue
#   zaero   Quake II: Zaero (unofficial) https://github.com/yquake2/zaero
#
# The sources are fetched (pinned commits) into build-addons/<mod>.

set -euo pipefail

die() {
    printf 'gamestation-go-build-addons: %s\n' "$*" >&2
    exit 1
}

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SDK="${SDK:-${SYSROOT:-/mnt/d/Development/SDKs/gamestation-go-dice-stretch-armhf}}"
TOOLS="${TOOLS:-/mnt/d/Development/AGSG/eduke32/obj/gamestation-go-tools}"
CROSS="${CROSS:-arm-linux-gnueabihf-}"
OUTPUT_DIR="${OUTPUT_DIR:-$root/package/gamestation-go}"
JOBS="${JOBS:-$(nproc)}"
MAX_GLIBC=2.26

declare -A repo_commit=(
    [xatrix]=b9cf539176db61240eeac0abaf28ed5a7a4363c3
    [rogue]=9e7b3160ed27befd5c47872f8e151e5743d0a6ba
    [zaero]=57062e62fef6e7aeebb470ba0e104d48c73d530c
)
mods=(xatrix rogue zaero)
if [[ $# -gt 0 ]]; then
    mods=("$@")
fi

[[ -d "$SDK" ]] || die "SDK sysroot does not exist: $SDK"
for tool_dir in gcc6 gcc6-headers gcc6-host-libs; do
    [[ -d "$TOOLS/$tool_dir" ]] || die "missing toolchain directory: $TOOLS/$tool_dir"
done

export LD_LIBRARY_PATH="$TOOLS/gcc6-host-libs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export PATH="$TOOLS/gcc6:$TOOLS:$PATH"

command -v "${CROSS}gcc" >/dev/null || die "missing compiler: ${CROSS}gcc"
[[ "$("${CROSS}gcc" -dumpversion)" == 6.* ]] || die "expected the GCC 6 toolchain"
READELF="${CROSS}readelf"

export CFLAGS="-O2 -Wall -pipe -fomit-frame-pointer -march=armv7-a -mfpu=neon -mfloat-abi=hard --sysroot=$SDK -I$TOOLS/gcc6-headers -idirafter /usr/arm-linux-gnueabihf/include"
export LDFLAGS="-fno-use-linker-plugin -B$SDK/usr/arm-linux-gnueabihf/lib --sysroot=$SDK -L$SDK/usr/arm-linux-gnueabihf/lib -L$SDK/usr/lib/arm-linux-gnueabihf -L$SDK/lib/arm-linux-gnueabihf -Wl,-z,max-page-size=65536"

mkdir -p "$root/build-addons"
for mod in "${mods[@]}"; do
    commit="${repo_commit[$mod]:-}"
    [[ -n "$commit" ]] || die "unknown mod: $mod (expected xatrix, rogue or zaero)"
    src="$root/build-addons/$mod"

    if [[ ! -d "$src/.git" ]]; then
        git init -q "$src"
        git -C "$src" remote add origin "https://github.com/yquake2/$mod.git"
    fi
    if ! git -C "$src" rev-parse -q --verify "$commit^{commit}" >/dev/null; then
        git -C "$src" fetch -q --depth 1 origin "$commit"
    fi
    git -C "$src" checkout -q -f "$commit"

    signature="sdk=$SDK commit=$commit cflags=$CFLAGS ldflags=$LDFLAGS"
    if [[ "$(cat "$src/.gamestation-go-config" 2>/dev/null || true)" != "$signature" ]]; then
        rm -rf "$src/build" "$src/release"
    fi
    printf '%s\n' "$signature" >"$src/.gamestation-go-config"

    make -C "$src" -j"$JOBS" YQ2_OSTYPE=Linux YQ2_ARCH=arm CC="${CROSS}gcc"

    game="$src/release/game.so"
    [[ -f "$game" ]] || die "missing build output: $game"

    destination="$OUTPUT_DIR/$mod"
    mkdir -p "$destination"
    "${CROSS}strip" --strip-unneeded -o "$destination/game.so" "$game"
    chmod 755 "$destination/game.so"

    header="$("$READELF" -h "$destination/game.so")"
    grep -Eq 'Class:[[:space:]]+ELF32' <<<"$header" || die "$mod: not ELF32"
    grep -Eq 'Machine:[[:space:]]+ARM' <<<"$header" || die "$mod: not ARM"
    grep -Eq 'Flags:.*Version5 EABI.*hard-float ABI' <<<"$header" || die "$mod: not EABI5 hard-float"
    needed="$("$READELF" -d "$destination/game.so" | awk '/\(NEEDED\)/ { gsub(/\[|\]/, "", $NF); print $NF }')"
    if grep -Eq '^lib(GL|GLESv[0-9]|EGL|OpenGL)' <<<"$needed"; then
        die "$mod: game.so links a GL/GLES/EGL library"
    fi
    glibc="$("$READELF" --dyn-syms -W "$destination/game.so" | grep -o 'GLIBC_[0-9][0-9.]*' | sed 's/^GLIBC_//' | sort -V | tail -n 1)"
    if [[ -n "$glibc" && "$(printf '%s\n%s\n' "$glibc" "$MAX_GLIBC" | sort -V | tail -n 1)" != "$MAX_GLIBC" ]]; then
        die "$mod: game.so requires GLIBC_$glibc (> $MAX_GLIBC)"
    fi
    printf '%-14s (%.7s) max GLIBC_%-5s needed: %s\n' "$mod/game.so" "$commit" "${glibc:-none}" "$(tr '\n' ' ' <<<"$needed")"
done
printf 'Staged mission pack modules in %s\n' "$OUTPUT_DIR"
