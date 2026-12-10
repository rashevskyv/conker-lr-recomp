#!/usr/bin/env bash
# Build the NFSU2 (Xbox) recompilation as a Switch homebrew NRO and stage an
# SD-card layout:
#
#   <SD>/switch/clx/clx.nro
#   <SD>/switch/clx/game/        the extracted disc: default.xbe, the disc tree, ...
#   <SD>/switch/clx/save/        created on first run
#   <SD>/switch/clx/clx_env.txt   optional KEY=VALUE runtime switches
#   <SD>/switch/clx/clx_log.txt   written when no nxlink host is listening
#
# The game reads the unpacked disc files directly -- never the ISO.
#
# Environment:
#   DEVKITPRO        default /opt/devkitpro (switch-dev, switch-sdl2, switch-mesa)
#   XBOXRECOMP_DIR   toolkit (default: the vendored xboxrecomp/)
#   NFSU2_GEN_DIR    lifted C from tools/regen.sh (default /root/clx/gen)
#   NFSU2_GAME_SRC   extracted disc to stage (default /root/clx/game)
#   SD_ROOT          staging SD root (default <repo>/switch_sd)
#   BUILD_DIR        default /root/clx/build-switch
#   JOBS             parallel compile jobs (default: nproc, capped by memory)
#   VULKAN=1         (default) the Vulkan renderer: stages clx-vulkan.nro, built in
#                    BUILD_DIR (default /root/clx/build-switch-vk) against
#                    NVK_SDK (mesa-switch NVK: lib/libvulkan.a + include, default
#                    /root/clx/nvk-sdk) and GLSLANG_DIR (glslang for the Switch,
#                    default /root/clx/glslang-switch). VULKAN=0: the GL clx.nro.
#   DEKO3D=1         Vulkan build only: link the deko3d renderer (nv2a_dk,
#                    a skeleton that draws nothing yet) and install it
#                    instead of Vulkan; staged as clx-deko3d.nro. Default 0.
#   LTO=1            link-time optimisation of the lifted code (NFSU2_LTO):
#                    BUILD_DIR gets a -lto suffix and the NRO is staged as
#                    clx[-vulkan]-lto.nro next to the normal one, for A/B.
#                    LTO_JOBS parallel link jobs (default 4, ~2 GB each)
#   FFMPEG_DIR       VP6-only LGPL FFmpeg for the movies (tools/build_ffmpeg_vp6.sh
#                    switch; default /root/clx/ffmpeg-vp6-switch). Without
#                    it the lifted (slow) decoder plays them.
#   WARM_CACHE=<dir> Vulkan only: stage the warm shader cache vkprog.bin,
#                    vkspirv.bin, vkpipes.bin from <dir> (a console's, e.g.
#                    /mnt/e/conker-data/review1110/console-1110) next to the
#                    NRO when the card has none. They hold guest state and
#                    SPIR-V only, no game data. Never vkpipecache.bin: that is
#                    the driver's own binaries, it rebuilds them itself.
set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
TK="${XBOXRECOMP_DIR:-$REPO/xboxrecomp}"
GEN="${NFSU2_GEN_DIR:-/root/clx/gen}"
GAME="${NFSU2_GAME_SRC:-/root/clx/game}"
SD="${SD_ROOT:-$REPO/switch_sd}"
VK="${VULKAN:-1}"
if [ "$VK" = "1" ]; then
    BUILD="${BUILD_DIR:-/root/clx/build-switch-vk}"
    NRO_NAME=clx-vulkan.nro
    NVK_SDK="${NVK_SDK:-/root/clx/nvk-sdk}"
    GLSLANG_DIR="${GLSLANG_DIR:-/root/clx/glslang-switch}"
    VK_ARGS=(-DNFSU2_VULKAN=ON -DNVK_SDK="$NVK_SDK"
             -Dglslang_DIR="$GLSLANG_DIR/lib/cmake/glslang")
else
    BUILD="${BUILD_DIR:-/root/clx/build-switch}"
    NRO_NAME=clx.nro
    VK_ARGS=(-DNFSU2_VULKAN=OFF)
fi

# Passed both ways: a deko3d configure must not stay in the build dir's cache.
DK_ARGS=(-DNFSU2_DEKO3D=OFF)
if [ "${DEKO3D:-0}" = "1" ]; then
    [ "$VK" = "1" ] || { echo "error: DEKO3D=1 needs the Vulkan build" >&2; exit 1; }
    NRO_NAME=clx-deko3d.nro
    DK_ARGS=(-DNFSU2_DEKO3D=ON)
fi

# CLX_ROMFS_DIR: folder with dksh/*.dksh to build into the deko3d NRO.
DK_ARGS+=(-DCLX_ROMFS_DIR="${CLX_ROMFS_DIR:-}")

