# Remix Plus Mobile

Path tracing for Android games through the Remix Plus API. It lives in this folder and builds on its own; the desktop runtime does not change. One library,
`libRemixPlusMobile.so`, does the work, and an app installs it into games:

- **The runtime** implements the Remix Plus C API on Vulkan ray query, with its own path tracer and denoiser. API reference: [docs/MobileApi.md](docs/MobileApi.md).
- **The wrapper** is an Android OpenGL ES layer. It watches a game's draw calls, rebuilds the 3D scene through that API, and draws the traced picture under the game's UI.

- **The app** (`app/`) finds the games on the phone, blocks those with anti-cheat, and puts the wrapper into one you choose.

![The same program without and with the wrapper](docs/compare.png)

Status: 0.3, a test build. One game has run with ray tracing on a phone with a Snapdragon 8 Gen 3, and its picture had errors that this version addresses. The fixes have not been confirmed on a phone. The wrapper was tested on Linux, where Mesa drew the games and a software Vulkan driver traced them, through the same layer entry points Android calls.

## What it needs

- A phone GPU with `VK_KHR_ray_query`, for example Adreno 740, Immortalis-G715, Xclipse 920. [Which devices work](docs/Compatibility.md) has a list, and the app opens it too. Without it the game renders as usual and the log says why.
- Android 13 or later is the safe choice. The layer interface exists since Android 10, but the Vulkan loader has to offer version 1.2.
- A game that renders with OpenGL ES 2 or 3. **Vulkan games are not covered.** Many Unity and Unreal games use Vulkan; a build of your own can be switched to GLES.
- A game that lets Android load the wrapper. The app takes care of that by installing a changed copy. A debuggable build of your own works without a change, see "Without the app".

Change only games you are allowed to change, and keep changed copies away from online matches.

## The app

![The app](docs/app.png)

1. Install `RemixPlusMobile.apk`. Play Protect may warn, since the app comes from outside the Play Store and installs other apps.
2. Allow it to turn the wrapper on. This is needed once, from a PC with USB debugging:
   `adb shell pm grant remixplus.mobile.app android.permission.WRITE_SECURE_SETTINGS`
   Xiaomi phones also need "USB debugging (Security settings)". On a rooted phone the app can do this step itself.
3. Tap a game under "Can get Remix Plus", read what will happen, and install.
4. Start the game from the app with **Play with Remix Plus**.
5. If nothing changes, come back to the app and tap the game. It says what happened in the last run, and **Copy report** puts the details on the clipboard for a bug report.

After an update of the app, games that already have Remix Plus show **Update**. That puts the new wrapper in and keeps their saves.

**What installing does.** The app keeps the game's original files, makes a copy with the wrapper and one manifest flag, signs it with a key made on the phone, and asks Android to swap the two. Android does not update an app to another signature, so the game is uninstalled first. **That deletes its saves and settings on the phone.** "Put the original back" reverses it, with the same loss. Uninstalling the app deletes the stored originals.

**What it blocks.** Nothing can be installed on a phone that cannot ray trace. Apps that stream games or run PC games are not offered. A game cannot be selected when its files or its name match a known anti-cheat or tamper protection product (`AntiCheat.java`), or when its files cannot be read. The check knows products by the files they ship. It can miss a new one, so it is not a guarantee.

**What can go wrong.** Games that check their own signature, Play licensing or Play Integrity may refuse to start. Purchases may stop working. The Play Store no longer updates the copy. Unity games are asked to use OpenGL when started from the app. Games that only have Vulkan look the same as before.

## The menu

Tap the tab on the screen edge to slide the Remix menu in. Drag the tab to move it, also to the other side. Settings apply while the game runs.

![The touch menu](docs/menu.png)

- **Ray tracing switch:** compare with the plain game at any time.
- **Quality:** Fast, Balanced and High presets, resolution, bounces, rays, noise filter.
- **Light:** exposure, sun, sky and glow.
- **Textures:** tap a texture and mark it as World, UI, Sky or Ignore, like texture tagging on the desktop.
- **Stats:** frame rate, ray tracing time, and which draws were left out and why.

