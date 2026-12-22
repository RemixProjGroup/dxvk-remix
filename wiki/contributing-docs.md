# Writing the docs

This website and wiki are built from the repository with [MkDocs](https://www.mkdocs.org/) and
[Material for MkDocs](https://squidfunk.github.io/mkdocs-material/). A change to the code and the docs that describe
it go in the same pull request, so the site matches the runtime. The rules for which document to update are in
[the repository rules](../AGENTS.md#documentation).

## How it is organised

- `mkdocs.yml` (repository root): site settings and the navigation (`nav:`). A new page must be listed there, or the
  build fails.
- `wiki/`: the wiki's own pages (players, modding, features, Remix API, developers), and the home page.
- `documentation/`, `docs/` and the repository root: the existing documents stay where they are, so README links and
  code comments keep working. `wiki/gen/hooks.py` adds them to the site at their repository paths:
  - every Markdown file under `documentation/`, so a new feature document there must be added to the nav;
  - every image under `documentation/` and `docs/`;
  - any other repository Markdown file that the nav names, such as `docs/CHANGELOG.md` or `RtxOptions.md`. Plans and
    handoffs in `docs/` stay off the site unless the nav names them.
- The Remix Logic component pages in `documentation/components/` are generated from the code and stay out of the nav;
  the nav lists their index, `documentation/components/index.md`.

## Links

Write every link as it works on GitHub: relative to the file's place in the repository. A page in `wiki/players/`
links to `../../documentation/RemixConfig.md`, not to `../documentation/RemixConfig.md`. At build time:

- a link to a page or image on the site becomes a link to that page;
- a link to any other repository file or folder (source code, scripts, a plan) becomes a link to it on GitHub, on the
  branch the site version is built from (`main` for the release docs, `dev` for the dev docs);
- a link to a path that does not exist fails the build.

## Building the site

```bash
python -m venv .venv
.venv/bin/pip install -r wiki/requirements.txt
.venv/bin/mkdocs serve           # preview at http://127.0.0.1:8000, reloads on edits
.venv/bin/mkdocs build --strict  # the check that pull requests run
```

On Windows, use `.venv\Scripts\` instead of `.venv/bin/`.

To preview the dev docs banner, run `mkdocs serve` with the environment variable `DOCS_DEV=true`.

## Site versions and publishing

The site is versioned with [mike](https://github.com/jimporter/mike). Each version is a folder on the `gh-pages`
branch, and the version menu in the header switches between them:

- `dev`, built from the `dev` branch. Every page shows a banner saying that these are development docs.
- The release version, for example `2.0`, built from `main` and from release tags (`remix-plus-2.0.0` becomes `2.0`).
  It has the alias `latest`, which is the version the site opens on.

The `Pages` workflow (`.github/workflows/pages.yml`) runs the strict build on every pull request into `dev` or
`main`, and deploys nothing for them. A push to `dev` deploys the `dev` version; a push to `main` or a release tag
deploys the release version and moves `latest` to it. On `main` the version number comes from the newest release tag
on `main`.

Every deploy also writes the site's front page and `sitemap.xml` (`wiki/gen/site_root.py`), because the one mike makes is
only a redirect. Search engines are asked to skip the `dev` docs, and the release docs name their `latest` address as the
one to list, so a new release does not start from zero. To change the front page, edit the text in the script.

!!! note "Maintainers: turning on publishing"
    Nothing is published until a maintainer does this once:

    1. In the repository's **Settings > Pages**, set **Source** to "Deploy from a branch", branch `gh-pages`, folder
       `/ (root)`. The branch appears after the first deploy, so if it is not listed yet, set the variable first,
       let one deploy run, then come back.
    2. In **Settings > Secrets and variables > Actions > Variables**, add the repository variable `PAGES_PUBLISH`
       with the value `true`.

    Without `PAGES_PUBLISH`, every run only builds. The dev docs may publish from `dev` as soon as the variable is
    set. The release docs publish from `main`, so they appear with the next `dev` to `main` release.

## Keep these pages in step with releases

!!! warning "When the release zip changes, update the install pages"
    [Install](players/install.md) describes the files in the current release zip (Remix Plus v2.0.0: one zip with
    `game folder/d3d9.dll`, `game folder/.trex/`, `README.txt`, `remixplus-settings.conf`, `api/` and `licenses/`).
    `remixplus-settings.conf` comes from the [repository root](../remixplus-settings.conf); CI copies it into the
    package, so change it there.
    When a release changes that layout, the package names, or what the development builds contain, update
    [Install](players/install.md) in the same change, and check the pages that link to it:
    [Supported setups](players/supported-setups.md), [Troubleshooting](players/troubleshooting.md),
    [FAQ](players/faq.md), the [README](../README.md#install-players) and
    [`artifacts_readme.txt`](../artifacts_readme.txt).
