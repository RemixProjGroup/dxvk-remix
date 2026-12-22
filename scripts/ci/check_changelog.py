#!/usr/bin/env python3
"""Checks that a pull request updates the changelogs its changes need.

Usage, from the repository root:
  python scripts/ci/check_changelog.py --base origin/dev --head HEAD

It warns, without failing, when the pull request changes src/ or an option in RtxOptions.md (a default,
an added option or a removed one) and does not touch docs/CHANGELOG.md. Not every src/ change is major, so
the warning is a reminder, not a rule.
It fails when public/include/remix/remix_c.h or remix.h changes and documentation/RemixApiChangelog.md does not.
The option list comes from RtxOptions.md at the merge base and at the head, which the generated docs check
keeps in step with the source. See docs/CONTRIBUTING.md, Pull request checks, for how to fix a failure.
"""

import sys

import ci_common

CHANGELOG = "docs/CHANGELOG.md"
API_CHANGELOG = "documentation/RemixApiChangelog.md"
API_HEADERS = ("public/include/remix/remix_c.h", "public/include/remix/remix.h")
OPTIONS_MD = "RtxOptions.md"


def option_defaults(rev):
  """Returns {option name: default} from RtxOptions.md at rev."""
  data = ci_common.show_file(rev, OPTIONS_MD)
  if data is None:
    return {}
  defaults = {}
  for line in data.decode("utf-8", "replace").splitlines():
    cells = line.split("|")
    if len(cells) > 3 and cells[0] == "" and cells[1].startswith("rtx."):
      defaults[cells[1]] = cells[3]
  return defaults


def option_changes(base, head):
  """Returns the option lines for the summary: flipped defaults, added options and removed options."""
  before = option_defaults(base)
  after = option_defaults(head)
  changes = []
  for name in sorted(set(before) | set(after)):
    if name not in before:
      changes.append("added `%s` (default `%s`)" % (name, after[name]))
    elif name not in after:
      changes.append("removed `%s`" % name)
    elif before[name] != after[name]:
      changes.append("default of `%s`: `%s` to `%s`" % (name, before[name], after[name]))
  return changes


def main():
  base, head = ci_common.parse_range(__doc__.splitlines()[0])
  changes = ci_common.changed_files(base, head)
  paths = {new for _, _, new in changes} | {old for _, old, _ in changes}

  src_files = sorted(p for p in paths if p.startswith("src/"))
  options = option_changes(base, head) if OPTIONS_MD in paths else []
  api_headers = [p for p in API_HEADERS if p in paths]

  md = ["### Changelogs", ""]
  failed = False

  if (src_files or options) and CHANGELOG not in paths:
    reasons = []
    if options:
      reasons.append("changes %d option%s" % (len(options), "" if len(options) == 1 else "s"))
    if src_files:
      reasons.append("changes %d file%s in src/" % (len(src_files), "" if len(src_files) == 1 else "s"))
    message = ("This pull request %s and does not touch %s. A major change (a feature, an option added, removed "
               "or flipped, a measured performance change, an API change, a behaviour change users can see) "
               "needs an entry there. Ignore this for a refactor or an internal fix." %
               (" and ".join(reasons), CHANGELOG))
    ci_common.annotate("warning", message, title="Changelog")
    md.append("**Warning:** " + message)
  elif src_files or options:
    md.append("%s is updated." % CHANGELOG)
  else:
    md.append("Nothing in src/ or the options changed, so no %s entry is needed." % CHANGELOG)

  if options:
    md += ["", "Option changes from RtxOptions.md:", ""] + ["- " + c for c in options]

  if api_headers and API_CHANGELOG not in paths:
    failed = True
    for header in api_headers:
      ci_common.annotate("error", "The Remix API header changed and %s did not. Add a dated entry there, and "
                         "update docs/RemixApi.md when the change needs it." % API_CHANGELOG,
                         path=header, title="Remix API changelog")
    md += ["", "**Error:** %s changed without an entry in %s." %
           (", ".join("`%s`" % h for h in api_headers), API_CHANGELOG)]
  elif api_headers:
    md += ["", "The Remix API headers changed and %s is updated." % API_CHANGELOG]

  ci_common.summary("\n".join(md))
  return 1 if failed else 0


if __name__ == "__main__":
  sys.exit(main())