**Undo** and **Save** appear once something changed. Save writes to `remix_mobile.conf` on the phone and keeps your comments.
Touches outside the menu still go to the game. The touch part needs Android 12 or later. `mobile.menu = False` removes the tab.

## Without the app (Windows, debuggable games)

Run these in the `mobile` folder.

```powershell
.\tools\Build-Android.ps1                        # dist\arm64-v8a\libRemixPlusMobile.so
.\tools\Install-Layer.ps1 com.example.game       # installs and restarts the game; keeps settings saved in the menu
.\tools\Install-Layer.ps1 com.example.game -Log
.\tools\Install-Layer.ps1 com.example.game -Pull # copies settings saved in the menu to this folder
.\tools\Install-Layer.ps1 com.example.game -Remove
```

GitHub builds all ABIs as well, on every push that touches this folder (`.github/workflows/mobile-android.yml`); download the library from the run's artifacts. In your own game you can instead put the
library in `lib/arm64-v8a/` of the APK and only set the `gpu_debug_*` settings.

## When a game looks wrong

Set `mobile.logDraws = True` in `remix_mobile.conf` and follow the log.

| What you see | What to do |
| :-- | :-- |
| No change, `ray tracing is off` | The next words name what the GPU lacks. |
| No change, no log at all | The game uses Vulkan, or is not debuggable. |
| `matrices none by name` | Put the uniform names from the log into `mobile.matrix.*`. Unity, Three.js, Cocos, libGDX and the common `uMVPMatrix` styles are recognised. |
| Wrong picture on surfaces | Name the right sampler in `mobile.albedoSamplers`. |
| UI missing or inside the scene | The UI uses a perspective camera. Mark its textures as UI on the menu's Textures page. |
| Sky blocks the sun | Mark its texture as Sky in the menu. |
| The tab is there but does not react | The log says why. It needs Android 12. |
| Sideways light | `rtx.zUp = True`. |
| Too slow | Lower `rtx.resolutionScale`, then `rtx.pathMaxBounces = 0`, then try `mobile.skipRaster = True`. |

Every 300 frames the log counts the draws that were left out, by reason.

## Limits of 0.1

- Instanced draws, compute or GPU-written vertex buffers, `glVertexAttribFormat` and indirect draws are not captured.
- The traced picture goes through CPU memory once per frame. Sharing it as an `AHardwareBuffer` would remove that copy.
- Skinned characters cost a GPU wait per frame, because their posed vertices are read back.
- No normal maps, translucency, volumetrics or asset replacement.
- A game that only sends a combined matrix gets its world frame from its largest unstretched object. If that object moves, the light moves with it.

## Desktop test

On Linux, in the `mobile` folder:

```sh
cmake -S . -B build -G Ninja && cmake --build build
tests/run_desktop.sh build out      # writes out/*-raster.ppm and out/*-traced.ppm
app/test/run_tests.sh LIBRARY.so     # the app: detection, patching, install and restore; needs aapt, zipalign, apksigner
tests/touch_window/run.sh           # the Android touch window against stand-in classes; needs a JDK
```

## Building the app

`app/build_apk.sh LIBRARIES KEYSTORE PASSWORD OUTPUT.apk` builds and signs it on Linux, from the libraries of both ABIs. Use the same key for every update, or Android refuses it.
The "Remix Plus Mobile" workflow builds it too, signed with a throwaway key.

## Licenses

`public/include/remix/remix_c.h` is NVIDIA's and the Remix Plus authors' work under the MIT license in its header. `third_party/imgui` is Dear ImGui 1.91.9b (MIT, see its `LICENSE.txt`). `src/menu/roboto.inc` is a subset of Roboto Medium (Google, Apache License 2.0, see `third_party/Roboto-LICENSE.txt`). The rest was written for this project and contains no Remix Plus source. Not affiliated with NVIDIA or the Remix Plus project.
