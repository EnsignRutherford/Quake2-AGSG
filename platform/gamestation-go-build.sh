#!/usr/bin/env bash
# Build and stage the software-rendered Yamagi Quake II package for the Atari
# GameStation Go (ARMv7-A hard-float NEON, Debian Stretch / glibc 2.24 SDK) with
# the proven GCC 6.3 cross toolchain. Run from WSL Ubuntu:
#   platform/gamestation-go-build.sh
# Output: package/gamestation-go/ (quake2, q2ded, ref_soft.so, baseq2/game.so,
# lib/, run-quake2.sh, gamecontrollerdb.txt). Unstripped binaries stay in
# release/. Only the software renderer is built: the device has no GLES3.

set -euo pipefail

usage() {
    cat <<'EOF'
Usage: platform/gamestation-go-build.sh [make-target...]

Builds quake2, q2ded, ref_soft.so and baseq2/game.so for the GameStation Go
and stages them in package/gamestation-go. Default targets: client server
game ref_soft. The GL renderers are never built.

Optional environment:
  SDK           Dice/Debian Stretch ARMHF SDK sysroot (alias: SYSROOT;
                default /mnt/d/Development/SDKs/gamestation-go-dice-stretch-armhf).
  TOOLS         Directory with the gcc6 wrappers (gcc6, gcc6-headers,
                gcc6-host-libs) and the SDK sdl2-config used by the other AGSG
                ports (default /mnt/d/Development/AGSG/eduke32/obj/gamestation-go-tools).
  CROSS         Toolchain prefix (default arm-linux-gnueabihf-).
  OUTPUT_DIR    Package directory (default package/gamestation-go).
  JOBS          Parallel make jobs (default: nproc).
  TARGET_CFLAGS / TARGET_LDFLAGS  Extra compiler/linker flags.
EOF
}

die() {
    printf 'gamestation-go-build: %s\n' "$*" >&2
    exit 1
}

if [[ "${1:-}" == "--help" || "${1:-}" == "-h" ]]; then
    usage
    exit 0
fi

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SDK="${SDK:-${SYSROOT:-/mnt/d/Development/SDKs/gamestation-go-dice-stretch-armhf}}"
TOOLS="${TOOLS:-/mnt/d/Development/AGSG/eduke32/obj/gamestation-go-tools}"
CROSS="${CROSS:-arm-linux-gnueabihf-}"
OUTPUT_DIR="${OUTPUT_DIR:-$root/package/gamestation-go}"
JOBS="${JOBS:-$(nproc)}"
TARGET_CFLAGS="${TARGET_CFLAGS:-}"
TARGET_LDFLAGS="${TARGET_LDFLAGS:-}"
MAX_GLIBC=2.26

[[ -d "$SDK" ]] || die "SDK sysroot does not exist: $SDK"
for tool_dir in gcc6 gcc6-headers gcc6-host-libs; do
    [[ -d "$TOOLS/$tool_dir" ]] || die "missing toolchain directory: $TOOLS/$tool_dir"
done
[[ -x "$TOOLS/sdl2-config" ]] || die "missing SDK sdl2-config: $TOOLS/sdl2-config"

export LD_LIBRARY_PATH="$TOOLS/gcc6-host-libs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export PATH="$TOOLS/gcc6:$TOOLS:$PATH"

command -v "${CROSS}gcc" >/dev/null || die "missing compiler: ${CROSS}gcc"
gcc_version="$("${CROSS}gcc" -dumpversion)"
[[ "$gcc_version" == 6.* ]] || die "expected the GCC 6 toolchain, found $gcc_version"
command -v "${CROSS}readelf" >/dev/null || die "missing ${CROSS}readelf"
command -v "${CROSS}strip" >/dev/null || die "missing ${CROSS}strip"
READELF="${CROSS}readelf"

