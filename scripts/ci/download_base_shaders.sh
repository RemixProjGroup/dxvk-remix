#!/usr/bin/env bash
# Downloads the rtx-shaders-spv artifact of the newest successful build.yml push run on dev whose commit is an
# ancestor of the pull request's merge base, into <out dir>.
# Usage: download_base_shaders.sh <base sha> <head sha> <out dir>
# Needs GH_TOKEN (actions: read) and GITHUB_REPOSITORY. Writes found=true or found=false to $GITHUB_OUTPUT.
# Without a usable base run it writes a note to the job summary and exits 0, so the measurement is skipped.
set -euo pipefail

base_sha=$1
head_sha=$2
out_dir=$3
output=${GITHUB_OUTPUT:-/dev/null}
summary=${GITHUB_STEP_SUMMARY:-/dev/stdout}

merge_base=$(git merge-base "$base_sha" "$head_sha")

# gh lists the newest runs first, so the first ancestor with an unexpired artifact is the closest one.
run_id=""
while read -r id sha; do
  [ -n "$id" ] || continue
  git merge-base --is-ancestor "$sha" "$merge_base" 2>/dev/null || continue
  artifact=$(gh api "repos/$GITHUB_REPOSITORY/actions/runs/$id/artifacts" \
    --jq '.artifacts[] | select(.name == "rtx-shaders-spv" and (.expired | not)) | .id' | head -n 1)
  if [ -n "$artifact" ]; then
    run_id=$id
    run_sha=$sha
    break
  fi
done < <(gh run list --repo "$GITHUB_REPOSITORY" --workflow build.yml --branch dev --event push --status success \
           --limit 100 --json databaseId,headSha --jq '.[] | "\(.databaseId) \(.headSha)"')

if [ -z "$run_id" ]; then
  echo "found=false" >> "$output"
  {
    echo "### Shader compile time (${DRIVER:-Mesa lavapipe})"
    echo
    echo "Skipped: no successful dev build in the last 100 runs has a commit that is an ancestor of this pull request's merge base (\`${merge_base:0:10}\`) and an unexpired shader artifact."
  } >> "$summary"
  exit 0
fi

gh run download "$run_id" --repo "$GITHUB_REPOSITORY" --name rtx-shaders-spv --dir "$out_dir"
echo "Base shaders from run $run_id, commit $run_sha."
echo "found=true" >> "$output"
echo "base_sha=$run_sha" >> "$output"
