# Linux and Proton

Running Remix Plus games on Linux with Proton or Wine: what works, the known limits and the setup steps.

Remix Plus has no native Linux build. The releases are Windows DLLs, and Wine and Proton load them in a game as
they load any Windows `d3d9.dll`. Wine and Proton pass the host's Vulkan driver through, so Remix Plus needs a Linux
Vulkan driver with ray tracing, such as NVIDIA's. Building the runtime on Linux is covered in
[Building on Linux](../developers/building-linux.md) and the [Linux guide](../../documentation/Linux.md).

## Setup

1. Install Remix Plus into the game folder as on Windows: see [Install](install.md). For a 32-bit game the bridge
   goes next to the game's executable and the runtime in `.trex`.
2. Make Wine or Proton load the Remix `d3d9.dll` from the game folder instead of its own. In Steam, set the game's
   launch options to:

   ```text
   WINEDLLOVERRIDES="d3d9=n,b" %command%
   ```

   For other launchers, set the `WINEDLLOVERRIDES` environment variable to `d3d9=n,b` for the game.
3. Start the game and press **Alt+X**.

If `rtx-remix/logs/remix-dxvk.log` is not written, Remix did not load: the game ran on Wine's or Proton's own D3D9.
Check the override and that the files are next to the game's executable.

## What to expect

- **Logs.** `remix-dxvk.log` is written under Proton too, which sets `DXVK_LOG_LEVEL=none` for every game. The logs are
  in `rtx-remix/logs/` under the game's working directory, as on Windows, and the log records the Wine version. See
  [logs and crash reports](logs-and-crash-reports.md).
- **Settings.** `rtx.conf` and `user.conf` are read from the game's working directory, which for most launchers is the
  folder of the game's executable. A `dxvk.conf` left in the game folder for Proton's own DXVK applies to Remix too.
- **NVIDIA driver.** Under Wine or Proton, the runtime's minimum NVIDIA driver check uses the Linux minimum (525.60)
  instead of the Windows one.
- **DLSS in D3D11 games.** D3D11 games that use the `d3d11.dll` and `dxgi.dll` forwarders with a Remix API plugin get
  DLSS and Ray Reconstruction under Proton: the forwarded DXGI gives Proton's NVAPI the Vulkan instance it needs.
- **Crash dialogs.** When a game crashes, Wine may show its own crash dialog first. Remix's own crash dumps are written
  as on Windows.

<!-- UNVERIFIED: whether DLSS, Ray Reconstruction and frame generation need extra Proton settings (such as an NVAPI switch) for D3D9 games. Nothing in the repository says. -->

## Known issues

- A runtime **built on Linux** (rather than a release) does not load Remix Logic graphs yet. Releases
  are built on Windows and are not affected.
