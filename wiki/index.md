---
title: RTX Remix fork for path tracing in modern and classic games
hide:
  - navigation
---

<!-- Site home page. Its links are written from wiki/ in the repository, like
     every other page; wiki/gen/hooks.py turns them into site links. Only the
     wiki reviewer edits this page. -->

# Remix Plus

**A community fork of NVIDIA RTX Remix that enables path tracing in modern and classic games.**

Remix Plus is a community fork of NVIDIA RTX Remix's runtime,
[`dxvk-remix`](https://github.com/NVIDIAGameWorks/dxvk-remix): the part of RTX Remix that runs inside a game and
path-traces it. Remix Plus adds a physically based sky, faster scenes and a Remix API built for modern game
integrations. Like `dxvk-remix`, it is built on [DXVK](https://github.com/doitsujin/dxvk). It is created and led by
[Kim2091](https://github.com/Kim2091) and developed in the
[RemixPlus/remix-plus](https://github.com/RemixPlus/remix-plus) repository.

!!! warning "Not an NVIDIA product"
    Remix Plus is not affiliated with, endorsed by or supported by NVIDIA. NVIDIA, RTX and DLSS are trademarks of
    NVIDIA Corporation. Please report Remix Plus bugs in
    [this project's issue tracker](https://github.com/RemixPlus/remix-plus/issues), not to NVIDIA or to DXVK.

## How it differs from RTX Remix

Remix Plus replaces the RTX Remix runtime. It works with the same kinds of games and mods, and adds:

- **Rendering:** HDR10 output, a new tone curve, color grade presets, SHaRC indirect lighting by default, SCCR relief
  displacement, an optional light BVH for scenes with many lights, and a reworked auto exposure.
- **Performance:** a scene that is kept between frames (D3D9 games included), sparse rendering in the presets, lighter
  per-frame shaders, a startup shader prewarm and a VRAM budget manager.
- **Sky and weather:** the NUMOS physically based sky, with clouds, haze and weather presets.
- **Menus and tools:** a reworked Alt+X menu, settings search, mod load order and conflict reports, clearer logs and
  local crash reports.
- **The Remix API:** its own version line (1.0.0), retained instances, D3D11 hosts, host settings, stable asset keys and
  many more extensions, with recording and replay for bug reports.
- **Compatibility:** fixes for AMD and Intel GPUs, Vulkan correctness, stable objects in D3D9 games, and Proton.

The full list is in [What's new in Remix Plus](https://github.com/RemixPlus/remix-plus#whats-new-in-remix-plus-v2)
and the [changelog](../docs/CHANGELOG.md). [Differences from upstream](developers/upstream-differences.md) explains
the fork in detail.

This site describes the current release line. Features that are on `dev` but not in a release yet are marked 'On `dev`, not in a release yet'.

## Who this wiki is for

<div class="grid cards" markdown>

-   **Players**

    ---

    Install Remix Plus, pick a preset, set up HDR and the sky, and fix problems.

    [Start here](players/index.md)

-   **Modders and content authors**

    ---

    Replace assets, author materials and lights, build Remix Logic graphs and weather presets.

    [Start here](modders/index.md)

-   **Game integrators and plugin authors**

    ---

    Drive the runtime from a game plugin, emulator or engine through the Remix API.

    [Start here](api/index.md)

-   **Runtime developers**

    ---

    Build the runtime on Windows or Linux, learn its architecture, test and contribute.

    [Start here](developers/index.md)

</div>

## Get Remix Plus

- **Download:** the latest build is on the [Releases](https://github.com/RemixPlus/remix-plus/releases) page.
  See [Install](players/install.md).
- **Questions:** open an issue, or ask on the [RTX Remix Discord](https://discord.gg/c7J6gUhXMk).
- **Every runtime option:** [Runtime options](../RtxOptions.md), generated from the code.
