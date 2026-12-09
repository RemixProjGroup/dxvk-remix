# Linux: building and running Remix Plus

Remix Plus can be built on Linux and run there in games under Wine or Proton. This page covers what that means, how
to build, how to run the unit tests, how to run a game with the build, and how a Linux build differs from a Windows
(MSVC) build.

## What Linux support means

- **The output is a Windows DLL.** `scripts/build-linux.sh` cross-builds the same x64 `d3d9.dll` that
  `scripts/build.ps1` builds on Windows, with clang-cl, lld-link and the Microsoft CRT and Windows SDK files fetched by
  [xwin](https://github.com/Jake-Shadle/xwin). There is no native Linux library. Games load the DLL under Wine or
  Proton, as they load any Windows `d3d9.dll`.
- **Only the x64 runtime is built.** The 32-bit bridge (`bridge/`) is not built on Linux. 32-bit D3D9 games need a
  bridge built on Windows, with the Linux-built runtime in its `.trex` folder. The ARM64 targets are not built either.
- **The Windows-only build tools run through Wine.** slangc, glslangValidator, spirv-val, spirv-opt and nv_xxd are the
  same Windows binaries the Windows build uses, run by the wrappers in `scripts-common/wine-*.sh`. NRD is cross-built
  with the same clang-cl wrappers, while its shader tool (ShaderMake) and DXC run natively.
- **A Linux build is not a Windows build.** clang-cl and MSVC differ in warnings and in some floating-point results.
  See [Differences from MSVC builds](#differences-from-msvc-builds). Build on Windows too before a change goes to dev.

## Requirements

### Packages

Git, LLVM/clang 19 or newer (`clang-cl`, `lld-link`, `llvm-lib`, `llvm-rc`), a native C++ compiler, Meson, Ninja,
CMake 3.30 or newer, Python 3, Wine, curl or wget, and Rust/Cargo (for xwin).

```bash
# Arch Linux
sudo pacman -S --needed base-devel git clang lld llvm meson ninja cmake python wine rust curl

# Ubuntu/Debian (Ubuntu 24.04 ships Clang 18, so install the -19 packages and link the unversioned tool names)
sudo apt install build-essential git clang-19 lld-19 llvm-19 meson ninja-build cmake python3 wine wine64 cargo curl
sudo ln -sf /usr/lib/llvm-19/bin/clang /usr/bin/clang-cl
sudo ln -sf /usr/lib/llvm-19/bin/lld /usr/bin/lld-link
sudo ln -sf /usr/lib/llvm-19/bin/llvm-ar /usr/bin/llvm-lib
sudo ln -sf /usr/lib/llvm-19/bin/llvm-rc /usr/bin/llvm-rc
```

- The wrappers in `scripts-common/xwin/` run the first `clang-cl`, `lld-link` and `llvm-rc` on `PATH`, so instead of
  the links above you can put `/usr/lib/llvm-19/bin` (or any other LLVM install) first on `PATH`.
- The scripts call `wine`, `wineboot` and `wineserver`. On Debian and Ubuntu the `wine` package provides those
  commands; `wine64` alone may not. The build stops with a message if one is missing or the Wine prefix could not be
  created.
- If the distribution's CMake is older than 3.30, `pip install --user cmake` has a current one. If its Meson is old,
  `pip install --user meson ninja` installs the same versions the Windows build uses.

### The Microsoft CRT and Windows SDK (xwin)

Install xwin (`cargo install xwin`, or its prebuilt release binary) and fetch the files once. `--accept-license`
accepts Microsoft's license terms for these downloads (https://go.microsoft.com/fwlink/?LinkId=2086102), so read them
first.

```bash
xwin --accept-license splat --output "${XDG_CACHE_HOME:-$HOME/.cache}/xwin/dxvk-remix"
```

That path is the default. Set `DXVK_XWIN_ROOT` to use a splat somewhere else. The build checks for
`crt/include` and `sdk/include/um` below it and stops with the command above if they are missing. The wrappers add the
CRT and SDK include paths (`/imsvc`) and library paths (`/libpath`) to every compile and link.

### Code, submodules and prebuilt dependencies

```bash
git clone --recursive https://github.com/RemixProjGroup/dxvk-remix.git
cd dxvk-remix
git submodule update --init --recursive   # if you cloned without --recursive, and in every new git worktree
```

The first configure runs `scripts-common/update-deps.sh`, which has packman download the prebuilt dependencies in
`packman-external.xml` (USD, Slang, the SPIR-V tools and others, mostly Windows binaries) and link them into
`external/`. It needs internet access. Packman keeps the packages in `PM_PACKAGES_ROOT`, by default
`~/.cache/packman` (or `$XDG_CACHE_HOME/packman`). NRD's CMake project also downloads its pinned dependencies on the
first configure.

### Disk and memory

Rough sizes from one machine:

| What | Size |
| :-- | :-- |
| Build directory (release) | 9-10 GB |
| Packman cache | about 2 GB |
| Submodules | about 2 GB |
| Shader cache (`~/.cache/remix-shader-cache`) | up to 8 GB (the default cap) |
| xwin splat | about 0.6 GB |
| Wine prefix for the build tools | about 0.7 GB |

Each clang-cl job takes about 0.5-0.8 GB of RAM and each slangc under Wine about 0.7 GB. A 16 GB machine builds, but
slowly. Close the game before a build on a machine with little RAM.

## Building

`scripts/build-linux.sh` is the counterpart of `scripts/build.ps1`. It checks the tools and the xwin files, creates
the Wine prefix, runs `meson setup` with the `build-win64-clang.txt` cross file (or `meson configure` on an existing
build dir), then `meson compile` and `meson install`.

```bash
scripts/build-linux.sh                       # release, in _Comp64ClangRelease
scripts/build-linux.sh -f debugoptimized     # in _Comp64ClangDebugOptimized
scripts/build-linux.sh -c -j 16              # wipe the build dir first, 16 jobs
scripts/build-linux.sh -b _Comp64ClangDev -- -Drelease_build=false   # meson options after --
```

| Option | Effect |
| :-- | :-- |
| `-f release\|debug\|debugoptimized` | Meson build type. Default `release`. |
| `-j N` | Ninja jobs. Default: one job per 1.5 GB of RAM *available at start* above 8 GB, at most 16 and the CPU count, and at least 1. The script prints the count it picked. |
| `-b DIR` | Build dir, relative to the repo root. Default `_Comp64Clang<Flavor>`: `_Comp64ClangRelease`, `_Comp64ClangDebug`, `_Comp64ClangDebugOptimized`. |
| `-c` | Deletes the build dir first. |
| `-- <args>` | Passed to `meson setup` for a new build dir, or to `meson configure` for an existing one, for example `-Denable_d3d11=true -Denable_dxgi=true` or `-Dbuild_tag=<name>`. The meson options are the same as on Windows; see the README. |

| Environment variable | Default |
| :-- | :-- |
| `DXVK_XWIN_ROOT` | `${XDG_CACHE_HOME:-~/.cache}/xwin/dxvk-remix` |
| `WINEPREFIX` | `${XDG_DATA_HOME:-~/.local/share}/dxvk-remix/wine`, a prefix only for the build tools |
| `PM_PACKAGES_ROOT` | packman's default, `~/.cache/packman` |
| `WINEDEBUG` | `-all` |

### Shaders

- **Shader cache.** `scripts-common/compile_shaders.py` keeps compiled SPIR-V in `~/.cache/remix-shader-cache`
  (`$XDG_CACHE_HOME/remix-shader-cache`), shared by every build dir and worktree. A clean build or a branch switch
  restores every variant whose sources and tools are unchanged; the build prints `shader cache: N restored, M stored`.
  `REMIX_SHADER_CACHE=0` turns it off, `REMIX_SHADER_CACHE_DIR` moves it and `REMIX_SHADER_CACHE_MAX_GB` caps it
  (default 8).
- **Shader threads.** The shader step runs one slangc per 2 GB of total RAM, at most the CPU count.
  `REMIX_SHADER_JOBS=N` overrides it.
- **Release builds run spirv-opt.** `-Drelease_build=true` (the default, as on Windows) adds a spirv-opt pass over the
  embedded shaders, which runs under Wine too. For iteration, build with `-- -Drelease_build=false` in its own build
  dir, like `build.ps1 -Dev`. Its shaders are slower on the GPU, so never take performance numbers from it.
- **A shader edit can need a second build.** `build.ps1` compiles the `rtx_shaders` target in a ninja run of its own
  before the rest, because the generated shader headers are not declared outputs of that target and ninja checks the
  objects that include them before they change. `build-linux.sh` runs one `meson compile`, so after a shader change
  build the shaders first, or run the script twice:

  ```bash
  meson compile -C _Comp64ClangRelease src/dxvk/rtx_shaders:custom && scripts/build-linux.sh
  ```

### Outputs and installing into a game

- `<build dir>/src/d3d9/d3d9.dll` is the linked runtime. The script lists it and `_output/d3d9.dll` at the end.
- `meson install` fills `_output/` with the runtime and everything it loads at run time (USD and its plugins, NRD and
  the other DLLs). Deploy the whole `_output/` folder, never only `d3d9.dll`.
- To install into games on every build, copy `gametargets.example.conf` to `gametargets.conf` and add a section per
  game with an `outputdir:` (a Linux path, for example the game folder for a 64-bit game or its `.trex` folder for a
  bridged 32-bit game). `meson install` copies the same files there. Meson reads the file at configure time and
  reconfigures on its own when the file changes.
- Targets installed to the bin dir would go to `/usr/local/bin` by default, so the script sets the install prefix to
  `<build dir>/install-prefix`. Nothing is installed outside the repo and the game targets.

## Running the unit tests

The unit tests in `tests/rtx/unit/` are Windows executables. They build with the runtime in a normal Linux build dir
(the `unit_tests` alias builds only them), but `meson test` cannot start them: the cross file sets
`needs_exe_wrapper = true` and names no wrapper, so every test is reported as `SKIP` with exit status 77.

Run them under Wine instead, one by one, with what meson knows about each test:

1. `meson introspect --tests <build dir>` lists every test as JSON: its `cmd` (the `.exe` and its arguments), `env`,
   `workdir` and `timeout`.
2. For each test, run `wine` followed by that `cmd`, in `workdir` (or the folder of the `.exe`), with the test's `env`
   added.
3. Wine must find the DLLs the tests load. On Windows, `meson install --tags unit` copies them next to the tests;
   that has not been tried on Linux. The tested way is to put the folders that hold them on `WINEPATH` as `Z:\...`
   paths separated by `;`: the build dir's folders with DLLs (`d3d9.dll`, NRD), the x64 DLL folders under
   `submodules/`, the folders on the test's own `PATH` entry, and `external/usd_stock_x64/release/lib` and `.../bin`.
   Keep the Linux `PATH` itself unchanged.
4. Exit code 0 is a pass and 77 a skip; anything else is a failure.

Pass the arguments meson lists. `test_documentation` and `test_graph_documentation` take the path of `d3d9.dll`,
`test_remix_categories` takes `d3d9.dll` and the RemixCategories plugin, `test_particle_system_schema` takes the
particle system plugin, and `test_external_effect_manifest` takes `examples/remixfx`. Started without them, the first
four look for the DLL themselves (`tests/rtx/unit/test_dll_path.h`: the module already loaded, then the build-tree
path, then the file next to the test).

`-Denable_tests=true` is not needed for the unit tests. It adds the D3D9/D3D11 test apps under `tests/`, which also
build with clang-cl (see [Test programs](#test-programs)).

## Running a game with the build

This is the Wine and Proton side only. Game setup is as on Windows: [mods for players](RemixModsForPlayers.md) and
[Remix Config](RemixConfig.md).

- **Make Wine load the Remix `d3d9.dll`.** Copy `_output/` into the game folder (or the `.trex` folder for a bridged
  game) and set `WINEDLLOVERRIDES="d3d9=n,b"`, so the `d3d9.dll` in the game folder is preferred over Wine's or Proton's
  own. In Steam, put `WINEDLLOVERRIDES="d3d9=n,b" %command%` in the game's launch options. Proton's own DXVK must not
  replace it: if `rtx-remix/logs/remix-dxvk.log` is not written, Remix did not load.
- **Logs** go to `rtx-remix/logs/` under the game's working directory (`DXVK_LOG_PATH` moves them): `remix-dxvk.log`,
  `*.prev.log` for the previous session, and crash dumps under `rtx-remix/logs/.sentry-native/reports/`. The log
  records the Wine version when it runs under Wine.
- **`rtx.conf` and `user.conf`** are read from the game's working directory, which for most launchers is the folder
  of the game's `.exe`. `DXVK_RTX_CONFIG_FILE` points at another `rtx.conf`.
- **`dxvk.conf`** is read the same way (`DXVK_CONFIG_FILE`), as in any DXVK. Remix rarely needs one. A `dxvk.conf`
  left in the game folder for Proton's DXVK applies to Remix too.
- **Vulkan.** Remix needs a ray-tracing capable Vulkan driver on the host, such as NVIDIA's. Wine and Proton give
  Windows programs the host's Vulkan driver.
- **Crash dialogs.** When a process crashes, Wine opens its own crash dialog (WineDbg) and waits. For unattended runs,
  turn it off in that prefix:

  ```bash
  wine reg add 'HKCU\Software\Wine\WineDbg' /v ShowCrashDialog /t REG_DWORD /d 0 /f
  ```

  Remix's own crash notice and dumps are described in [SentryCrashReporting.md](SentryCrashReporting.md).
- **Runtime shader recompilation** (the developer feature that rebuilds shaders while the game runs) uses the build
  machine's paths and the Linux wrapper scripts baked into the DLL. It has not been verified under Wine.

## Differences from MSVC builds

The two toolchains compile the same code with the same defines, `/O2`, `/EHsc` and link options. These differences
remain. Several of them only show up as small numeric differences or as a build that passes on one side and fails on
the other.

### Remix Logic component registration

Graph components register through a static member of a class template (`RtRegisteredComponentBatch<T>::registered`
in `src/dxvk/rtx_render/graph/rtx_graph_types.h`). MSVC initializes such a member even when nothing uses it; clang
only instantiates static members that are used. Each component's `getSpec()` therefore uses `registered`, so clang-cl
builds register every component too. `rtx_component_list.h` holds `kComponentCount`, the number of components in the
list: at startup the runtime logs an error when fewer are registered, and `test_graph_documentation` checks the count
first. Change the count together with the list.

### Floating-point contraction

clang-cl contracts `a*b + c` by default (`-ffp-contract=on`). The target has no FMA, so at run time such an expression
is a separate multiply and add, but when every operand is a constant LLVM folds it with a single rounding. The same
expression could then give two results one ulp apart, depending on whether the compiler saw its inputs, and neither had
to match MSVC, whose `/fp:precise` does not contract. The cross file and `scripts-common/build_nrd.py` therefore pass
`/clang:-ffp-contract=off` to the runtime and to NRD.

### MathLib takes other code paths

The cross file builds with `/clang:-msse4.1`. MathLib (`include/MathLib/Platform.h`) then uses real SSE4.1 intrinsics,
where MSVC x64 (which never defines `__SSE4_1__`) gets the SSE3 emulations, and under clang it uses its own vector
sin/cos/pow/log instead of MSVC's built-ins. Dot products, rounding and those functions can differ in the last bit
between a Linux and a Windows build, so camera matrices and culling results are not bit-identical. Geometry hashes are
protected: `rtx_hashing.cpp` refuses to compile under clang without SSE4.1, so that its rounding matches MSVC. Keep
this in mind when comparing a Linux build's output with a Windows build's. A clang-built runtime needs an SSE4.1 CPU,
which every RTX-capable system has.

### Warnings and errors

MSVC builds use `werror=true` (the project default) and `/we4062` on libdxvk (an enum switch without every case or a
default is an error). The cross file sets `werror = false`, because clang-cl reports many warnings that MSVC's default
level does not, and turns off deprecation warnings as MSVC does. clang-cl accepts `/we4062` and ignores it. So code
can build on Linux and fail on Windows, and the reverse: clang-cl has rejected code MSVC accepted.

**A Linux-only build is not enough before a dev push: build the branch on Windows too.** The cross file makes an
unhandled enum case an error in libdxvk under clang-cl as well (`/clang:-Werror=switch`), which closes the most common
case.

### Other differences

- **`_MSC_VER`.** The cross file passes `/clang:-fms-compatibility-version=19.44`, so `_MSC_VER` is 1944, the version
  of the CRT and STL headers xwin downloads (clang-cl's default is 1933). If xwin gets a newer toolset, raise it to
  match. A current Visual Studio reports a higher version.
- **SEH (`__try`).** clang-cl only catches a fault raised inside a `__try` body with `/EHa`. The runtime's own code has
  no `__try`. An API plugin built with clang-cl that uses `__try` needs `/EHa` on every target that does, or a fault it
  recovers from on MSVC crashes the game.
- **Optimization level.** clang-cl maps `/O2` to `-O3`, so latent undefined behaviour can show up differently.

### Test programs

`tests/d3d11/test_d3d11_video.cpp` includes `<algorithm>` for `std::clamp`, and the D3D9 test apps (triangle, nv12,
bc-update-surface, up) get Tracy through `util_dep`, so every test target builds with clang-cl. `meson test` skips the
unit tests on the cross build; run them under Wine as described in [Running the unit tests](#running-the-unit-tests).

## Troubleshooting

| Problem | Fix |
| :-- | :-- |
| `No xwin CRT and Windows SDK files in ...` | Run the xwin command above, or set `DXVK_XWIN_ROOT` to an existing splat. |
| `'<tool>' is not on PATH.` | Install it. For `clang-cl`, `lld-link`, `llvm-lib` and `llvm-rc` on Debian/Ubuntu, create the links above. |
| Meson fails on missing files under `submodules/` | `git submodule update --init --recursive`. A new git worktree has no submodules until you run it there. |
| Odd configure or install errors after switching branches, compilers or meson options | `scripts/build-linux.sh -c` for a fresh build dir. The script already deletes the generated `nv-private/` and `tests/rtx/dxvk_rt_testing/` folders before each build, as `build.ps1` does. |
| The build stops in a Wine tool, or the Wine prefix is broken | Delete the prefix (`~/.local/share/dxvk-remix/wine`, or your `WINEPREFIX`) and run the script again; it recreates it. Run `WINEDEBUG=` (empty) to see Wine's messages. |
| The build is killed, the desktop freezes, or `dmesg` shows the OOM killer | Lower `-j` and `REMIX_SHADER_JOBS`, and close the game or other builds. The automatic `-j` uses the RAM available when the script starts. |
| Every build recompiles every shader | Check that `REMIX_SHADER_CACHE` is not `0`. A changed tool (for example a new Slang package) invalidates the cache once. |
| The first build is slow | The first shader build runs every slangc variant under Wine. Later builds restore them from the shader cache. Use `-Drelease_build=false` in its own build dir for iteration. |
| A shader change does not show up in the game | Build the `rtx_shaders` target first; see [Shaders](#shaders). Check that the game folder received the new `_output/` (`gametargets.conf`). |
| `d3d9.dll` builds but the game runs plain DXVK or plain D3D9 | No `rtx-remix/logs/remix-dxvk.log` means Remix did not load: set `WINEDLLOVERRIDES="d3d9=n,b"` and check that `_output/` was copied into the folder of the game's `.exe` (or `.trex`). |
| Remix Logic graphs do not load in a Linux build | Check `remix-dxvk.log` for the component registry error at startup; see [Remix Logic component registration](#remix-logic-component-registration). |
