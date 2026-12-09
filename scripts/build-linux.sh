#!/usr/bin/env bash
# Cross-builds the x64 runtime (d3d9.dll) on Linux with clang-cl, lld-link and the xwin CRT and Windows SDK files.
# It is the Linux counterpart of scripts/build.ps1: meson setup on a fresh dir, meson compile, then meson install into
# _output and the configured game targets. The README section "Linux cross-build with clang-cl" lists the tools it needs.
#
# Usage: scripts/build-linux.sh [-f release|debug|debugoptimized] [-j jobs] [-b build-dir] [-c] [-- meson setup args]
#   -f  flavor, default release (the --buildtype; release_build keeps its meson default)
#   -j  ninja job count, default from the RAM available at start: one job per 1.5 GB above 8 GB, at most 16 and
#       the CPU count. clang-cl takes about 0.5-0.8 GB per job.
#   -b  build dir relative to the repo root, default _Comp64Clang<Flavor>
#   -c  wipe the build dir first
#
# Environment:
#   DXVK_XWIN_ROOT  the xwin splat output, default ${XDG_CACHE_HOME:-~/.cache}/xwin/dxvk-remix
#   WINEPREFIX      the Wine prefix for the shader tools, default ${XDG_DATA_HOME:-~/.local/share}/dxvk-remix/wine
#   PM_PACKAGES_ROOT  the packman package cache, default ~/.cache/packman

set -euo pipefail

repo=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)

flavor=release
jobs=
build_dir=
clean=false
while getopts "f:j:b:c" opt; do
  case "${opt}" in
    f) flavor=${OPTARG} ;;
    j) jobs=${OPTARG} ;;
    b) build_dir=${OPTARG} ;;
    c) clean=true ;;
    *) sed -n '5,11p' "${BASH_SOURCE[0]}"; exit 2 ;;
  esac
done
shift $((OPTIND - 1))

case "${flavor}" in
  release) flavor_tag=Release ;;
  debug) flavor_tag=Debug ;;
  debugoptimized) flavor_tag=DebugOptimized ;;
  *) echo "Unknown flavor '${flavor}'." >&2; exit 2 ;;
esac
build_dir=${build_dir:-_Comp64Clang${flavor_tag}}

# Available RAM rather than total RAM: a game or another build on the same machine leaves less room.
if [[ -z "${jobs}" ]]; then
  avail_gb=$(awk '/MemAvailable/{print int($2 / 1048576)}' /proc/meminfo)
  jobs=$(( (avail_gb - 8) * 2 / 3 ))
  max_jobs=$(nproc)
  (( max_jobs > 16 )) && max_jobs=16
  (( jobs > max_jobs )) && jobs=${max_jobs}
  (( jobs < 1 )) && jobs=1
  echo "Jobs: ${jobs} (auto: ${avail_gb} GB RAM available, $(nproc) CPUs)"
fi

export DXVK_XWIN_ROOT="${DXVK_XWIN_ROOT:-${XDG_CACHE_HOME:-${HOME}/.cache}/xwin/dxvk-remix}"
if [[ ! -d "${DXVK_XWIN_ROOT}/crt/include" || ! -d "${DXVK_XWIN_ROOT}/sdk/include/um" ]]; then
  echo "No xwin CRT and Windows SDK files in ${DXVK_XWIN_ROOT}." >&2
  echo "Run 'xwin --accept-license splat --output ${DXVK_XWIN_ROOT}' once, which accepts Microsoft's license terms" >&2
  echo "(https://go.microsoft.com/fwlink/?LinkId=2086102), or point DXVK_XWIN_ROOT at an existing splat." >&2
  exit 1
fi

for tool in clang-cl lld-link llvm-lib llvm-rc meson ninja cmake wine python3; do
  if ! command -v "${tool}" >/dev/null 2>&1; then
    echo "'${tool}' is not on PATH." >&2
    exit 1
  fi
done

# The shader tools run in their own Wine prefix. It is created up front, because parallel tool runs would otherwise
# race to create it.
export WINEPREFIX="${WINEPREFIX:-${XDG_DATA_HOME:-${HOME}/.local/share}/dxvk-remix/wine}"
export WINEDEBUG="${WINEDEBUG:--all}"
if [[ ! -f "${WINEPREFIX}/system.reg" ]]; then
  for tool in wineboot wineserver; do
    if ! command -v "${tool}" >/dev/null 2>&1; then
      echo "'${tool}' is not on PATH; it is needed once, to create the Wine prefix ${WINEPREFIX}." >&2
      exit 1
    fi
  done
  echo "Creating the Wine prefix ${WINEPREFIX}"
  mkdir -p "${WINEPREFIX}"
  if ! wineboot -i >/dev/null 2>&1 || ! wineserver -w || [[ ! -f "${WINEPREFIX}/system.reg" ]]; then
    echo "Creating the Wine prefix ${WINEPREFIX} failed. Run 'WINEPREFIX=${WINEPREFIX} wineboot -i' to see why." >&2
    exit 1
  fi
fi

export PATH="${repo}/scripts-common/xwin:${PATH}"
cd "${repo}"

if ${clean}; then
  rm -rf "${build_dir}"
fi

# meson install regenerates these git-ignored dirs, and a stale copy can confuse it, as in scripts/build.ps1.
rm -rf nv-private tests/rtx/dxvk_rt_testing

# Targets installed to bindir (d3d9.dll among them) would go to /usr/local/bin by default. They are kept inside the
# build dir instead. _output and the game targets get their copies from the install rules in meson.build.
install_prefix="$(pwd)/${build_dir}/install-prefix"

if [[ ! -f "${build_dir}/build.ninja" ]]; then
  meson setup "${build_dir}" --cross-file build-win64-clang.txt --buildtype "${flavor}" --backend ninja \
    --prefix "${install_prefix}" "$@"
else
  meson configure "${build_dir}" --prefix "${install_prefix}" "$@"
fi

# The shaders are built first, in their own ninja run, as scripts/build.ps1 does. The generated rtx_shaders/*.h are
# not declared outputs of the rtx_shaders target, so in a single run ninja has already checked the objects that
# include them before they change, and a new or removed shader variant would reach d3d9.dll only one build later.
meson compile -C "${build_dir}" -j "${jobs}" src/dxvk/rtx_shaders:custom
meson compile -C "${build_dir}" -j "${jobs}"
# Everything is built; without --no-rebuild, install would run ninja again and the always-stale shader step with it.
meson install -C "${build_dir}" --no-rebuild

echo "=== Runtime build OK ==="
ls -l "${build_dir}/src/d3d9/d3d9.dll" _output/d3d9.dll
