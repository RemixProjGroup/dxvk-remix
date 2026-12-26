# Contributing to Remix Plus

Remix Plus is a hard fork of NVIDIA [`dxvk-remix`](https://github.com/NVIDIAGameWorks/dxvk-remix). The runtime has an API-neutral scene interface fed by the D3D9 frontend and by Remix API hosts.

**The rules are in [`AGENTS.md`](../AGENTS.md).** Read it before changing anything: working rules, upstream policy, git rules, the changelog rule, code style, RTX options, graphics presets, and documentation. This page covers setup and building only.

## Getting the code

Clone with submodules:

```
git clone --recursive <repo-url>
```

If you forgot `--recursive`, or you made a new `git worktree`, run `git submodule update --init --recursive` inside it. Worktrees do not get submodules on their own, and meson then fails on missing files under `submodules/`.

## Building

Remix Plus builds on Windows with MSVC, Meson and Ninja. A cold build takes 10-15 minutes; incremental builds take 1-3 minutes. To build on Linux, see [`documentation/Linux.md`](../documentation/Linux.md).

### Requirements

- Windows 10 or 11
- Visual Studio 2026 (VS 18) or its Build Tools, with the "Desktop development with C++" workload (x64 C++ tools). `scripts/build.ps1` prefers VS 18 and falls back to VS 2022 or 2019. A build dir keeps the toolchain it was configured with; after switching toolchains, build with `-Clean`.
- For the bridge: Visual Studio 2019 or 2022 with the C++ tools. `bridge/scripts/build.ps1` does not use VS 18 yet.
- [Windows SDK 10.0.19041.0](https://developer.microsoft.com/en-us/windows/downloads/sdk-archive/)
- [Meson 1.8.2+](https://mesonbuild.com/) and Ninja, for example `pip install --user meson ninja`. `scripts/build.ps1` finds a user-site install that is not on `PATH`.
- [Vulkan SDK 1.4.313.2+](https://vulkan.lunarg.com/sdk/home#windows)
- [Python 3.9+](https://www.python.org/downloads/) (not the Microsoft Store version)
- [DirectX Runtime](https://www.microsoft.com/en-us/download/details.aspx?id=35)

Only x64 is supported. The first configure downloads the prebuilt dependencies in `packman-external.xml` into `external/`, so it needs internet access.

### First-time setup

PowerShell needs to allow local scripts. Run once in an elevated PowerShell:

```powershell
Set-ExecutionPolicy -ExecutionPolicy RemoteSigned
```

### Build

From the project root, in PowerShell:

```powershell
.\scripts\build.ps1
```

This builds the release flavor into `_Comp64Release/` and installs the runtime and its support DLLs to `_output/`. Use `-Flavor debug` or `-Flavor debugoptimized` for the instrumented flavors, `-Clean` to wipe the build dir first, and `-EnableTracy` to enable the Tracy profiler.

Useful meson options, passed with `-MesonArgs` (for example `.\scripts\build.ps1 -MesonArgs '-Denable_d3d11=true','-Denable_dxgi=true'`):

| Option | Default | Effect |
|---|---|---|
| `enable_d3d11`, `enable_dxgi` | false | Build DXVK's D3D11 and DXGI modules. Remix API hosts that render with D3D11 (`RegisterD3D11Device`, `RenderD3D11`) need both. |
| `enable_d3d9_frontend` | true | False builds the API-only module: D3D9 draws are rasterized only and the Remix API is the only way into the path tracer. `-ApiOnly` builds this as a compile check. |
| `release_build` | true | No local paths in the binary, no PDB, EXP or LIB installed, and an extra SPIR-V optimization pass. Set it false for a development build with symbols. |
| `build_tag` | `dev` | A build name printed once at startup as `Build: <tag>` in `remix-dxvk.log`. Empty prints nothing. |
| `enable_tracy` | false | Tracy profiler support (`-EnableTracy` sets it). |

Changing an option on an existing build dir reconfigures it; `-Clean` starts over.

The build has known traps: the toolchain is fixed per build dir, the job count must fit the RAM (`build.ps1` picks one job per 4 GB, at most the CPU count and 16), and a shader change can need a second build before `d3d9.dll` relinks. The [`rtx-build` skill](../.claude/skills/rtx-build/SKILL.md) describes each one and its fix.

The bridge builds separately with `.\bridge\scripts\build.ps1` (see the [`bridge-build` skill](../.claude/skills/bridge-build/SKILL.md)).

### Deploying

Copy the whole of `_output/`, not just `d3d9.dll`: into the game's `.trex` folder for a 32-bit game that runs through the bridge, or next to the game's executable for a 64-bit game. `d3d9.dll` imports dozens of DLLs that ship beside it, and their names and versions change between builds. A partial copy fails to load without a crash. The [`deploy-and-test-game` skill](../.agents/skills/deploy-and-test-game/SKILL.md) covers deploying through `gametargets.conf` (copy `gametargets.example.conf` and edit the paths).

### When dependencies change

If a dependency path changes (new Vulkan SDK, etc.), run `meson --reconfigure` inside the build folder. If meson itself was upgraded, rebuild with `-Clean`.

### Profiling

Tracy profiling is supported. Build with `-EnableTracy`, then connect [Tracy v0.8.7](https://github.com/wolfpld/tracy/releases/download/v0.8/Tracy-0.8.7z) to a running session.

## Commits

- Name branches as [`BRANCHING.md`](BRANCHING.md) says.
- Each commit is a self-contained step. The first line is a short summary in present tense. The body explains why; the diff shows what.
- Match the prefix style of recent commits (`git log --oneline`).
- Add a [`CHANGELOG.md`](CHANGELOG.md) entry in the same commit for every major change (see `AGENTS.md`, Changelog).
- Build clean before you merge: exit code 0 and zero compile errors.

## Pull request checks

Every pull request into `dev`, `main` or a `release/` branch runs these checks in GitHub Actions. Each one writes its result to the run's summary page, and failures point at the file or commit. Every check except the build runs locally too, from the repository root, with Python 3 and no extra packages. For the scripts in `scripts/ci/`, pass the branch you will merge into as `--base` (default `origin/dev`); they compare against the merge base.

| Check | Workflow, job | Fails or warns |
|---|---|---|
| Build and unit tests | `build.yml`, `build-windows` | Fails |
| Shader compile time (lavapipe) | `build.yml`, `shader-compile-time` | Fails |
| Generated docs | `pr-checks.yml`, `generated-docs` | Fails |
| Changelog | `pr-checks.yml`, `changelog` | Warns |
| Remix API changelog | `pr-checks.yml`, `changelog` | Fails |
| Line endings | `pr-checks.yml`, `hygiene` | Fails |
| Commit messages and emails | `pr-checks.yml`, `hygiene` | Fails |

### Build and unit tests

The Windows job builds the runtime and then runs the unit tests (`tests/rtx/unit/`) of each flavour with `meson test`. For a pull request it builds the release flavour, which ships and whose shaders the compile time check measures, and debugoptimized, which keeps the asserts. Pushes to `dev`, `main` and `release/` branches, published releases and manual runs also build debug. A new push to a pull request cancels the pull request's older runs. Builds keep the shader cache of `compile_shaders.py` in the GitHub Actions cache: pushes to `dev` save it and every build restores the newest one, so only shaders whose sources changed since are compiled. The job log's `shader cache: N restored, M stored` line shows how much it reused. A failing test prints its output in the job log, and the full `testlog.txt` is in the `build-logs-*` artifact. A test that crashes (exit code `0xC0000005` and similar) prints nothing about where it stopped, so after a failed test step the job runs each crashed test again under the Windows console debugger (`scripts/ci/show_crashed_tests.py`) and prints its exception and call stack in the step "Show where crashed unit tests stopped". The hosted runner has no GPU, so the job installs the Vulkan loader (`vulkan-1.dll`, from LunarG's runtime components, version and hash pinned in `build.yml`) for the tests that link the runtime. No unit test creates a Vulkan device, and a test that needs one cannot run in this job. To reproduce it, run the test locally as the [`run-unit-tests` skill](../.agents/skills/run-unit-tests/SKILL.md) describes.

### Shader compile time

After the build, a Linux job takes the `.spv` files of the release build and those of the newest `dev` build the pull request is based on, and measures the cold pipeline compile time of the compute and ray tracing shaders whose code changed with `scripts/measure_shader_compile.py` on Mesa lavapipe, a Vulkan driver that runs on the CPU. A new field in a constant buffer that every shader includes changes over 600 `.spv` files, which lavapipe needs about a day for, so the job stops after 45 minutes and measures the most grown shader of each family first. It skips shaders that differ only in constants, offsets or names, says how many it did not reach, and fails when one of those has over 5 % more instructions. The table is on the run's summary page. The job fails when a pipeline fails to compile or goes over a budget: a pipeline more than 20 % or 2 s slower than the base, whichever is larger, or the total over the measured pipelines more than 10 % or 2 s slower, whichever is larger. The 30 s limit for one pipeline applies to the GPU run only. The budgets and how to bring a shader's compile time down are in the `shader-compile-time` skill (`.agents/skills/shader-compile-time/SKILL.md`). Lavapipe is much slower than a GPU driver and only catches large regressions. Lavapipe has no shader execution reordering or opacity micromaps, so it cannot compile the shaders that need them. Their instruction counts are compared instead, with the same 5 % limit.

Maintainers can also measure every shader on an NVIDIA GPU: apply the `run-gpu-checks` label to the pull request, or start the Shader compile time (GPU) workflow by hand. That runs on a self-hosted runner, set up as [`ci-gpu-runner.md`](ci-gpu-runner.md) describes.

### Generated docs

`RtxOptions.md`, the Remix Logic catalogue (`src/ogn/remix-logic-catalogue.json`) and `RemixApiSurface.md` are generated from the source and must match it. The job fails when regenerating any of them gives a different file. To fix it, regenerate and commit the result:

```
python scripts/gen_rtx_options_md.py
python scripts/gen_logic_catalogue.py
python scripts-common/generate_remix_api_md.py
```

The first two need the `include/vulkan`, `nrc`, `nrd` and `numos` submodules (`git submodule update --init include/vulkan submodules/nrc submodules/nrd submodules/numos`), not a build. `--check` on either script tells you whether its file is current without writing it. The catalogue check also fails when an option's entry in the catalogue's tables does not match the source; the error names the option.

### Changelog

The job warns, without failing, when the pull request changes `src/` or an option in `RtxOptions.md` (adds or removes one, or changes a default) and does not touch `docs/CHANGELOG.md`. The summary lists the option changes it found. If the change is major (see `AGENTS.md`, Changelog), add the entry. A refactor or an internal fix needs none, and the warning can be ignored.

Locally: `python scripts/ci/check_changelog.py --base origin/dev`.

### Remix API changelog

The job fails when `public/include/remix/remix_c.h` or `public/include/remix/remix.h` changes and `documentation/RemixApiChangelog.md` does not. Add a dated entry there, and update `docs/RemixApi.md` when the change needs it (see `AGENTS.md`, API Documentation). A header change that does not change the API, such as a comment fix, still gets a `Fixed` or `Changed` line.

### Line endings

The job fails when a changed file's committed line endings differ from the base branch's: a CRLF file must stay CRLF and an LF file must stay LF. Mixed line endings in a file that was consistent also fail. New files, binary files and files that are already mixed on the base branch are not checked. The usual cause is an editor or a tool such as `sed -i` that rewrites every line ending. To fix it, convert the file back and commit:

```
python -c "import sys; p=sys.argv[1]; d=open(p,'rb').read().replace(b'\r\n',b'\n'); open(p,'wb').write(d.replace(b'\n',b'\r\n'))" <file>
```

That makes the file CRLF. For an LF file, drop the second `replace`. Locally: `python scripts/ci/check_line_endings.py --base origin/dev`.

### Commit messages and emails

The job fails when a commit in the pull request has:

- an AI attribution line, such as a `Co-Authored-By:` line that names an AI tool or model, or a "Generated with ..." line that names one;
- an author or committer email that is not a GitHub noreply address (`<id>+<user>@users.noreply.github.com`, or `noreply@github.com` for commits GitHub makes itself). Addresses ending in `@nvidia.com` are allowed too, as commits cherry-picked from upstream dxvk-remix keep their NVIDIA authors. The AI attribution rule applies to those commits as well.

Your noreply address is under GitHub, Settings, Emails. Set it with `git config user.email <address>`. To fix commits that are already made, rewrite them on your branch: `git rebase -i <base>` with `edit` on each commit, then `git commit --amend --reset-author` and the message fixed, then `git rebase --continue`. The rules forbid force pushes, so push the rewritten commits to a new branch and open the pull request from it. Credit for human co-authors stays.

Locally: `python scripts/ci/check_commits.py --base origin/dev`. The check's own tests run with `python scripts/ci/test_check_commits.py`.

## Bug reports

Bugs in Remix Plus go in this repo's issue tracker. Bugs in the broader RTX Remix toolkit belong in [NVIDIAGameWorks/rtx-remix](https://github.com/NVIDIAGameWorks/rtx-remix/issues).

## Credits

Remix Plus stands on:

- [DXVK](https://github.com/doitsujin/dxvk), the D3D9 to Vulkan translation layer this project descends from.
- [NVIDIA `dxvk-remix`](https://github.com/NVIDIAGameWorks/dxvk-remix), the path-traced remastering fork of DXVK (MIT, see `LICENSE-MIT`).
- The gmod-rtx community fork, where many of the Remix SDK API extensions originated.
