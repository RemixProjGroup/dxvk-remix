#!/bin/sh
# Runs the tests on a Linux machine without a phone: Mesa draws the "game", any Vulkan ray query device (lavapipe works) traces it.
# usage: tests/run_desktop.sh BUILD_DIR OUT_DIR [FRAMES]
set -e
build=$1 out=$2 frames=${3:-40}
mkdir -p "$out"
export EGL_PLATFORM=${EGL_PLATFORM:-surfaceless}
printf 'rtx.resolutionScale = 1.0\nmobile.syncPresent = True\n%b' "$EXTRA_CONF" > "$out/remix_mobile.conf"
[ -n "$SKIP_API" ] || "$build/api_test" "$out/api.ppm"
for scene in ${SCENES:-unity ubo mvp}; do
  "$build/gles_demo" $scene "$frames" "$out/$scene-raster.ppm"
  REMIX_MOBILE_CONF="$out/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" $scene "$frames" "$out/$scene-traced.ppm"
done
