"""Shared helpers for the pull request checks in scripts/ci/.

The checks run the same way locally and in GitHub Actions. In Actions they also print workflow annotations
and append Markdown to the job summary ($GITHUB_STEP_SUMMARY). Locally the summary goes to stdout.
"""

import argparse
import os
import subprocess
import sys


def git(*args):
  """Returns the raw stdout of a git command run in the current directory."""
  return subprocess.run(["git", *args], check=True, stdout=subprocess.PIPE).stdout


def git_text(*args):
  return git(*args).decode("utf-8", "replace")


def show_file(rev, path):
  """Returns the file's bytes at rev.

  Returns None when the file does not exist at rev.
  """
  result = subprocess.run(["git", "cat-file", "blob", "%s:%s" % (rev, path)], stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL)
  return result.stdout if result.returncode == 0 else None


def parse_range(description):
  """Parses --base and --head and returns (merge base, head).

  The checks look at what the pull request adds on top of its base, so they compare against the merge base,
  not the base branch tip.
  """
  parser = argparse.ArgumentParser(description=description)
  parser.add_argument("--base", default="origin/dev", help="the base branch or commit (default: origin/dev)")
  parser.add_argument("--head", default="HEAD", help="the pull request head (default: HEAD)")
  args = parser.parse_args()
  head = git_text("rev-parse", args.head).strip()
  base = git_text("merge-base", args.base, head).strip()
  return base, head


def changed_files(base, head):
  """Returns (status letter, old path, new path) for every file changed between base and head."""
  out = git("diff", "--name-status", "-z", "-M", base, head).decode("utf-8", "replace").split("\0")
  files = []
  i = 0
  while i < len(out) and out[i]:
    status = out[i][0]
    if status in "RC":
      files.append((status, out[i + 1], out[i + 2]))
      i += 3
    else:
      files.append((status, out[i + 1], out[i + 1]))
      i += 2
  return files


def in_actions():
  return os.environ.get("GITHUB_ACTIONS") == "true"


def _escape_data(text):
  return text.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")


def _escape_property(text):
  return _escape_data(text).replace(":", "%3A").replace(",", "%2C")


def annotate(level, message, path=None, title=None):
  """Prints a GitHub annotation (level is error, warning or notice), or a plain line outside Actions."""
  if not in_actions():
    where = "%s: " % path if path else ""
    print("%s: %s%s" % (level, where, message), file=sys.stderr)
    return
  props = []
  if path:
    props.append("file=" + _escape_property(path))
  if title:
    props.append("title=" + _escape_property(title))
  print("::%s %s::%s" % (level, ",".join(props), _escape_data(message)))


def summary(markdown):
  """Appends Markdown to the job summary, or prints it outside Actions."""
  path = os.environ.get("GITHUB_STEP_SUMMARY")
  if path:
    with open(path, "a", encoding="utf-8") as f:
      f.write(markdown.rstrip("\n") + "\n\n")
  else:
    print(markdown)
