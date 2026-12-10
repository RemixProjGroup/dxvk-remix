#!/usr/bin/env python3
"""Tests the commit rules of check_commits.py on made-up commits. Run: python scripts/ci/test_check_commits.py"""

import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import check_commits  # noqa: E402

NOREPLY = ("Kim2091", "62084776+Kim2091@users.noreply.github.com")
NVIDIA = ("Upstream Author", "someone@nvidia.com")


def commit(body="Fix a thing\n", author=NOREPLY, committer=NOREPLY):
  return {"sha": "0" * 40, "author": author, "committer": committer, "body": body}


class EmailTests(unittest.TestCase):
  def test_noreply_passes(self):
    self.assertEqual(check_commits.check_commit(commit()), [])

  def test_github_web_committer_passes(self):
    self.assertEqual(check_commits.check_commit(commit(committer=("GitHub", "noreply@github.com"))), [])

  def test_cherry_picked_upstream_author_passes(self):
    self.assertEqual(check_commits.check_commit(commit(author=NVIDIA)), [])
    self.assertEqual(check_commits.check_commit(commit(author=NVIDIA, committer=NVIDIA)), [])
    self.assertEqual(check_commits.check_commit(commit(author=("Upstream Author", "Someone@NVIDIA.com"))), [])

  def test_personal_email_fails(self):
    problems = check_commits.check_commit(commit(author=("Someone", "someone@example.com")))
    self.assertEqual(len(problems), 1)
    self.assertIn("author email", problems[0])

  def test_lookalike_domains_fail(self):
    for email in ("someone@nvidia.com.example.org", "someone@notnvidia.com", "someone@users.noreply.github.com.evil"):
      self.assertEqual(len(check_commits.check_commit(commit(committer=("X", email)))), 1, email)


class AttributionTests(unittest.TestCase):
  def test_ai_trailers_fail(self):
    for line in ("Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>",
                 "Co-authored-by: Copilot <198982749+Copilot@users.noreply.github.com>",
                 "\U0001F916 Generated with [Claude Code](https://claude.com/claude-code)",
                 "Generated with ChatGPT"):
      self.assertEqual(len(check_commits.check_commit(commit("Fix a thing\n\n%s\n" % line))), 1, line)

  def test_ai_trailer_fails_on_upstream_commit_too(self):
    body = "Fix a thing\n\nCo-Authored-By: Claude <noreply@anthropic.com>\n"
    self.assertEqual(len(check_commits.check_commit(commit(body, author=NVIDIA, committer=NVIDIA))), 1)

  def test_human_co_author_passes(self):
    body = "Fix a thing\n\nCo-authored-by: Jane Cursorini <1+jane@users.noreply.github.com>\n"
    self.assertEqual(check_commits.check_commit(commit(body)), [])


if __name__ == "__main__":
  unittest.main()
