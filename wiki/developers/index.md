# Developers

This section is for people who work on the runtime itself: fixing bugs, adding rendering features, porting changes
from upstream. If you want to drive Remix Plus from a game or a tool, start at the [Remix API](../api/index.md)
instead.

## Read these first

- [Repository rules](../../AGENTS.md) (`AGENTS.md`): the working rules, the upstream policy, the changelog rule, code
  and comment style, how to add options and presets, and which documents to keep in sync. Every change follows them.
- [Getting started](../../docs/CONTRIBUTING.md): requirements, the first build, deploying, and commits.
- [Branch names](../../docs/BRANCHING.md) and the [code style guide](../../documentation/CONTRIBUTING-style-guide.md).
- [Shader guide](../../src/dxvk/shaders/rtx/README.md) before you touch `src/dxvk/shaders/rtx/`, and
  [shader variants](../../docs/ShaderVariants.md) before you add an optional feature to a shader.

The rules that catch people most often:

- Every new option defaults off and gets a control in the Remix menu.
- No game-specific code in the runtime. Game values go in that game's `rtx.conf`, and menu labels never name a game.
- The D3D9 path must keep working.
- Never edit `submodules/` or `external/`.
- Every major change gets a [changelog](../../docs/CHANGELOG.md) entry in the same commit, and every API change also
  updates the API documents (`AGENTS.md`, "API Documentation").
- Regenerate [`RtxOptions.md`](../../RtxOptions.md) after you add or change an option.

## Repository layout

| Path | What is there |
| :-- | :-- |
| [`src/dxvk/rtx_render/`](../../src/dxvk/rtx_render/) | The renderer: scene, ray tracing, lighting, denoising, options, the Remix API implementation |
| [`src/dxvk/rtx_render/graph/`](../../src/dxvk/rtx_render/graph/) | Remix Logic graphs and their components |
| [`src/dxvk/shaders/rtx/`](../../src/dxvk/shaders/rtx/) | Slang shaders, shared CPU/GPU headers and pass entry points |
| [`src/dxvk/imgui/`](../../src/dxvk/imgui/) | The Alt+X menu and the developer menu |
| [`src/frontends/`](../../src/frontends/) | The frontends that feed the scene: D3D9, the API's D3D9 device and the D3D11 host |
| [`src/d3d9/`](../../src/d3d9/) | DXVK's D3D9 implementation, with the D3D9 frontend's draw capture (`d3d9_rtx*`) |
| [`src/usd-plugins/`](../../src/usd-plugins/) | USD schema plugins built with the runtime |
| [`src/util/`](../../src/util/) | Shared utility code |
| [`public/include/`](../../public/include/) | The public Remix API headers |
| [`bridge/`](../../bridge/) | The 32-bit bridge client and 64-bit bridge server |
| [`scripts/`](../../scripts/), [`scripts-common/`](../../scripts-common/) | Build scripts, shader compilation, document generators, build checks |
| [`tests/rtx/unit/`](../../tests/rtx/unit/) | Unit tests |
| [`tests/rtx/apps/`](../../tests/rtx/apps/) | Small API test applications |
| [`tools/`](../../tools/) | The API replay tool and test host, the register check, a crash-catching launcher, the mod ownership tool |
| [`examples/`](../../examples/) | API and RemixFX examples, and a template for a world-space capture proxy |
| [`documentation/`](../../documentation/) | How features work |
| [`docs/`](../../docs/) | The changelog, contribution rules, the upstream review log, and plans |
| `submodules/`, `external/` | Third-party code and prebuilt dependencies. Never edit. |

## Pages in this section

| Page | Covers |
| :-- | :-- |
| [Architecture](architecture.md) | How the runtime is put together: the scene interface, frontends, the bridge, shaders, options and presets, NUMOS. |
| [Plugins and frontends](plugins-and-frontends.md) | How games reach the runtime, and the known integrations. |
| [Building on Windows](building-windows.md) | `scripts/build.ps1`, meson options, the bridge, deploying to games, regenerating the generated documents. |
| [Building on Linux](building-linux.md) | The clang-cl cross-build with `scripts/build-linux.sh`, and how it differs from an MSVC build. |
| [Testing](testing.md) | Unit tests, the conformance suite and test host, the settings sweep, API recording and replay, CI. |
| [Debugging](debugging.md) | Log lines, debug views, GPU printing, Vulkan validation, crash dumps, GPU captures. |
| [Differences from upstream](upstream-differences.md) | The hard-fork policy, what changed from NVIDIA's `dxvk-remix`, and the API version line. |

The Internals and Upstream groups in the navigation hold the deeper documents: shader variants, unit tests, frontend
conformance, GPU printing, crash reporting, bridge input neutralization, the upstream review log and the DXVK D3D9
triage.