targets=("$@")
if [[ ${#targets[@]} -eq 0 ]]; then
    targets=(client server game ref_soft)
fi

# The Makefile reads these from the environment: passing CFLAGS on the make
# command line would silently drop its per-target flags (-fPIC, -DDEDICATED_ONLY,
# ...). INCLUDE/LDFLAGS default to host /usr paths, so they are set here too.
# YQ2_ALLOW_ROOT: the device runs games as root.
export CFLAGS="-O2 -Wall -pipe -fomit-frame-pointer --sysroot=$SDK -DYQ2_ALLOW_ROOT $TARGET_CFLAGS"
export INCLUDE="-I$TOOLS/gcc6-headers -idirafter /usr/arm-linux-gnueabihf/include"
export LDFLAGS="-fno-use-linker-plugin -B$SDK/usr/arm-linux-gnueabihf/lib --sysroot=$SDK -L$SDK/usr/arm-linux-gnueabihf/lib -L$SDK/usr/lib/arm-linux-gnueabihf -L$SDK/lib/arm-linux-gnueabihf -L$SDK/runtime -Wl,-rpath-link,$SDK/runtime -Wl,-z,max-page-size=65536 $TARGET_LDFLAGS"
export LDLIBS="-lm -ldl -rdynamic"

cd "$root"
# Compiler flags are not tracked by the Makefile dependencies.
signature="sdk=$SDK gcc=$gcc_version gsgdrm=1 cflags=$CFLAGS ldflags=$LDFLAGS"
if [[ "$(cat build/.gamestation-go-config 2>/dev/null || true)" != "$signature" ]]; then
    rm -rf build release
fi
mkdir -p build
printf '%s\n' "$signature" >build/.gamestation-go-config

make -j"$JOBS" \
    YQ2_OSTYPE=Linux \
    YQ2_ARCH=arm \
    "ARM_MARCH=-march=armv7-a -mfpu=neon -mfloat-abi=hard" \
    CC="${CROSS}gcc" \
    WITH_SDL3=no \
    WITH_CURL=no \
    WITH_EXECINFO=yes \
    WITH_RPATH=no \
    WITH_OPENAL=no \
    WITH_XDG=no \
    WITH_GSG_DRM=yes \
    "${targets[@]}"

if [[ " ${targets[*]} " != *" client "* ]]; then
    exit 0
fi

artifacts=(quake2 ref_soft.so baseq2/game.so)
[[ " ${targets[*]} " == *" server "* ]] && artifacts+=(q2ded)
for artifact in "${artifacts[@]}"; do
    [[ -f "release/$artifact" ]] || die "missing build output: release/$artifact"
done

needed_libraries() {
    "$READELF" -d "$1" |
        awk '/\(NEEDED\)/ { gsub(/\[|\]/, "", $NF); print $NF }'
}

is_baseline_library() {
    case $1 in
        ld-linux-armhf.so.3|libc.so.6|libdl.so.2|libm.so.6|libpthread.so.0|librt.so.1)
            return 0
            ;;
    esac
    return 1
}

resolve_runtime_library() {
    local dir
    for dir in "$SDK/runtime" "$SDK/lib/arm-linux-gnueabihf" "$SDK/usr/lib/arm-linux-gnueabihf"; do
        if [[ -e "$dir/$1" ]]; then
            readlink -f "$dir/$1"
            return 0
        fi
    done
    return 1
}

validate_armhf_elf() {
    local header
    header="$("$READELF" -h "$1")"
    grep -Eq 'Class:[[:space:]]+ELF32' <<<"$header" || die "not an ELF32 artifact: $1"
    grep -Eq 'Machine:[[:space:]]+ARM' <<<"$header" || die "not an ARM artifact: $1"
    grep -Eq 'Flags:.*Version5 EABI.*hard-float ABI' <<<"$header" ||
        die "not an EABI5 hard-float artifact: $1"
}

max_glibc_version() {
    "$READELF" --dyn-syms -W "$1" |
        grep -o 'GLIBC_[0-9][0-9.]*' | sed 's/^GLIBC_//' | sort -V | tail -n 1
}

rm -rf "$OUTPUT_DIR"
mkdir -p "$OUTPUT_DIR/baseq2" "$OUTPUT_DIR/lib"
for artifact in "${artifacts[@]}"; do
    "${CROSS}strip" --strip-unneeded -o "$OUTPUT_DIR/$artifact" "release/$artifact"
    chmod 755 "$OUTPUT_DIR/$artifact"
done
cp platform/run-quake2.sh "$OUTPUT_DIR/run-quake2.sh"
cp platform/gamestation-go-gamecontrollerdb.txt "$OUTPUT_DIR/gamecontrollerdb.txt"
chmod 755 "$OUTPUT_DIR/run-quake2.sh"
chmod 644 "$OUTPUT_DIR/gamecontrollerdb.txt"
cp LICENSE "$OUTPUT_DIR/LICENSE"
# Empty marker file: while it exists next to the executable, the launcher
# writes gsg-debug.log. Delete it to switch the debug log off.
: > "$OUTPUT_DIR/gsg-debug"

# Stage every non-baseline DT_NEEDED dependency, recursively.
queue=("${artifacts[@]/#/$OUTPUT_DIR/}")
declare -A inspected=()
while [[ ${#queue[@]} -gt 0 ]]; do
    artifact=${queue[0]}
    queue=("${queue[@]:1}")
    [[ -n "${inspected[$artifact]:-}" ]] && continue
    inspected[$artifact]=1
    validate_armhf_elf "$artifact"

    needed="$(needed_libraries "$artifact")"
    if grep -Eq '^lib(GL|GLESv[0-9]|EGL|OpenGL)' <<<"$needed"; then
        die "$artifact links a GL/GLES/EGL library"
    fi
    glibc="$(max_glibc_version "$artifact")"
    if [[ -n "$glibc" && "$(printf '%s\n%s\n' "$glibc" "$MAX_GLIBC" | sort -V | tail -n 1)" != "$MAX_GLIBC" ]]; then
        die "$artifact requires GLIBC_$glibc (> $MAX_GLIBC)"
    fi
    printf '%-40s max GLIBC_%s\n' "${artifact#"$OUTPUT_DIR"/}" "${glibc:-none}"

    while IFS= read -r library; do
        [[ -n "$library" ]] || continue
        is_baseline_library "$library" && continue
        destination="$OUTPUT_DIR/lib/$library"
        if [[ ! -e "$destination" ]]; then
            source_file="$(resolve_runtime_library "$library")" ||
                die "cannot resolve target dependency $library required by $artifact"
            cp -L "$source_file" "$destination"
            chmod 644 "$destination"
        fi
        queue+=("$destination")
    done <<<"$needed"
done

for artifact in "${artifacts[@]}"; do
    printf '== %s\n' "$artifact"
    "$READELF" -h "$OUTPUT_DIR/$artifact" | grep -E 'Class|Machine|Flags'
    "$READELF" -d "$OUTPUT_DIR/$artifact" | grep NEEDED
done
"$READELF" -p .comment "$OUTPUT_DIR/quake2" | grep GCC | head -n 1
(cd "$OUTPUT_DIR" && find . -type f -print0 | sort -z | xargs -0 sha256sum)
printf 'Built and validated %s\n' "$OUTPUT_DIR"
