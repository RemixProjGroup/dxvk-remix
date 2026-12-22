#!/usr/bin/env python3
"""Fails when a pull request commit carries an AI attribution line or an author or committer email that is not allowed.

Usage, from the repository root:
  python scripts/ci/check_commits.py --base origin/dev --head HEAD

It checks every commit between the merge base and the head, merges included. Allowed emails are GitHub noreply
addresses, and @nvidia.com addresses, which commits cherry-picked from upstream dxvk-remix keep. See docs/CONTRIBUTING.md,
Pull request checks, for how to fix a failure.
"""

import re
import sys

import ci_common

AI_NAMES = (r"(claude|anthropic|openai|chatgpt|gpt-?\d|copilot|gemini|codex|cursor|devin|aider|codeium|windsurf|"
            r"tabnine|codewhisperer|amazon q)\b")

# Each pattern matches one line of a commit message.
AI_LINE_PATTERNS = [
  re.compile(r"^\s*co-authored-by:.*\b" + AI_NAMES, re.I),
  re.compile(r"generated (with|by|using)\b.{0,40}\b" + AI_NAMES, re.I),
  re.compile(r"\U0001F916\s*generated", re.I),
  re.compile(r"noreply@anthropic\.com", re.I),
]

NOREPLY_RE = re.compile(r"([0-9]+\+)?[^@\s]+@users\.noreply\.github\.com", re.I)

# GitHub commits web merges and web edits as GitHub <noreply@github.com>.
GITHUB_WEB_EMAIL = "noreply@github.com"

# Commits cherry-picked from upstream dxvk-remix keep their NVIDIA authors and committers.
UPSTREAM_DOMAIN = "@nvidia.com"


def email_allowed(email):
  email = email.lower()
  return bool(NOREPLY_RE.fullmatch(email)) or email == GITHUB_WEB_EMAIL or email.endswith(UPSTREAM_DOMAIN)


def load_commits(base, head):
  fmt = "%H%x00%an%x00%ae%x00%cn%x00%ce%x00%B%x1e"
  out = ci_common.git_text("log", "--format=" + fmt, "%s..%s" % (base, head))
  commits = []
  for record in out.split("\x1e"):
    record = record.lstrip("\n")
    if not record:
      continue
    sha, an, ae, cn, ce, body = record.split("\x00", 5)
    commits.append({"sha": sha, "author": (an, ae), "committer": (cn, ce), "body": body})
  return commits


def check_commit(commit):
  """Returns the problems found in one commit, as sentences."""
  problems = []
  for line in commit["body"].splitlines():
    if any(p.search(line) for p in AI_LINE_PATTERNS):
      problems.append("The message has an AI attribution line: `%s`." % line.strip())
  for role in ("author", "committer"):
    name, email = commit[role]
    if not email_allowed(email):
      problems.append("The %s email `%s` (%s) is not a GitHub noreply address or an @nvidia.com address." %
                      (role, email, name))
  return problems


def main():
  base, head = ci_common.parse_range(__doc__.splitlines()[0])
  commits = load_commits(base, head)
  rows = []
  failed = 0
  for c in commits:
    problems = check_commit(c)
    subject = c["body"].splitlines()[0] if c["body"] else ""
    if problems:
      failed += 1
      for p in problems:
        ci_common.annotate("error", "%s %s" % (c["sha"][:10], p), title="Commit hygiene")
    rows.append("| `%s` | %s | %s |" % (c["sha"][:10], subject.replace("|", "\\|"),
                                      "<br>".join(problems) if problems else "ok"))

  md = ["### Commit hygiene", ""]
  if not commits:
    md.append("No commits between the merge base and the head.")
  else:
    md += ["| Commit | Subject | Result |", "| :-- | :-- | :-- |"] + rows
    if failed:
      md += ["", "%d of %d commits fail. See docs/CONTRIBUTING.md, Pull request checks, for the fix." %
             (failed, len(commits))]
  ci_common.summary("\n".join(md))
  return 1 if failed else 0


if __name__ == "__main__":
  sys.exit(main())
