# The Alt+X menu

A tour of the player menu, the **Graphics Settings** window: every section and setting, and what it changes.

## Opening and closing

- **Alt+X** opens and closes the Remix menus. A game's `rtx.conf` can change the key (`rtx.remixMenuKeyBinds`).
- **Esc** also closes the menu. While you are typing in a field or a popup is open, Esc cancels that first.
- The menu opens centered at about half the screen's width. You can move and resize it, and its text scales with the
  output resolution.
- **Alt+Delete** shows or hides the mouse cursor if it is missing.
- **Alt+F** shows or hides the [performance overlay](../../documentation/PerformanceTools.md#the-performance-overlay).
- **Alt+H** shows or hides the DXVK HUD (`rtx.dxvkHudToggleKeyBinds`).
- Hover over any setting to see what it does. Ctrl+click a slider or number to type an exact value.

### The welcome window

The first time Remix Plus runs in a game, a welcome window names the key that opens the menus and links the license.
**Close** (or Alt+X) hides it until the next launch, and **Never Show This Again** (or Esc) hides it for that game.

## The top of the window

Above the tabs, always visible:

- **Frame Rate Limit**: type a number and press **Set**. 0 turns the limit off. The text beside it says the limit in
  force. See [presets and performance](presets-and-performance.md#frame-rate-limit).
- **Video Memory**: how much video memory is in use. Hover over it to see how much is free.
- **Donate**: only when the game's setup names a donation link.

## General tab

Performance settings. Which sections appear depends on your GPU.

### Preset Settings (DLSS GPUs only)

**DLSS Preset**: **Enabled** turns on DLSS with the Auto mode and Reflex. **Disabled** turns off upscaling and Reflex.
**Custom** unlocks the Upscaling and Latency settings below; they are greyed out under the other two.

### Upscaling Settings

- **Upscaler Type**: None, DLSS (NVIDIA RTX GPUs), NIS, TAA-U, XeSS or FSR.
- **Ray Reconstruction**: DLSS's AI denoiser, with its own preset choice. Only with DLSS.
- The upscaler's own preset or mode, such as **DLSS Mode** (Auto, Ultra Performance to Quality, Full Resolution),
  **FSR Preset** or the XeSS preset, and a line with the render resolution it gives.
- **Sharpness**: sharpening after the upscale, 0 turns it off. Not shown for NIS or no upscaler.

FSR shows whether it runs its ML or non-ML version and why. See
[upscalers](presets-and-performance.md#upscalers).

### Frame Generation Settings

**Frame Generation**: Off, DLSS or FSR. This dropdown is the only switch: picking DLSS or FSR turns frame generation
on. A status line says whether it is active and why not. With DLSS you also get **DLSS Frame Generation Preset**
(A standard, C lightweight) and, on GPUs that support it, **DLSS Frame Generation Mode** (2x and more). With FSR you
get **Interpolate HUD** (the debug overlay and counters are in the developer menu). V-Sync is turned off while frame generation runs.

### Latency Reduction Settings

**Reflex**: Disabled, Enabled or Enabled + Boost. Shown when Reflex is available. With DLSS Frame Generation, Reflex
stays on.

### Neural Generation Settings

**Enable DLSS-NR**: DLSS 3D-Guided Neural Generation, a neural enhancement of the final image that costs significant
GPU time. It needs an NVIDIA RTX GPU and a driver with DLSS-NR support; otherwise the section says it is not
supported. The presets never turn it on.

### Game Settings

Settings a game's plugin adds to this menu. Only shown when there are any.

### Performance Overlay

**Show Performance Overlay** shows the frame rate, a graph of the frame times, the graphics card's time and the video
memory on top of the game. Below it are its list of the most expensive passes, its corner, its size and its key. See
[the performance overlay](../../documentation/PerformanceTools.md#the-performance-overlay).

### Screenshots

**Take Screenshot**, **Screenshot Key** (Print Screen by default) and **Screenshot Folder**, with the folder the
files go to. See [screenshots](hdr-color-screenshots.md#screenshots).

### Help

With no problem detected: **Report a problem** opens the folder of the newest report file (or the log folder), and
**Get Help** opens the game's support link when it has one. After a crash, the section says what happened and which
file to send, with **Show file** and **Dismiss**. The closed **Details** section has **Open Log Folder**, **Open Crash
Dump Folder**, the folder paths and the **Show Problem Notices** switch. See
[logs and crash reports](logs-and-crash-reports.md).

## Graphics tab

Rendering settings, laid out in two columns when the window is wide.

### Preset Settings

- **Graphics Preset**: Ultra, High, Medium, Low, Very Low or Custom. See
  [presets and performance](presets-and-performance.md).
- **Path Tracing: Performance**: the cheaper path tracing mode. Medium, Low and Very Low turn it on.

### Path Tracing Settings

Editable only with the Custom preset: **Min Light Bounces**, **Max Light Bounces**, **Particle Light** (particles in
reflections and bounced light: None, Low, High), **RTX Neural Radiance Cache Quality** (NVIDIA GPUs, when that cache is
in use) and **NRD Denoising Quality** (hidden while Ray Reconstruction is on).

### Post Effect Settings

- **Color Grade**: the look applied before the tone curve. See [color grade](hdr-color-screenshots.md#color-grade).
  The presets never change it.
- **Enable Post Effects**: editable with the Custom preset.
- **Enable Motion Blur**, **Enable Depth of Field**, **DoF Auto Focus**, **Enable Chromatic Aberration** and **Enable
  Vignette**. Greyed out on Medium, Low and Very Low, which turn post effects off.

### Other Settings

- **Enable V-Sync**: overrides the game's own V-Sync setting, and is saved. Greyed out while frame generation runs.
- **Allow HDR Output (after restart)**: on by default. Off always gives SDR. See [HDR](hdr-color-screenshots.md#hdr10-output).

### Night, Haze and Cloud Settings

Only while the game uses the NUMOS sky. See [sky and weather](sky-and-weather.md).

## Content tab

**Enable All Enhanced Assets**, with **Enable Enhanced Materials**, **Meshes** and **Lights** below it: turn Remix mod
replacements on or off, for example to compare with the game's own assets.

## Developer Menu Guide tab

A short guide to the developer menu: its tabs, which settings are safe to try, and how saving works.

## Saving and resetting

Changes apply at once, but they are lost when you quit unless you save them.

- **Save Settings** writes this menu's settings to `user.conf` in the game folder. It is highlighted while there are
  unsaved changes, and its tooltip lists them. Some settings take effect on the next launch.
- **Delete All User Settings** resets everything in `user.conf` to the defaults. Press **Save Settings** afterwards
  to make it permanent. Deleting `user.conf` while the game is closed does the same.
- The round button at the right of a setting resets that one setting.

## The developer menu

**Developer Settings Menu** at the bottom opens the developer menu, which holds every renderer setting. **Graphics
Settings Menu** at its top comes back. Tick **Default Menu** there to make Alt+X open the developer menu instead.

Its tabs are Rendering, Game Setup, Enhancements, About and Dev Settings, plus Host Settings and Plugin when a game's
integration adds them. A **Search settings** field finds any option by name or description and edits it in place.

!!! warning
    Most developer menu settings are saved to `rtx.conf`, the game's own Remix configuration, not to `user.conf`. Back
    up `rtx.conf` before you save there. The Developer Menu Guide tab says which parts are safe to change.

All options are listed in [RtxOptions.md](../../RtxOptions.md). How the settings files layer is in
[Remix Config](../../documentation/RemixConfig.md).
