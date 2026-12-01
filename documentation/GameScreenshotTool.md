# Delayed game screenshots

`scripts/capture-game.ps1` launches a game with Remix's existing GPU screenshot
hook. It captures the image immediately before presentation, including the game
UI, without reading the desktop or sending input. The runtime must already be
installed. Obtain permission to launch before running it on someone else's GPU.

```powershell
.\scripts\capture-game.ps1 -Executable 'D:\Games\Example\game.exe' `
  -OutputDirectory 'D:\Captures\menu-001' -WarmupSeconds 30 `
  -PythonPath 'C:\Python\python.exe' -StopAfterCapture
```

The output directory must be new or empty. The script copies `rtx.conf` there,
sets a temporary frame cap, and requests the presented image at
`WarmupSeconds * FrameRateLimit`. This provides at least that many seconds of
rendered frames; loading and slow rendering can extend the delay. Increase
`-TimeoutSeconds` (default 120) for slow startup. It does not detect menu or level
readiness. Use `-Arguments` for game-specific startup arguments, and
`-RtxConfig` or `-WorkingDirectory` when they differ from the executable directory.

The original config is left intact, and launch environment variables are
restored immediately. Games can still update their own saves or settings; pass
an isolated profile using the game's own startup arguments when needed.
`-StopAfterCapture` closes only the launched game on completion or timeout.
Without it, the game remains open. A bridge should exit when its client closes.

Outputs include the original DDS in `images/`, a `capture.json` manifest, and
available runtime logs. Supplying `-PythonPath` enables PNG decoding and image
statistics through Pillow (`python -m pip install Pillow`). A black or uniform
image is reported explicitly. A nonuniform image alone does not prove that a
3D scene loaded or that ray tracing ran; inspect the image and camera logs.

This uses `DXVK_DUMP_SCREENSHOT_FRAME`, `DXVK_SCREENSHOT_PATH`, and
`RTX_TAKE_PRE_PRESENT_SCREENSHOT_FRAME`. No runtime rebuild or new option is
needed. Avoid launching another instance of the same game during capture.

`-CaptureStage Raytraced` captures Remix's tone-mapped ray-traced output before
the game's later raster passes instead of the presented image. This can reveal
whether later compositing hides the ray-traced scene. It requires an actual
ray-traced output at the selected frame; a raster fallback does not count as
success. Automated launches suppress blocking Remix dialogs, including the
first-use guide, through the existing automation environment setting. The
parent environment and normal game preferences are preserved.

Floating-point RGBA16F DDS captures are decoded into an sRGB PNG preview. The
original DDS retains the unmodified linear values for further analysis.
