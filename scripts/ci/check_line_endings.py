#!/usr/bin/env python3
"""Fails when a pull request changes the line endings of a file that has consistent ones on the base branch.

Usage, from the repository root:
  python scripts/ci/check_line_endings.py --base origin/dev --head HEAD

It compares the committed bytes, so a CRLF file stays CRLF and an LF file stays LF. A file that turns LF
or mixed fails, and so does an LF file that turns CRLF or mixed. Files that are already mixed on the base,
new files and binary files are not checked. See docs/CONTRIBUTING.md, Pull request checks, for the fix.
"""

import sys

import ci_common


def line_ending_style(data):
  """Returns "crlf", "lf", "mixed", "none" or "binary"."""
  if b"\0" in data[:8000]:
    return "binary"
  crlf = data.count(b"\r\n")
  lf = data.count(b"\n") - crlf
  if crlf and lf:
    return "mixed"
  if crlf:
    return "crlf"
  if lf:
    return "lf"
  return "none"


def main():
  base, head = ci_common.parse_range(__doc__.splitlines()[0])
  rows = []
  for status, old_path, new_path in ci_common.changed_files(base, head):
    if status not in "MRT":
      continue
    before = ci_common.show_file(base, old_path)
    after = ci_common.show_file(head, new_path)
    if before is None or after is None:
      continue
    was = line_ending_style(before)
    now = line_ending_style(after)
    if was not in ("crlf", "lf") or now in ("none", "binary") or now == was:
      continue
    rows.append((new_path, was, now))
    ci_common.annotate("error", "The file has %s line endings on the base branch and %s in this pull request. "
                       "Keep its %s line endings." % (was.upper(), now.upper(), was.upper()),
                       path=new_path, title="Line endings")

  md = ["### Line endings", ""]
  if rows:
    md += ["| File | Base | Pull request |", "| :-- | :-: | :-: |"]
    md += ["| `%s` | %s | %s |" % (p, was.upper(), now.upper()) for p, was, now in rows]
    md += ["", "See docs/CONTRIBUTING.md, Pull request checks, for the fix."]
  else:
    md.append("Every changed file keeps its line endings.")
  ci_common.summary("\n".join(md))
  return 1 if rows else 0


if __name__ == "__main__":
  sys.exit(main())
