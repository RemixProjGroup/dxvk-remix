# Building on Linux

Linux can build the x64 runtime with clang-cl. This is a **cross-build**: the output is the same Windows `d3d9.dll`
and `_output/` folder that the Windows build makes, which games then load under Wine or Proton. There is no native
Linux library. The full guide, with the packages per distribution, the xwin and Wine setup, the script options and
running the unit tests under Wine, is [Linux build and support](../../documentation/Linux.md).

## What is built, and what is not

- **The x64 runtime only.** The 32-bit bridge is not built on Linux. A 32-bit game needs a bridge built on Windows,
  with the Linux-built runtime in its `.trex` folder. The ARM64 targets are not built either.
- **The Windows-only tools run under Wine.** slangc, glslangValidator, spirv-val, spirv-opt and nv_xxd are the same
  Windows binaries the Windows build uses, run by wrapper scripts in a Wine prefix of their own. NRD is cross-built
  with the same clang-cl wrappers.
- **A Linux build is not a Windows build.** clang-cl and MSVC differ in warnings and in some floating-point results
  (see [Differences from an MSVC build](#differences-from-an-msvc-build)). Build a change on Windows too before it goes
  to `dev`.

## Requirements

- Git, LLVM/clang 19 or newer with `clang-cl`, `lld-link`, `llvm-lib` and `llvm-rc`, a native C++ compiler, Meson,
  Ninja, CMake 3.30 or newer, Python 3, Wine, curl or wget, and Rust/Cargo. The README has the package commands for
  Arch Linux and Ubuntu/Debian. On Ubuntu 24.04, install the `-19` LLVM packages and link the unversioned tool names
  into `/usr/bin`, as the README shows.
- **The Microsoft CRT and Windows SDK files**, fetched once with [xwin](https://github.com/Jake-Shadle/xwin):

  ```bash
  xwin --accept-license splat --output "${XDG_CACHE_HOME:-$HOME/.cache}/xwin/dxvk-remix"
  ```

  `--accept-license` accepts Microsoft's license terms for these downloads, so read them first. The build checks for
  the files and prints this command when they are missing.
- **Submodules and prebuilt dependencies**, as on Windows: clone with `--recursive`, run
  `git submodule update --init --recursive` in every new worktree, and let the first configure download the packman
  dependencies (internet access needed).

## `scripts/build-linux.sh`

[`scripts/build-linux.sh`](../../scripts/build-linux.sh) is the counterpart of `scripts/build.ps1`. It checks the tools
and the xwin files, creates the Wine prefix on the first run, runs `meson setup` with the
[`build-win64-clang.txt`](../../build-win64-clang.txt) cross file (or `meson configure` on an existing build dir), then
`meson compile` and `meson install`.

```bash
scripts/build-linux.sh                       # release, in _Comp64ClangRelease
scripts/build-linux.sh -f debugoptimized     # in _Comp64ClangDebugOptimized
scripts/build-linux.sh -c -j 16              # wipe the build dir first, 16 jobs
scripts/build-linux.sh -b _Comp64ClangDev -- -Drelease_build=false   # meson options after --
```

| Option | Effect |
| :-- | :-- |
| `-f release\|debug\|debugoptimized` | The meson build type. Default `release`. |
| `-j N` | Ninja jobs. The default is one job per 1.5 GB of RAM **available when the script starts**, above 8 GB, at most 16 and the CPU count, and at least 1. The script prints the count it picked. |
| `-b DIR` | The build dir, relative to the repository root. Default `_Comp64Clang<Flavor>`. |
| `-c` | Deletes the build dir first. |
| `-- <args>` | Meson options, the same as on Windows ([Meson options](building-windows.md#meson-options)), for example `-Denable_d3d11=true -Denable_dxgi=true`. |

| Environment variable | Default | What it is |
| :-- | :-- | :-- |
| `DXVK_XWIN_ROOT` | `${XDG_CACHE_HOME:-~/.cache}/xwin/dxvk-remix` | The xwin splat. |
| `WINEPREFIX` | `${XDG_DATA_HOME:-~/.local/share}/dxvk-remix/wine` | The Wine prefix for the build tools only. |
| `PM_PACKAGES_ROOT` | `~/.cache/packman` | The packman package cache. |
| `WINEDEBUG` | `-all` | Wine's own messages. Set it empty to see them. |

The shader cache and its `REMIX_SHADER_CACHE*` and `REMIX_SHADER_JOBS` variables work as on Windows
([Shader cache](building-windows.md#shader-cache)). On Linux the cache is in `~/.cache/remix-shader-cache`.

### Memory and job counts

Each clang-cl job takes about 0.5 to 0.8 GB of RAM (the script's own estimate). The automatic job count uses the RAM
that is free when the script starts, so close the game or another build first on a machine with little memory. If the
build is killed or the desktop freezes, lower `-j` and `REMIX_SHADER_JOBS`.

### Pitfalls

- **A shader change can need a second build.** Unlike `build.ps1`, the script runs one `meson compile`, and ninja can
  check the objects that embed the shaders before the shaders change. After a shader edit, build the shaders first:
  `meson compile -C _Comp64ClangRelease src/dxvk/rtx_shaders:custom`, then run the script.
- **The tool wrappers call `/usr/bin/clang-cl`, `/usr/bin/lld-link` and `/usr/bin/llvm-rc` by absolute path.** A
  clang-cl that is only elsewhere on `PATH` passes the script's tool check but is not used. Link it into `/usr/bin`.
- **The first build is slow.** Every shader variant compiles under Wine once. Later builds restore them from the
  shader cache.
- **A broken Wine prefix** stops the build inside a shader tool. Delete the prefix and run the script again; it
  creates a new one.
- **Deploy the whole `_output/` folder**, as on Windows. `gametargets.conf` works the same way, with Linux paths in
  `outputdir`.

## Unit tests

The unit tests build with the runtime, but they are Windows programs: the cross file has no program wrapper, so
`meson test` reports every test as skipped. Run them under Wine one at a time, with the command line, environment and
working directory that `meson introspect --tests <build dir>` lists for each, and with the folders that hold the DLLs
they load on `WINEPATH`. Several tests take arguments, such as the path of `d3d9.dll`. Started without them, they fail
with a message about the missing argument, which is a runner mistake and not a test failure.

## Differences from an MSVC build

Both toolchains compile the same code with the same defines, `/O2`, `/EHsc` and link options. These differences
remain. Keep them in mind when a change builds on one side and not the other, or when you compare a Linux build's
output with a Windows build's.

| Difference | Effect |
| :-- | :-- |
| **Remix Logic components are not registered.** The components register through a static member of a class template that nothing uses. MSVC initializes it anyway; clang only instantiates static members that are used. | In a clang-cl build the component registry is empty: every graph fails to load with an unknown `node:type` error in `remix-dxvk.log`, and the game runs without Remix Logic. The graph unit tests fail for the same reason. Do not use a Linux-built runtime for mods that use Remix Logic. |
| **Floating-point contraction.** clang-cl contracts `a*b + c` by default. The target has no FMA, so at run time the expression is a multiply and an add, but when every operand is a constant the compiler folds it with one rounding. | The same expression can give results one ulp apart depending on what the compiler could see, and neither has to match MSVC, which does not contract. This is why the color grade unit test fails on Linux builds. |
| **Warnings.** MSVC builds treat warnings as errors, and an enum `switch` without every case or a default is an error in the backend. The cross file turns errors off, because clang-cl reports many warnings MSVC does not, and it ignores the enum rule. | Code can build on Linux and fail on Windows, and the other way round. |
| **Math paths.** The cross file builds with SSE4.1, so the bundled math library takes real SSE4.1 instructions and its own vector sine, cosine and power functions, where MSVC takes emulations and its own built-ins. | Last-bit differences in dot products, rounding and those functions, so camera matrices and culling results are not bit-identical between the two builds. Geometry hashes are protected and match. A clang-built runtime needs an SSE4.1 CPU, which every ray-tracing system has. |
| **Optimization level.** clang-cl maps `/O2` to `-O3`. | It inlines and vectorizes more, so latent undefined behaviour can show up differently. |
| **`_MSC_VER`.** clang-cl reports an older Visual Studio version than the CRT headers from xwin. | A header that tests for a newer version takes another branch. No case is known in the runtime's own code. |
| **Structured exceptions.** clang-cl only catches a fault inside a `__try` block with `/EHa`. | The runtime has no `__try`. A plugin built with clang-cl that uses `__try` needs `/EHa` on every target that does. |

!!! info "On `dev`, not in a release yet"
    This feature is on `dev` and in development builds, but not in a release yet.

    Fixes for the first rows: the Remix Logic components register in clang-cl builds, and the runtime checks at
    startup that every component is registered; floating-point contraction is turned off under clang-cl; an unhandled
    enum case is an error under clang-cl as it is under MSVC; and clang-cl reports the same `_MSC_VER` as the xwin
    headers. The D3D11 video test and the D3D9 test applications also build with clang-cl.
