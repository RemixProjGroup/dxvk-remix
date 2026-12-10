# Troubleshooting

Common problems and their fixes: startup failures, black or broken images, mod managers, the problem notice.

Most answers start in `rtx-remix/logs/remix-dxvk.log`. See [logs and crash reports](logs-and-crash-reports.md).

## Remix does not start

**No `rtx-remix` folder, or no `remix-dxvk.log`, after starting the game.** The game did not load the Remix
`d3d9.dll`.

- Check that the files are next to the game's executable, not in a subfolder or a `Data` folder.
- Check that you copied the right files: everything in `game folder` for a 32-bit game, the contents of
  `game folder/.trex` for a 64-bit game. See [Install](install.md#install).
- Some games load `d3d9.dll` from elsewhere. For 32-bit games, try the bridge's launcher. See
  [Install](install.md#install).
- On Linux, set `WINEDLLOVERRIDES="d3d9=n,b"`. See [Linux and Proton](linux-proton.md).

**The game closes or fails to start right after you installed Remix.** A partial copy is the usual cause: the runtime
loads many DLLs beside its `d3d9.dll`, and the `usd` and `numos` folders too. Copy every file from the zip again and
replace every file.

**"The RTX Remix bridge server could not be started".** The bridge (32-bit games) did not find or could not run
`NvRemixBridge.exe` in `.trex`. The message names the path. If the file is missing, an antivirus may have quarantined
it: restore it, add the game folder to the exclusions and copy the files again. With a mod manager, see
[the next section](#mod-managers).

**"Your GPU driver needs to be updated" or a "Device Extension Error".** Update the GPU driver. The log lists the
missing Vulkan extensions. See [Drivers](supported-setups.md#drivers).

**A long "Compiling shaders..." screen.** This is normal on the first launch, after an update and after a driver
update. The game continues when every shader is ready.

## Mod managers

**Mod Organizer 2 with Root Builder skips the `.trex` folder** because its name starts with a dot. Rename it to `trex`:
see [Mod managers and the `trex` folder](install.md#mod-managers-and-the-trex-folder).

**Remix mods do not show up, or the wrong mod wins a conflict.** Mods must end up in the game folder's
`rtx-remix/mods/`, not in `Data`. Alt+X > Developer Settings Menu > Enhancements > **Mod Conflicts** lists the mods and
every conflict. See [Installing Remix mods](../../documentation/RemixModsForPlayers.md).

**Where are the logs under a mod manager?** Open Log Folder (Alt+X > General > Help > Details) opens the real folder,
even under a virtual file system.

## Black, dark or broken image

- **Reset your settings** (see [below](#resetting-settings)) to rule out a setting you changed.
- **Try another upscaler or turn off frame generation** in Alt+X > General, then check whether the problem follows it.
- **HDR looks washed out or too dark**: set `rtx.tonemap.hdrPeakNits` to your display's peak, or untick **Allow HDR
  Output (after restart)** and restart the game. See [HDR](hdr-color-screenshots.md#hdr10-output).
- **The whole game is too dark at night** with the NUMOS sky: raise **Night Brightness** in Alt+X > Graphics.
- **A mod looks wrong**: untick **Enable All Enhanced Assets** in Alt+X > Content. If the problem goes away, it is in a
  mod, not in Remix Plus.

If the problem stays, report it with the log and a screenshot.

## The mouse cursor is missing in the menu

Press **Alt+Delete** to show or hide it.

## A 64-bit game reacts to the mouse and keys while the menu is open

!!! info "On `dev`, not in a release yet"

32-bit games run through the bridge, which keeps the menu's input from the game. A 64-bit game loads Remix in its
own process, and some of them still read the mouse and keys. Turn on **Hold Game Input in Native Hosts (restart)** in
the developer menu's **Developer Options** (`rtx.holdGameInputInNativeHosts = True` in `rtx.conf`) and restart the game. It needs
`rtx.blockInputToGameInUI` on, which is the default (Alt+Backspace toggles it).

This holds the cursor, the keys the game checks and the mouse and keyboard messages of the game window. A game that reads
the mouse and keyboard through DirectInput still reacts while the menu is open.

## Alt-tab

Alt-tab back into a fullscreen 32-bit game no longer shows a garbage frame, and a second game window no longer breaks
the frame. If alt-tab still misbehaves in a game, report it with the logs.

## A 32-bit game is blurry or the wrong size with display scaling

!!! info "On `dev`, not in a release yet"

With Windows display scaling above 100%, the bridge now makes the game DPI aware as soon as it loads, so the window
and the image use the display's real pixels. If a game's own dialogs or launcher look wrong after this, set
`client.enableDpiAwareness = False` in `.trex/bridge.conf` to leave DPI awareness to the game, as before. A game that
loads `d3d9.dll` only after it has created its window is not changed.

## AMD and Intel GPUs

- DLSS, Ray Reconstruction, DLSS Frame Generation and DLSS-NR are NVIDIA-only. Use FSR or XeSS, and FSR Frame
  Generation where the GPU supports it. See [Supported setups](supported-setups.md#gpus).
- Sparse rendering needs Ray Reconstruction, so it is off on these GPUs. Lower the preset or the upscaler's resolution
  for more speed.
- The first shader compile can take much longer on some AMD drivers.
- After a GPU crash, the `[DeviceFault]` lines in the log say what the GPU was doing. Include them in a report.

## The problem notice

When a game's setup turns it on (`rtx.faultNotice.enable`, off by default), a small **Problem detected** notice appears
at the top right of the screen when something most likely broke: a crash or GPU crash in the previous session, or a
problem the game's plugin found, such as a mod conflict or a broken install. It stays until you open a Remix menu.

The Help section at the bottom of Alt+X > General then says what happened and which file to send, with **Show file**,
**Get Help** (when the game names a support link) and **Dismiss**. A dismissed problem stays hidden for that report; a
new crash shows again. **Details** has the log and crash dump folders and the **Show Problem Notices** switch.

## Resetting settings

Remix Plus keeps your settings apart from the game's:

| File | What it holds | How to reset |
| :-- | :-- | :-- |
| `user.conf` | Your settings from the Alt+X menu: preset, upscaler, frame rate limit, HDR, sky settings and so on. | Alt+X > **Delete All User Settings**, then **Save Settings**. Or delete `user.conf` while the game is closed. |
| `rtx.conf` | The game's Remix configuration, from the game setup or a mod. Developer menu changes save here. | Do not delete it: the game may not render correctly without it. Restore it from the game setup or the mod, or from your backup. |

The round button at the right of each setting resets that one setting. The welcome window's "Never Show This Again" is
stored per game under `%LOCALAPPDATA%\NVIDIA\RTXRemix\user_settings`.
