#!/usr/bin/env bash
# Builds build/d3d9.dll on Linux with clang-cl, lld-link and the Microsoft files that xwin downloads.
#   ./build-linux.sh        for a 32-bit game
#   ./build-linux.sh x64    for a 64-bit game
# README.md says how to get the files. DXVK_XWIN_ROOT is the folder they are in.
set -euo pipefail

folder="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
xwin_root="${DXVK_XWIN_ROOT:-${XDG_CACHE_HOME:-${HOME}/.cache}/xwin/dxvk-remix}"
xxhash_dir="${XXHASH_DIR:-${folder}/../../src/util/xxHash}"

case "${1:-x86}" in
  x86) target=i686-pc-windows-msvc; libraries=x86 ;;
  x64) target=x86_64-pc-windows-msvc; libraries=x86_64 ;;
  *) echo "Unknown architecture $1. Use x86 or x64." >&2; exit 1 ;;
esac

if [[ ! -d "${xwin_root}/crt/lib/${libraries}" ]]; then
  echo "There are no ${libraries} libraries in ${xwin_root}. README.md has the xwin command." >&2
  exit 1
fi
if [[ ! -f "${xxhash_dir}/xxhash.h" ]]; then
  echo "xxhash.h was not found in ${xxhash_dir}. Set XXHASH_DIR to the folder that holds it." >&2
  exit 1
fi

mkdir -p "${folder}/build"
cd "${folder}/build"
clang-cl "--target=${target}" -fms-compatibility-version=19.44 /nologo /std:c++17 /O2 /MT /EHsc /W4 \
  /D_CRT_SECURE_NO_WARNINGS \
  "/imsvc${xwin_root}/crt/include" "/imsvc${xwin_root}/sdk/include/ucrt" \
  "/imsvc${xwin_root}/sdk/include/shared" "/imsvc${xwin_root}/sdk/include/um" \
  "/I${xxhash_dir}" /Fed3d9.dll /LD "${folder}"/src/*.cpp -fuse-ld=lld \
  /link "/def:${folder}/src/d3d9.def" "/libpath:${xwin_root}/crt/lib/${libraries}" \
  "/libpath:${xwin_root}/sdk/lib/ucrt/${libraries}" "/libpath:${xwin_root}/sdk/lib/um/${libraries}"
echo "Built ${folder}/build/d3d9.dll for ${1:-x86}"
