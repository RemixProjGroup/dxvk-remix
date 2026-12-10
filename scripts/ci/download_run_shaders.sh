#!/usr/bin/env bash
# Downloads the rtx-shaders-spv artifact of the newest build.yml run for <commit> that has one, into <out dir>.
# Usage: download_run_shaders.sh <commit sha> <out dir>
# Needs GH_TOKEN (actions: read) and GITHUB_REPOSITORY. Fails with an annotation when no run has the artifact.
set -euo pipefail

sha=$1
out_dir=$2

while read -r id; do
  [ -n "$id" ] || continue
  artifact=$(gh api "repos/$GITHUB_REPOSITORY/actions/runs/$id/artifacts" \
    --jq '.artifacts[] | select(.name == "rtx-shaders-spv" and (.expired | not)) | .id' | head -n 1)
  if [ -n "$artifact" ]; then
    gh run download "$id" --repo "$GITHUB_REPOSITORY" --name rtx-shaders-spv --dir "$out_dir"
    echo "Shaders of ${sha:0:10} from run $id."
    exit 0
  fi
done < <(gh run list --repo "$GITHUB_REPOSITORY" --workflow build.yml --commit "$sha" --limit 20 \
           --json databaseId --jq '.[].databaseId')

echo "::error title=No shader build::No Build run for ${sha:0:10} has the rtx-shaders-spv artifact. Wait for the Build workflow to finish its release build, then run this again."
exit 1
