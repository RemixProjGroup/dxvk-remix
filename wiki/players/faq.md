# FAQ

Short answers to the questions players ask most.

## Is Remix Plus made by NVIDIA?

No. Remix Plus is a community fork of NVIDIA RTX Remix (`dxvk-remix`), created and led by Kim2091. It is not
affiliated with, endorsed by or supported by NVIDIA. Report its bugs in the
[Remix Plus issue tracker](https://github.com/RemixProjGroup/dxvk-remix/issues), not to NVIDIA or DXVK.

## What does it add over RTX Remix?

Among others: HDR10 output, a new tone curve and color grades, the NUMOS sky and weather, Path Tracing: Performance
and sparse rendering in the presets, FSR and XeSS upscaling, FSR frame generation, a frame rate limit, screenshots,
local crash reports and a reworked Alt+X menu. The README's
["What's new"](../../README.md#whats-new-in-remix-plus-v2) tables list them all.

## Does it work on AMD or Intel GPUs?

Yes, on GPUs with Vulkan ray tracing. They get path tracing, the presets, FSR, XeSS and FSR Frame Generation where the
GPU supports it. DLSS, Ray Reconstruction, DLSS Frame Generation, DLSS-NR and the Neural Radiance Cache are
NVIDIA-only. See [Supported setups](supported-setups.md#gpus).

## Which files do I need?

A release is one zip for every game. For a 32-bit game (most D3D9 games), copy everything in its `game folder`; for a
64-bit game, copy the contents of `game folder/.trex`. See [Install](install.md).

## Can I use mods made for RTX Remix?

Remix mods go in `rtx-remix/mods/`, as in RTX Remix. Remix Plus uses upstream's USD mod format and loader, so mods
built with the features both share work. Features upstream added after the fork and Remix Plus has not ported (see the
[upstream review log](../../docs/upstream-sync.md)) may not work. When two mods replace the same thing, your mod
manager's order decides. See [Installing Remix mods](../../documentation/RemixModsForPlayers.md).

<!-- UNVERIFIED: no compatibility test of upstream RTX Remix mods is recorded in the repository; the loader is the upstream USD mod loader with Remix Plus's mod order on top. -->

## Where are my settings saved?

Your Alt+X settings go to `user.conf` in the game folder when you press **Save Settings**. The game's own Remix
configuration is `rtx.conf`. See [Resetting settings](troubleshooting.md#resetting-settings).

## Why did my settings not stick?

Changes apply at once but are lost on quit unless you press **Save Settings**. A setting the graphics preset controls
is greyed out unless the preset is Custom.

## How do I reset everything?

Alt+X > **Delete All User Settings**, then **Save Settings**. Or delete `user.conf` while the game is closed.

## Which graphics preset should I use?

Start with **Auto**, the default. It picks Medium on NVIDIA RTX 30, 40 and 50 series GPUs (Low on RTX 30 cards with 8 GB or less) and Low on others. See
[Presets and performance](presets-and-performance.md).

## Why does the game compile shaders after every update?

A new runtime build cannot reuse the pipelines the previous build compiled, so the first launch after an update
compiles them again. Later launches use the cache.

## Can I turn HDR off?

Yes: untick Alt+X > Graphics > **Allow HDR Output (after restart)** and restart the game. HDR is only used when Windows
has HDR on for the display.

## Where are my screenshots?

In a `Screenshots` folder next to the game's executable, unless you set another folder in Alt+X > General >
Screenshots. Print Screen takes one.

## Are crash reports sent anywhere?

No. Crash dumps stay in `rtx-remix/logs/.sentry-native/reports/` and are never uploaded. Attach the newest one to your
bug report yourself.

## Does it run on Linux?

Yes, in games under Wine or Proton, with the Windows release. See [Linux and Proton](linux-proton.md).

## How do I go back to plain RTX Remix?

Remove the Remix Plus files (see [Uninstall](install.md#uninstall)) and install NVIDIA's RTX Remix runtime as its
instructions say. Your mods in `rtx-remix/mods/` can stay.
