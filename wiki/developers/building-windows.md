# Building on Windows

Windows with MSVC is the main build and the one releases come from. The step-by-step setup is in
[Getting started](../../docs/CONTRIBUTING.md) and the README's
[Build from source](../../README.md#build-from-source). This page is the reference for the scripts and options.

## Requirements

In short: Windows 10 or 11, Visual Studio 2026 (VS 18) or its Build Tools with the x64 C++ tools (VS 2022 and 2019
also work), the Windows SDK, Meson and Ninja, the Vulkan SDK, CMake 3.30 or newer (for NRD), and Python 3.9 or newer
(not the Microsoft Store version). The exact versions are in the README. The bridge needs Visual Studio 2019, or 2022 with the "MSVC v142 - VS 2019 C++ x64/x86 build tools" component.

Clone with submodules (`git clone --recursive`), and run `git submodule update --init --recursive` in every new git
worktree: worktrees do not get submodules on their own. The first configure downloads the prebuilt dependencies listed
in `packman-external.xml` into `external/`, and NRD's pinned dependencies, so it needs internet access.

PowerShell must be allowed to run local scripts once: `Set-ExecutionPolicy -ExecutionPolicy RemoteSigned` in an
elevated PowerShell.

## The runtime: `scripts/build.ps1`

[`scripts/build.ps1`](../../scripts/build.ps1) finds Visual Studio with vswhere, sets up its environment, and runs meson
setup, compile and install in one shell. It stops on any error.

```powershell
.\scripts\build.ps1                          # release, in _Comp64Release, installed to _output
.\scripts\build.ps1 -Flavor debugoptimized   # or debug
.\scripts\build.ps1 -Dev                     # development build in _Comp64ReleaseDev
.\scripts\build.ps1 -Clean                   # wipe the build dir first
.\scripts\build.ps1 -MesonArgs '-Denable_d3d11=true','-Denable_dxgi=true'
```

| Parameter | Effect |
| :-- | :-- |
| `-Flavor release\|debug\|debugoptimized` | The meson build type. Default `release`. The build dir is `_Comp64<Flavor>`. |
| `-Clean` | Deletes the build dir first. |
| `-Jobs N` | Ninja jobs. The default picks one job per 4 GB of RAM, at most 16 and the number of logical CPUs. Lower it if a wide rebuild fails with C3859 or C1076 (no virtual memory for the precompiled header). |
| `-Dev` | A development build (`-Drelease_build=false`) in its own `_Comp64<Flavor>Dev` dir. Faster to build, keeps symbols, and its shaders skip the extra optimization pass, so they run slower: never take performance numbers from it. |
| `-BuildDir DIR` | Another build dir, relative to the repository root, to keep a second configuration. |
| `-MesonArgs '...','...'` | Extra meson options. They go to `meson setup` for a new dir and `meson configure` for an existing one. |
| `-ApiOnly` | Builds the runtime without the D3D9 frontend, with D3D11 and DXGI, in `_Comp64ApiOnly`. It only compiles and links, as a check: nothing is installed. |
| `-EnableTracy` | Builds with the [Tracy](https://github.com/wolfpld/tracy) profiler. Connect Tracy v0.8.7 to a running game. |
| `-RegCheck` | After the build, checks the register use of the hot compute shaders against a baseline and fails on a regression. Needs an NVIDIA GPU and `tools/regprobe/regprobe.exe`. |

What the script does for you:

- **It builds the shaders first.** It runs the `rtx_shaders` target in its own ninja run before the rest, so a shader
  change reaches `d3d9.dll` in one build.
- **It keeps the toolchain per build dir.** A build dir remembers the compiler it was configured with. If it does not
  match the Visual Studio the script found, the script stops and asks for `-Clean`, because building into it would fail
  with C1853 and could leave a stale `d3d9.dll`.
- **It finds Meson** in a `pip install --user` Scripts folder when Meson is not on `PATH`.
- **It checks the result.** It fails if `d3d9.dll` is missing after a successful build, and warns when `d3d9.dll` was
  not relinked.

The [`rtx-build` skill](../../.claude/skills/rtx-build/SKILL.md) lists the known build traps and their fixes.

### Shader cache

Compiled SPIR-V is kept in `%LOCALAPPDATA%\remix-shader-cache`, shared by every build dir and checkout, so a clean
build or a branch switch restores the shaders whose sources and tools did not change. The build prints
`shader cache: N restored, M stored`.

| Environment variable | Effect |
| :-- | :-- |
| `REMIX_SHADER_CACHE=0` | Turns the cache off. |
| `REMIX_SHADER_CACHE_DIR` | Moves it. |
| `REMIX_SHADER_CACHE_MAX_GB` | Caps its size (default 8 GB; the oldest entries are pruned). |
| `REMIX_SHADER_JOBS` | Shader compile threads. The default is one per 2 GB of RAM, at most the CPU count. |

## Meson options

From [`meson_options.txt`](../../meson_options.txt). Pass them with `-MesonArgs`.

| Option | Default | Effect |
| :-- | :-- | :-- |
| `enable_d3d11`, `enable_dxgi` | false | Build DXVK's D3D11 and DXGI modules. The D3D11 host path of the Remix API needs both. Release packages are built with them. |
| `enable_d3d9_frontend` | true | False builds the API-only runtime: D3D9 draws are only rasterized. |
| `release_build` | true | Leaves local paths out of the binary, installs no PDB, EXP or LIB, and adds a SPIR-V optimization pass. False is a development build. |
| `build_tag` | `dev` | Printed once at startup as `Build: <tag>` in `remix-dxvk.log`. Empty prints nothing. |
| `enable_tracy` | false | Tracy profiler support. |
| `enable_tests` | false | Also builds DXVK's test applications under `tests/` (D3D9, D3D11, DXGI, DXBC). The unit tests in `tests/rtx/unit/` do not need it. |

Changing an option on an existing build dir reconfigures it. After a new Vulkan SDK or another dependency path, run
`meson --reconfigure` in the build dir. After a Meson upgrade, build with `-Clean`.

## Release and development builds

| | Release (default) | Development (`-Dev`) |
| :-- | :-- | :-- |
| Local paths in the binary | No | Yes |
| PDB, EXP, LIB installed | No | Yes |
| Extra spirv-opt pass on the shaders | Yes | No: faster build, slower shaders |
| Use it for | Testing, measuring, releases | Iterating and debugging |

Both log the exact commit that was built. A `debug` or `debugoptimized` flavor is a separate choice from these two:
it sets the compiler's optimization and debug checks.

## The bridge

32-bit games need the bridge as well as the runtime. Build it with
[`bridge/scripts/build.ps1`](../../bridge/scripts/build.ps1):

```powershell
.\bridge\scripts\build.ps1                          # release, 32-bit client and 64-bit server
.\bridge\scripts\build.ps1 -Arch x86 -Clean         # x64, x86 or both
.\bridge\scripts\build.ps1 -Flavor debugoptimized
```

It needs Visual Studio 2019, or 2022 with the "MSVC v142 - VS 2019 C++ x64/x86 build tools" component (it does not use VS 18). The output goes to `bridge/_output/`: the client
`d3d9.dll` and the launcher at the top, and the 64-bit server in `.trex`. Copy the runtime's `_output/` into that
`.trex` folder for a full 32-bit install. Build the client, the server and the runtime from the same tree: the bridge
checks the API version, and its command stream changes between builds. The
[`bridge-build` skill](../../.claude/skills/bridge-build/SKILL.md) and the [bridge README](../../bridge/README.md) have
the details.

## Deploying to games

Always deploy the whole `_output/` folder, never only `d3d9.dll`. The runtime loads dozens of DLLs that ship beside
it, and their names and versions change between builds. A partial copy fails to load.

To install into games on every build, copy `gametargets.example.conf` to `gametargets.conf` and add a section per
game:

```ini
[MyGame]
outputdir: C:\Games\MyGame\.trex
workingdir: C:\Games\MyGame
commandline: MyGame.exe
```

`outputdir` is the folder next to the executable for a 64-bit game, or its `.trex` folder for a 32-bit game. `meson
install` then copies the runtime there as well as to `_output/`. Meson reads the file at configure time and
reconfigures when it changes. `gametargets.conf` is not committed. The
[`deploy-and-test-game` skill](../../.agents/skills/deploy-and-test-game/SKILL.md) walks through a deploy and a test
run.

## Regenerating the generated documents

Two documents are generated from the source and are never edited by hand. Regenerate them in the same commit as the
change that affects them.

| Document | Regenerate with | When |
| :-- | :-- | :-- |
| [`RtxOptions.md`](../../RtxOptions.md) | `python scripts/gen_rtx_options_md.py` | After adding or changing any `RTX_OPTION`. It needs the submodules and the `external/` folder, and does not run the game. `--check` fails when the file is out of date. |
| [`RemixApiSurface.md`](../../RemixApiSurface.md) | `scripts/regen-docs.ps1` from the repository root | After any change to `remix_c.h`. The script regenerates both documents. |

## Continuous integration

[Testing](testing.md#continuous-integration) describes what the `Build` workflow builds and uploads, and what it does
not run.
