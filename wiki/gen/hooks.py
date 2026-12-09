"""MkDocs hooks for the Remix Plus site (listed under `hooks:` in mkdocs.yml).

The site is built from the repository as it is. The wiki's own pages live in
`wiki/` (the docs_dir), and the existing feature documents stay where they
are, so README links and code comments that point at them keep working:

1. Mounting. Every Markdown file under `documentation/`, every image under
   `documentation/` and `docs/`, and every other repository Markdown file
   that the nav names (for example `docs/CHANGELOG.md` or `RtxOptions.md`) is
   added to the site at its repository path. The Remix Logic component pages in
   `documentation/components/` stay out of the nav; the nav lists only their
   generated index, `documentation/components/index.md`.

2. Links. Pages are written for GitHub: a link is relative to the file's
   place in the repository. At build time each relative link is resolved
   against the page's repository path (a link starting with "/" against the
   repository root, as GitHub does). A link to a page or image on the site
   becomes a link to that page. A link to any other repository file or folder
   (source code, scripts, a plan in docs/) becomes a link to it on GitHub. A
   link to a path that does not exist is left alone, so `mkdocs build
   --strict` fails on it.

3. Edit links. The "edit this page" button opens the file at its repository
   path, for wiki pages and mounted documents alike. Generated pages
   (`RtxOptions.md`, `RemixApiSurface.md`, `documentation/components/*`) have
   no edit link: they are regenerated from the code, not edited.
"""

import os
import posixpath
import re

from mkdocs.structure.files import File, InclusionLevel

IMAGE_EXTS = (".png", ".jpg", ".jpeg", ".gif", ".svg", ".webp")
COMPONENTS_DIR = "documentation/components"
# Pages generated from the code; they get no "edit this page" link.
GENERATED_PAGES = {"RtxOptions.md", "RemixApiSurface.md"}
# Folders that never hold site pages; skipped when looking for link targets.
SKIP_DIRS = {".git", ".venv", "site", "node_modules"}

# repository path -> site path (src_uri), and the reverse.
_repo_to_site = {}
_site_to_repo = {}
_repo_root = ""
_docs_prefix = ""
_github_base = ""


def _nav_paths(nav):
    """Yields every page path named in the nav config."""
    if isinstance(nav, str):
        if not re.match(r"^[a-z][a-z0-9+.-]*:", nav):
            yield nav
    elif isinstance(nav, list):
        for item in nav:
            yield from _nav_paths(item)
    elif isinstance(nav, dict):
        for value in nav.values():
            yield from _nav_paths(value)


def _register(repo_path, site_path):
    _repo_to_site[repo_path] = site_path
    _site_to_repo[site_path] = repo_path


def _mount(files, config, repo_path, inclusion=InclusionLevel.UNDEFINED):
    if files.get_file_from_path(repo_path) is not None:
        return
    f = File(repo_path, _repo_root, config["site_dir"], config["use_directory_urls"], inclusion=inclusion)
    generated = repo_path in GENERATED_PAGES or posixpath.dirname(repo_path) == COMPONENTS_DIR
    f.edit_uri = None if generated else repo_path
    files.append(f)
    _register(repo_path, repo_path)


def on_files(files, config):
    global _repo_root, _docs_prefix, _github_base
    _repo_to_site.clear()
    _site_to_repo.clear()
    _repo_root = os.path.dirname(os.path.abspath(config.config_file_path))
    _docs_prefix = posixpath.relpath(config["docs_dir"].replace(os.sep, "/"), _repo_root.replace(os.sep, "/"))
    _github_base = "{}/{{kind}}/{}/".format(config["repo_url"].rstrip("/"), config["extra"].get("source_branch", "main"))

    # The wiki's own pages: site path "players/install.md" is repo path "wiki/players/install.md".
    for f in list(files):
        repo_path = posixpath.join(_docs_prefix, f.src_uri)
        f.edit_uri = repo_path
        _register(repo_path, f.src_uri)

    # Feature documents and images.
    for top in ("documentation", "docs"):
        for dirpath, dirnames, filenames in os.walk(os.path.join(_repo_root, top)):
            dirnames[:] = sorted(d for d in dirnames if d not in SKIP_DIRS and d != "archive")
            rel_dir = posixpath.relpath(dirpath.replace(os.sep, "/"), _repo_root.replace(os.sep, "/"))
            for name in sorted(filenames):
                repo_path = posixpath.join(rel_dir, name)
                lower = name.lower()
                if lower.endswith(IMAGE_EXTS):
                    _mount(files, config, repo_path)
                elif lower.endswith(".md") and top == "documentation":
                    inclusion = InclusionLevel.UNDEFINED
                    if rel_dir == COMPONENTS_DIR and name != "index.md":
                        inclusion = InclusionLevel.NOT_IN_NAV
                    _mount(files, config, repo_path, inclusion)

    # Any other repository page the nav names (docs/*.md, RtxOptions.md, ...).
    for path in _nav_paths(config["nav"] or []):
        if path in _site_to_repo or files.get_file_from_path(path) is not None:
            continue
        if os.path.isfile(os.path.join(_repo_root, path)):
            _mount(files, config, path)

    return files


_FENCE = re.compile(r"^\s*(```|~~~)")
_INLINE = re.compile(r"(!?\[(?:[^\[\]]|\[[^\[\]]*\])*\]\()(<?)([^()\s<>]+)(>?)(\s+\"[^\"]*\")?\)")
_REFDEF = re.compile(r"^(\s{0,3}\[[^\]]+\]:\s*)(\S+)")


def _rewrite_target(target, page_repo_path, page_site_path):
    if re.match(r"^[a-zA-Z][a-zA-Z0-9+.-]*:", target) or target.startswith(("#", "//")):
        return target
    path, sep, anchor = target.partition("#")
    if not path:
        return target
    if path.startswith("/"):
        resolved = posixpath.normpath(path.lstrip("/"))
    else:
        resolved = posixpath.normpath(posixpath.join(posixpath.dirname(page_repo_path), path))
    if resolved.startswith(".."):
        return target
    site = _repo_to_site.get(resolved)
    if site is not None:
        rel = posixpath.relpath(site, posixpath.dirname(page_site_path) or ".")
        return rel + sep + anchor
    abs_path = os.path.join(_repo_root, resolved)
    if os.path.isdir(abs_path):
        return _github_base.format(kind="tree") + resolved + sep + anchor
    if os.path.isfile(abs_path):
        return _github_base.format(kind="blob") + resolved + sep + anchor
    return target  # Broken: left for MkDocs to report.


def on_page_markdown(markdown, page, config, files):
    site_path = page.file.src_uri
    repo_path = _site_to_repo.get(site_path)
    if repo_path is None:
        return markdown
    out = []
    fence = None
    for line in markdown.split("\n"):
        m = _FENCE.match(line)
        if m:
            if fence is None:
                fence = m.group(1)
            elif m.group(1) == fence:
                fence = None
            out.append(line)
            continue
        if fence is not None:
            out.append(line)
            continue
        line = _INLINE.sub(
            lambda mm: mm.group(1) + mm.group(2) + _rewrite_target(mm.group(3), repo_path, site_path)
            + mm.group(4) + (mm.group(5) or "") + ")",
            line,
        )
        line = _REFDEF.sub(lambda mm: mm.group(1) + _rewrite_target(mm.group(2), repo_path, site_path), line)
        out.append(line)
    return "\n".join(out)
