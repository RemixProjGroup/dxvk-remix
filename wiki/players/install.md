# Install

How to install Remix Plus for 32-bit and 64-bit D3D9 games, update it and remove it.

## Download

Releases are on the [Releases](https://github.com/RemixPlus/remix-plus/releases) page. A release is one zip,
`Remix_Plus_v<version>.zip`, for 32-bit and 64-bit games alike. Its `.sha256` file holds the zip's checksum. A game
that ships with its own Remix Plus setup, such as a game plugin or an RTX mod, may include the files or name a
version: follow its instructions first.

What is in the zip (Remix Plus v2.0.0):

| In the zip | What it is |
| :-- | :-- |
| `game folder/d3d9.dll` | The bridge for 32-bit games (the part that loads into the game). |
| `game folder/.trex/` | The runtime (its `d3d9.dll`, the DLLs it loads, and the `usd` and `numos` folders) and the bridge server, `NvRemixBridge.exe`. |
| `README.txt` | The install steps and what to put in a bug report. |
| `remixplus-settings.conf` | Optional performance logging for bug reports (the same file as [`remixplus-settings.conf`](../../remixplus-settings.conf) in the repository). See [Logs and crash reports](logs-and-crash-reports.md#reporting-a-bug). |
| `api/` | The Remix API headers and documents, for plugin developers. Players do not need it. |
| `licenses/` | Licenses and credits. |

The bridge's `d3d9.dll` and `.trex/NvRemixBridge.exe` must come from the same release. Do not mix them with files
from another Remix release.

## Install

1. Back up the folder that holds the game's executable: at least its `d3d9.dll`, its `.trex` folder and `rtx.conf`,
   if they exist.
2. Copy the files into the folder with the game's executable:
   - **32-bit games** (most D3D9 games): copy everything inside `game folder` (the bridge's `d3d9.dll` and the
     `.trex` folder). Replace an existing `.trex` folder completely; do not merge into it.
   - **64-bit games**: copy the **contents** of `game folder/.trex` instead, and leave out the bridge's `d3d9.dll`.
3. Start the game.
4. Press **Alt+X** to open the Remix menu, and **Alt+X** or **Esc** to close it.

The runtime loads many DLLs that ship beside its `d3d9.dll`, and the `usd` and `numos` folders. A partial copy fails
to load, so always copy every file.

Where the files go:

```text
32-bit game                          64-bit game
<game folder>/                       <game folder>/
  game.exe                             game.exe
  d3d9.dll            (bridge)         d3d9.dll           (runtime)
  .trex/                               NvRemixBridge.exe  (not used)
    d3d9.dll          (runtime)        ...the runtime's DLLs, usd/, numos/
    NvRemixBridge.exe                  rtx-remix/         (made at first launch)
    ...the runtime's DLLs, usd/, numos/
  rtx-remix/          (made at first launch)
```

The `rtx-remix` folder holds what the runtime writes and reads while the game runs: `logs/`, `mods/` (Remix mods),
`captures/`, and, when a game uses them, `colorgrade/` and `weather/`. `rtx.conf` (the game's Remix settings) and
`user.conf` (your settings) sit in the game folder.

!!! note "When the game does not pick up `d3d9.dll`"
    Some games load `d3d9.dll` from another folder (for example a `bin` subfolder), and a few do not load it from the
    game folder at all. For 32-bit games, the bridge's launcher, `NvRemixLauncher32.exe`, starts the game with the
    bridge injected: `NvRemixLauncher32.exe <game executable> <launch options>`. The release zip does not include it;
    it comes with the [development builds](#development-builds) and the bridge build. See
    [the bridge's README](../../bridge/README.md).

## First launch

The first launch compiles the runtime's shaders. A **Compiling shaders...** screen shows the progress and holds the
game's input until every shader is ready. It also appears after an update or a graphics driver change, and is skipped
when the shaders are already cached. The runtime keeps its compiled pipelines in `<game exe>.remix-pipeline-cache`, so
later launches start faster.

The first time Remix Plus runs in a game, a welcome window shows the key that opens the menus. **Never Show This
Again** (or Esc) hides it for that game.

Next: [the Alt+X menu](alt-x-menu.md) and [presets and performance](presets-and-performance.md).

## Mods

Remix mods go in `rtx-remix/mods/<ModName>/`. Installing them, the load order and mod managers are covered in
[Installing Remix mods](../../documentation/RemixModsForPlayers.md).

## Mod managers and the `trex` folder

Mod Organizer 2's Root Builder skips folders whose names start with a dot, so `.trex` may never reach the game folder.
The bridge handles this: when there is no `.trex` folder and there is a `trex` folder, it loads the runtime from
`trex`. With Root Builder, rename `.trex` to `trex` in the mod's `Root` folder.

When the bridge cannot start its server (`NvRemixBridge.exe`), it shows a message naming the missing file and exits,
instead of leaving the game without a window. An antivirus that quarantines the file causes this too.

## Development builds

Every change to the source is also built on GitHub Actions. Those development builds are not releases: they have
the newest changes and the newest bugs. They come as two packages, laid out differently from the release zip:

- `rtx-remix-for-x86-games-...`: for 32-bit games. The bridge's `d3d9.dll` and `NvRemixLauncher32.exe` at the top,
  the runtime in `.trex`. Copy every file next to the game's executable.
- `rtx-remix-for-x64-games-...`: for 64-bit games. The runtime at the top, plus a `d3d11-forwarders` folder.

### The `d3d11-forwarders` folder

The x64 development build's `d3d11-forwarders` folder holds `d3d11.dll` and `dxgi.dll` for Remix API plugins that
render a D3D11 game. The v2.0.0 release does not have them. Copy them next to `d3d9.dll` **only when a plugin's
instructions say so**. Any D3D11 game that finds them in its folder runs its D3D11 calls through Remix, without path
tracing.

## Update

1. Close the game.
2. Copy the new files in the same way as the install, replacing every file. For a 32-bit game, replace the `.trex`
   folder completely.
3. Start the game. The shaders compile again once, behind the progress screen.

Your settings in `user.conf`, the game's `rtx.conf` and your mods stay as they are. Check the
[changelog](../../docs/CHANGELOG.md) for settings that changed.

## Uninstall

1. Close the game.
2. Restore the backup from the install, or delete the files you copied: for a 32-bit game the bridge's `d3d9.dll` and
   the `.trex` (or `trex`) folder; for a 64-bit game `d3d9.dll` and the other files from `game folder/.trex`.
3. Optionally delete `rtx-remix/` (logs, mods, captures), `user.conf` and `<game exe>.remix-pipeline-cache`. Keep
   `rtx.conf` and `rtx-remix/mods/` if a game mod shipped them and you plan to reinstall.

If you replaced a file the game shipped with (some games include their own `d3d9.dll`), restore it from the backup or
let the game's launcher verify its files.
