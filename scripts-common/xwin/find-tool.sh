# Sourced by the wrappers in this directory. find_tool <name> prints the first <name> on PATH that is not one of
# these wrappers (build-linux.sh puts this directory first on PATH), so a toolchain outside /usr/bin works too.
find_tool() {
  local name=$1 wrapper_dir dir
  wrapper_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
  local IFS=:
  for dir in ${PATH}; do
    [[ -n "${dir}" && -x "${dir}/${name}" ]] || continue
    [[ "$(cd "${dir}" && pwd -P)" != "${wrapper_dir}" ]] || continue
    echo "${dir}/${name}"
    return 0
  done
  echo "scripts-common/xwin: no ${name} on PATH besides this wrapper." >&2
  return 1
}
