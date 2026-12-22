# Performance overlay and ray views

Remix Plus can show how fast a game runs, and where in the picture rays are expensive and why. These tools are for players who want to know what limits their frame rate, and for mod authors who want to find the mesh or the texture that slows a place down.

- They are part of every release build and need no special setup.
- They work in every game that Remix renders: D3D9 games, also through the 32-bit bridge, and games that use the Remix API.
- They work on NVIDIA, AMD and Intel cards. Where a card cannot do something, the menu says so.
- They are off by default and cost nothing while they are off.

## Where to find them

Press **Alt + X**, open the **Developer Settings Menu**, and open the first section of the **Rendering** tab: **Performance Overlay and Ray Views**.

## The performance overlay

The overlay shows on top of the game how fast it runs, also while no menu is open.

Press **Alt + F** to show or hide it, or tick **Show Performance Overlay**. The checkbox is also in the player menu, on the **General** tab. The overlay's settings are saved to `user.conf` with your other settings.

| Line | What it means |
|---|---|
| Frames per second | How many frames the game and Remix rendered in the last half second. |
| Rendered, shown | With frame generation on, the overlay names both numbers. Only the *rendered* frames react to your mouse and keyboard. The *shown* number adds the generated frames between them. |
| ms per frame | The time from one rendered frame to the next. 16.7 ms is 60 frames per second, 33.3 ms is 30. |
| The graph | Every rendered frame of the last 10 seconds. A tall bar is a frame that took long, which you feel as a stutter even when the average is good. The number in the corner is the time at the top of the graph. |
| Slowest in 10 seconds | The longest of those frames. Its bar has the same color as this line. |
| Graphics card | The time the card worked on each frame, and how much of the time it was busy. |
| Video memory | How much is used, and how much is left before the driver starts to move data out of it. Other programs count as well. |

What to do with it:

- **The graphics card is 95 % busy or more.** It limits the frame rate. Choose a lower upscaler mode or graphics preset (see [presets and performance](../wiki/players/presets-and-performance.md)), or look for the expensive part of the picture with a [ray view](#the-ray-views).
- **The graphics card is far less busy.** Something else limits the frame rate: the game's own work on the processor, V-Sync or a frame rate limit. Lower graphics settings do not help then.
- **Hardly any video memory is free.** Expect stutter and blurry textures. Close other programs, or use fewer or smaller replacement textures.
- **Single tall bars in the graph.** The game loads something, or shaders compile. The log names the long frames, see [below](#lines-in-the-log).

**Also List the Most Expensive Passes** adds the parts of the picture that take the graphics card the most time, grouped under plain names such as "Direct light" or "Upscaling". They are averages over the last four measured frames, and one frame in 30 is measured. The runtime takes these measurements for its log with the overlay off as well, so the list adds no measuring cost.

The overlay is not in screenshots taken with the Remix screenshot key. If it hides a part of the game's own interface, choose another corner or a smaller size. The [DXVK HUD](../wiki/developers/debugging.md#frame-captures-and-profilers) (Alt + H) is a separate, more technical display in the top left corner.

The options are `rtx.perfOverlay.*` in [RtxOptions.md](../RtxOptions.md).

## The ray views

A ray view replaces the picture with colors that show what the rays of the camera meet at each pixel.

## Lines in the log

The log of a session holds the numbers behind these tools (`remix-dxvk.log`, see [logs and crash reports](../wiki/players/logs-and-crash-reports.md)).

- `[Perf]`, every 30 seconds: the frame rate, and a sentence that says what holds it back.
- `[PerfSlow]` and `[PerfSummary]`: details of slow stretches, and a summary of the session.
