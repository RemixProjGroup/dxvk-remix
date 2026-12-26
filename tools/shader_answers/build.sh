#!/usr/bin/env bash
# Builds shader_answers with the shader analysis of this source tree, natively on Linux, in a few seconds: build.sh [OUT]
# Needs clang++ and the Vulkan headers. OUT defaults to _output/shader_answers in the repository.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"; root="$(cd "$here/../.." && pwd)"
out="${1:-$root/_output/shader_answers}"
work="$(mktemp -d)"; trap 'rm -r "$work"' EXIT
# The analysis files include the whole renderer through these headers. The compiler reads plain_include.h in their place.
entries=""
for h in dxso/dxso_include.h dxbc/dxbc_include.h util/util_bit.h; do
	entries+="{ \"name\": \"$root/src/$h\", \"type\": \"file\", \"external-contents\": \"$here/plain_include.h\" },"
done
echo "{ \"version\": 0, \"roots\": [ ${entries%,} ] }" > "$work/overlay.yaml"
mkdir -p "$(dirname "$out")"
sources=("$here/shader_answers.cpp")
for f in analysis shader_math surface_colour input_reach tables decoder code ctab reader; do sources+=("$root/src/dxso/dxso_$f.cpp"); done
clang++ -std=c++20 -O1 -g1 -w -fsanitize=address,undefined -ivfsoverlay "$work/overlay.yaml" "${sources[@]}" -o "$out"
echo "Built $out"
