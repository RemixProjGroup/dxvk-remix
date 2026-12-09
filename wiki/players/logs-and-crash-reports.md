# Logs and crash reports

Where the logs and crash dumps are, what they contain, and how to file a useful bug report.

## Where the files are

Everything is in the game's `rtx-remix/logs/` folder. The quickest way there: Alt+X > General > Help > **Details** >
**Open Log Folder**, which opens the folder with the current log selected. Under a mod manager's virtual file system
the folder can be outside the game folder, and the menu says so and shows the real path.

| File | What it holds |
| :-- | :-- |
| `remix-dxvk.log` | The runtime's log: the GPU, driver and settings at startup, warnings and errors, and the `[Perf]` lines. |
| `bridge32.log` | 32-bit games only: the bridge client, in the game's process. |
| `bridge64.log` | 32-bit games only: the bridge server, `NvRemixBridge.exe`, which runs the runtime. |
| `*.prev.log` | The same logs from the previous session. A relaunch moves each log there, so a crashed session is not lost. |
| `.sentry-native/reports/*.dmp` | Crash dumps. |
| `.sentry-native/attachments/<id>/` | Copies of the logs taken at the moment of each crash. |

A log is not truncated while the game runs. `remix-dxvk.log` stops taking ordinary lines at 20 MB; errors and status
lines are still written. Repeated diagnostic lines are written for their first 10 lines, then at most once every 5
minutes with a count.

## Useful lines in `remix-dxvk.log`

- **`[Session]`** lines give the key settings and the resolution, a status line every 60 seconds, a clean shutdown or
  a device loss.
- **`[Perf]`**, every 30 seconds of ray traced frames, says what limits the frame rate. See
  [reading the `[Perf]` line](presets-and-performance.md#reading-the-perf-line).
- **`[ModOrder]`** lines list your Remix mods and which mod wins each conflict.
- **`[Problem]`** lines repeat what the problem notice shows.
- **`[DeviceFault]`** lines, on GPUs other than NVIDIA, say what the GPU was doing when it stopped responding.

## Crash reports

When the runtime crashes on the CPU, it saves a crash dump (`.dmp`) and copies of the logs in
`rtx-remix/logs/.sentry-native/`. **Nothing is uploaded**: Remix Plus has no crash report server.

- **32-bit games**: the bridge shows a dialog as soon as the runtime's process ends, naming the crash dump folder and
  the logs folder.
- **64-bit games**: a CPU crash is reported on the next launch. A GPU crash is reported at once.
- A **GPU crash** (the graphics device is lost) ends the game on purpose and writes no crash dump. Its details are in
  `remix-dxvk.log`.
- When the [problem notice](troubleshooting.md#the-problem-notice) is on, the next launch also says "The game crashed
  last time." and names the dump.

You can delete the `.sentry-native` folder while the game is closed. Remix recreates it. How it works:
[SentryCrashReporting.md](../../documentation/SentryCrashReporting.md).

## Reporting a bug

Open an issue in the [Remix Plus issue tracker](https://github.com/RemixProjGroup/dxvk-remix/issues), not with NVIDIA
or DXVK. If a game's plugin or mod has its own support channel, check there first: the **Get Help** button in the Alt+X
menu opens it when the game names one.

Include:

- the game, how Remix is installed (32-bit with the bridge, or 64-bit), any mods or plugins, your GPU and driver
  version;
- what you did, what you saw, and a screenshot if it is a rendering problem;
- `remix-dxvk.log`, and for a 32-bit game also `bridge32.log` and `bridge64.log`. If you relaunched the game after the
  problem, send the `*.prev.log` files too;
- after a crash, the newest `.dmp` file from `rtx-remix/logs/.sentry-native/reports/`;
- your `rtx.conf` and `user.conf` if you changed settings.

For a performance problem, turn on the detailed performance logging first: `remixplus-settings.conf`, in the release
zip and in the repository as [`remixplus-settings.conf`](../../remixplus-settings.conf), holds the lines
(`rtx.profile.detailedLogging`, `rtx.profile.splitGBufferStages` and `rtx.d3d9v2.log`). Add them to the end of the
game's `rtx.conf`, play the slow part again, and send that log. They cost very little.

Some game plugins prepare one file to send, such as a zip of the logs. The Help section then names it and **Show file**
opens its folder with the file selected. Send that file as it is.
