#!/bin/sh
# Runs the tests on a Linux machine without a phone: Mesa draws the "game", any Vulkan ray query device (lavapipe works) traces it.
# usage: tests/run_desktop.sh BUILD_DIR OUT_DIR [FRAMES]
set -e
build=$1 out=$2 frames=${3:-40}
mkdir -p "$out"
export EGL_PLATFORM=${EGL_PLATFORM:-surfaceless}
printf 'rtx.resolutionScale = 1.0\nmobile.syncPresent = True\n%b' "$EXTRA_CONF" > "$out/remix_mobile.conf"
[ -n "$SKIP_API" ] || "$build/api_test" "$out/api.ppm"
# A second window in the same program, Android's own or a web view, must not change the picture. The demo checks that nothing leaks the other way.
for name in RenderThread WebThread; do
  REMIX_MOBILE_CONF="$out/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" mvp 12 "$out/one-window.ppm"
  REMIX_DEMO_WINDOW=$name REMIX_MOBILE_CONF="$out/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" mvp 12 "$out/two-windows.ppm"
  cmp "$out/one-window.ppm" "$out/two-windows.ppm" && echo "second window ($name): same picture"
done
for scene in ${SCENES:-unity ubo mvp}; do
  "$build/gles_demo" $scene "$frames" "$out/$scene-raster.ppm"
  REMIX_MOBILE_CONF="$out/remix_mobile.conf" LD_PRELOAD="$build/libRemixPlusMobilePreload.so" "$build/gles_demo" $scene "$frames" "$out/$scene-traced.ppm"
done
