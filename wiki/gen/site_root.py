"""Writes the front page (index.html) and sitemap.xml at the root of the gh-pages branch.

    python wiki/gen/site_root.py <gh-pages checkout>

mike's own front page is an empty redirect to the default version. Search engines find nothing on it, so this one
says what Remix Plus is and links to the docs. The sitemap lists the front page and the release docs under their
`latest` address. The Pages workflow runs this after every deploy.
"""

import re
import sys
from html import escape
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]

TITLE = "Remix Plus: RTX Remix fork for path tracing in modern and classic games"
DESCRIPTION = (
    "Remix Plus is a free, open source community fork of NVIDIA RTX Remix (dxvk-remix) that enables path tracing in "
    "modern and classic games, with a physically based sky, faster scenes and a larger Remix API."
)

PAGE = """<!DOCTYPE html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>{title}</title>
  <meta name="description" content="{description}">
  <link rel="canonical" href="{site}">
  <meta property="og:type" content="website">
  <meta property="og:site_name" content="Remix Plus">
  <meta property="og:title" content="{title}">
  <meta property="og:description" content="{description}">
  <meta property="og:url" content="{site}">
  <style>
    :root {{ color-scheme: light dark; --text: #1d2520; --soft: #4c5a51; --page: #fff; --line: #d4ddd7; --link: #1b6e35; }}
    @media (prefers-color-scheme: dark) {{
      :root {{ --text: #e4ebe6; --soft: #a9b7ae; --page: #161b18; --line: #35403a; --link: #7bd396; }}
    }}
    body {{ margin: 0; background: var(--page); color: var(--text); font: 1.0625rem/1.6 system-ui, sans-serif; }}
    main {{ max-width: 42rem; margin: 0 auto; padding: 3rem 1.25rem; }}
    h1 {{ font-size: 2.25rem; line-height: 1.2; margin: 0 0 .75rem; }}
    h2 {{ font-size: 1.25rem; margin: 2.25rem 0 .5rem; }}
    a {{ color: var(--link); }}
    li {{ margin: .35rem 0; }}
    footer {{ margin-top: 3rem; padding-top: 1rem; border-top: 1px solid var(--line); color: var(--soft); font-size: .9375rem; }}
  </style>
</head>
<body>
  <main>
    <h1>Remix Plus</h1>
    <p>Remix Plus is a community fork of the NVIDIA RTX Remix runtime,
      <a href="https://github.com/NVIDIAGameWorks/dxvk-remix">dxvk-remix</a>. It enables path tracing
      in modern and classic games. It is free and open source.</p>
    <p><a href="{docs}">Read the docs</a> or <a href="{repo}/releases">download the latest release</a>.</p>

    <h2>What it adds to RTX Remix</h2>
    <ul>
      <li>A physically based sky with clouds, haze and weather presets</li>
      <li>HDR10 output, color grading presets and faster indirect light</li>
      <li>Scenes that are kept between frames, so more games run well</li>
      <li>A larger Remix API, also for Direct3D 11 games</li>
      <li>Fixes for AMD and Intel graphics cards, Linux and Proton</li>
    </ul>

    <h2>Where to start</h2>
    <ul>
      <li><a href="{docs}players/install/">Install Remix Plus</a></li>
      <li><a href="{docs}players/supported-setups/">Supported games and setups</a></li>
      <li><a href="{docs}modders/">Make a mod</a></li>
      <li><a href="{docs}api/">Use the Remix API</a></li>
      <li><a href="{repo}">Source code on GitHub</a></li>
    </ul>

    <footer>Remix Plus is not affiliated with, endorsed by or supported by NVIDIA.</footer>
  </main>
</body>
</html>
"""


def setting(name):
    """A plain `name: value` line of mkdocs.yml."""
    match = re.search(rf"^{name}:\s*(\S+)\s*$", (REPO_ROOT / "mkdocs.yml").read_text(encoding="utf-8"), re.M)
    if match is None:
        sys.exit(f"mkdocs.yml has no {name}")
    return match.group(1)


def page_paths(sitemap):
    """The pages a version's sitemap lists, relative to that version. Each address ends in <version>/<page>/."""
    paths = []
    for url in re.findall(r"<loc>([^<]+)</loc>", sitemap):
        match = re.search(r"/(?:latest|dev|\d+(?:\.\d+)+)/(.*)$", url)
        if match is None:
            sys.exit(f"no docs version in the sitemap address {url}")
        paths.append(match.group(1))
    return paths


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    out = Path(sys.argv[1])
    site = setting("site_url").rstrip("/") + "/"
    repo = setting("repo_url").rstrip("/")
    # Before the first release there is no "latest".
    version = "latest" if (out / "latest" / "index.html").is_file() else "dev"
    docs = f"{site}{version}/"

    urls = [site]
    if version == "latest":
        urls += [docs + path for path in page_paths((out / version / "sitemap.xml").read_text(encoding="utf-8"))]

    page = PAGE.format(title=escape(TITLE), description=escape(DESCRIPTION), site=site, docs=docs, repo=repo)
    entries = "".join(f"  <url><loc>{url}</loc></url>\n" for url in urls)
    sitemap = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n' + entries + "</urlset>\n"
    )
    (out / "index.html").write_text(page, encoding="utf-8", newline="\n")
    (out / "sitemap.xml").write_text(sitemap, encoding="utf-8", newline="\n")
    print(f"front page -> {docs}, sitemap with {len(urls)} pages")


if __name__ == "__main__":
    main()
