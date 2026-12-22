#!/usr/bin/env bash
# Measures the cold pipeline compile time of the shaders that differ between two .spv directories with
# scripts/measure_shader_compile.py, writes the table to the job summary, and fails on a budget breach.
# Usage: shader_compile_time.sh <base .spv dir> <new .spv dir>
# ICD names the Vulkan driver manifest to use (Mesa lavapipe in CI). Unset, the system's driver is used.
# DRIVER names the driver in the summary (default "Mesa lavapipe").
# MEASURE_ARGS holds extra options for the script, split on spaces, such as "--budget-seconds 0".
# By default only the changed and added pipelines are measured, as a full lavapipe run over every shader takes
# about a day, so the script's total check covers the changed pipelines only. CI adds --time-limit-minutes. MEASURE_ALL=1 measures every pipeline
# of the base build and the changed ones of the new build, which take the base's time when unchanged.
set -euo pipefail

base_dir=$1
new_dir=$2
summary=${GITHUB_STEP_SUMMARY:-/dev/stdout}
work=${RUNNER_TEMP:-$(mktemp -d)}
driver=${DRIVER:-Mesa lavapipe}

filters=()
changed=0
for path in "$new_dir"/*.spv; do
  name=$(basename "$path" .spv)
  if ! cmp -s "$path" "$base_dir/$name.spv"; then
    filters+=(--filter "$name")
    changed=$((changed + 1))
  fi
done

{
  echo "### Shader compile time ($driver)"
  echo
} >> "$summary"

if [ ! -f scripts/measure_shader_compile.py ]; then
  echo "Skipped: this tree has no scripts/measure_shader_compile.py." >> "$summary"
  exit 0
fi

if [ "$changed" -eq 0 ] && [ -z "${MEASURE_ALL:-}" ]; then
  echo "No shader changed against the base build." >> "$summary"
  exit 0
fi

if [ -n "${MEASURE_ALL:-}" ]; then
  filters=()
fi

icd_args=()
if [ -n "${ICD:-}" ]; then
  icd_args=(--icd "$ICD")
fi

read -r -a extra_args <<< "${MEASURE_ARGS:-}"

status=0
python3 scripts/measure_shader_compile.py --base "$base_dir" --new "$new_dir" "${icd_args[@]}" "${filters[@]}" "${extra_args[@]}" \
  --json "$work/shader_compile_times.json" > "$work/shader_compile_times.txt" \
  2> >(tee "$work/shader_compile_log.txt" >&2) || status=$?
cat "$work/shader_compile_times.txt"

# Changed vertex or fragment shaders alone leave nothing to measure, as the script skips those stages.
if [ "$status" -eq 2 ] && grep -q "No compute or ray tracing .spv files" "$work/shader_compile_log.txt"; then
  echo "Only vertex or fragment shaders changed, and those are not measured." >> "$summary"
  exit 0
fi

{
  if [ -n "${MEASURE_ALL:-}" ]; then
    echo "Every pipeline, on $driver. $changed changed against the base build and were measured again."
  else
    echo "$changed changed shader file(s), compared with the base build's on $driver."
  fi
  echo
  echo '```'
  cat "$work/shader_compile_times.txt"
  echo '```'
} >> "$summary"

case $status in
  0) ;;
  1) echo "::error title=Shader compile time::A pipeline failed to compile or is over its compile time budget. See the job summary." ;;
  *) echo "::error title=Shader compile time::measure_shader_compile.py failed with exit code $status." ;;
esac
exit "$status"