# NFSU2_SWITCH_VERSION_OVERRIDE: NRO version text instead of the git one (max 15 bytes).
VER_ARGS=()
[ -n "${NFSU2_SWITCH_VERSION_OVERRIDE:-}" ] && VER_ARGS=(-DNFSU2_SWITCH_VERSION_OVERRIDE="$NFSU2_SWITCH_VERSION_OVERRIDE")

LTO_ARGS=(-DNFSU2_LTO=OFF)
if [ "${LTO:-0}" = "1" ]; then
    [ -z "${BUILD_DIR:-}" ] && BUILD="$BUILD-lto"
    NRO_NAME="${NRO_NAME%.nro}-lto.nro"
    LTO_ARGS=(-DNFSU2_LTO=ON -DNFSU2_LTO_JOBS="${LTO_JOBS:-4}")
fi

FFMPEG_DIR="${FFMPEG_DIR:-/root/clx/ffmpeg-vp6-switch}"
if [ -f "$FFMPEG_DIR/lib/libavcodec.a" ]; then
    FF_ARGS=(-DNFSU2_FFMPEG_DIR="$FFMPEG_DIR")
else
    echo "warning: no FFmpeg in $FFMPEG_DIR -- movies use the lifted VP6 decoder" >&2
    FF_ARGS=(-DNFSU2_FFMPEG_DIR=)
fi

fail() { echo "error: $*" >&2; exit 1; }
[ -f "$DEVKITPRO/cmake/Switch.cmake" ] || fail "devkitPro not found at $DEVKITPRO"
[ -f "$DEVKITPRO/portlibs/switch/include/SDL2/SDL.h" ] || fail "switch-sdl2 missing"
[ -f "$GEN/recomp_funcs.h" ] || fail "no generated code in $GEN (run tools/regen.sh)"
[ -f "$GAME/default.xbe" ] || fail "no extracted disc in $GAME"
WARM_FILES=(vkprog.bin vkspirv.bin vkpipes.bin)
if [ -n "${WARM_CACHE:-}" ]; then
    [ "$VK" = "1" ] || fail "WARM_CACHE is for the Vulkan build (the GL one keeps progcache.bin)"
    for f in "${WARM_FILES[@]}"; do [ -f "$WARM_CACHE/$f" ] || fail "no $f in $WARM_CACHE"; done
fi
# The icon and the GL loader's logo come from the XBE's own title image; they
# are made here from the user's default.xbe, never kept in git.
if [ ! -f "$REPO/src/logo.h" ] || [ ! -f "$REPO/assets/icon.jpg" ]; then
    python3 "$REPO/tools/make_logo.py" "$GAME/default.xbe" || fail "tools/make_logo.py failed (needs Pillow)"
fi

if [ -z "${JOBS:-}" ]; then
    mem_mb=$(( $(awk '/^MemAvailable:/ {print $2}' /proc/meminfo) / 1024 ))
    JOBS=$(( mem_mb / 1500 )); [ "$JOBS" -lt 1 ] && JOBS=1
    [ "$JOBS" -gt "$(nproc)" ] && JOBS=$(nproc)
fi

cmake -S "$REPO" -B "$BUILD" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
    -DCMAKE_BUILD_TYPE=Release \
    -DXBOXRECOMP_DIR="$TK" -DNFSU2_GEN_DIR="$GEN" \
    -DNFSU2_SWITCH_ICON="$REPO/assets/icon.jpg" "${VK_ARGS[@]}" "${FF_ARGS[@]}" \
    "${LTO_ARGS[@]}" "${VER_ARGS[@]}" "${DK_ARGS[@]}" >/dev/null
ninja -C "$BUILD" -j"$JOBS"

DEST="$SD/switch/clx"
mkdir -p "$DEST/game"
cp "$BUILD/clx_recomp.nro" "$DEST/$NRO_NAME"
# Default settings, only when the card has none (edits there are kept).
[ -f "$DEST/clx_env.txt" ] || cp "$REPO/switch/clx_env.txt" "$DEST/clx_env.txt"
# Warm shader cache, only when the card has none (a card's own cache is newer).
if [ -n "${WARM_CACHE:-}" ]; then
    for f in "${WARM_FILES[@]}"; do [ -f "$DEST/$f" ] || cp "$WARM_CACHE/$f" "$DEST/$f"; done
fi
# The disc image is 2.6 GB: copy only what changed.
rsync -a --size-only "$GAME/" "$DEST/game/" --exclude '*_analysis.json' --exclude UDATA --exclude TDATA --exclude CACHE
echo
echo "staged $DEST"
echo "  $NRO_NAME $(stat -c %s "$DEST/$NRO_NAME") bytes, game/ $(du -sh "$DEST/game" | cut -f1)"
echo "  copy <SD>/switch/clx/ to the card (or point Eden's sdmc at $SD),"
echo "  and start it from hbmenu with title takeover (hold R on a game) for full RAM."
