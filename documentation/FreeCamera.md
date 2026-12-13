# Free camera

The free camera flies through the scene on its own. It starts where the game's camera is, and the game's camera no longer moves it after that. The game keeps running and keeps drawing from its own camera.

It works in every game that Remix renders, both D3D9 games and games that use the Remix API.

## Using it

Open the developer menu, go to the Camera section and turn on **Free Camera On** under **Free Camera**. Close the menu to fly.

| Control | Action |
|---|---|
| W, S | Move forward and back |
| A, D | Move left and right |
| E, Q | Move up and down |
| Left Shift (hold) | Move four times as fast |
| Left mouse button (hold) and mouse | Look around |
| I, K | Look up and down |
| J, L | Look left and right |
| Home | Jump to the game's camera |

Every key can be changed under **Free Camera Keys**.

- **Lock the Camera in Place** holds the view still, so keys and the mouse do not move it.
- **Jump to Game Camera** moves the free camera to where the game's camera is now and levels the horizon.
- **World Up Direction** tells the free camera which way is up. Change it when turning left and right tilts the horizon.

The game receives the same key presses and mouse movement as the free camera, so the player character can move while you fly.

### Starting away from the game's camera

`rtx.camera.freeCameraPosition`, `rtx.camera.freeCameraYaw` and `rtx.camera.freeCameraPitch` place the free camera at an offset from the game's camera when it starts. Flying does not change these options. If an old configuration holds an offset that you do not want, the menu shows **Clear the Saved Start Offset**.

### Objects missing from the view

A game draws only what its own camera sees. Anti-culling keeps the rest of the scene, see [AntiCullingSystem.md](AntiCullingSystem.md#free-camera).

## How it works

### Pose and axes

`RtFreeCamera` keeps a pose in world space: a position in double precision and a unit quaternion that gives the camera's right, up and forward axes. The maths is in `rtx_free_camera_math.h`, which needs no device, so `tests/rtx/unit/test_free_camera_math.cpp` covers it.

Games differ in how their view matrix relates to those axes. The free camera reads this from the game's view matrix in every frame:

- A left-handed projection looks along +z of view space, a right-handed one along -z.
- A mirrored game has a view matrix that changes handedness.
- Some games scale their view matrix.

The free view matrix is built with the same convention, so it always fits the game's projection.

### Horizon

The world's up direction is the z axis or the y axis, after `rtx.zUp` or `rtx.freeCam.worldUp`. When the game camera's own up direction points against that axis, the axis is reversed.

Turning rotates around the world's up direction, and tilting rotates around the camera's horizontal right axis. The tilt stops at 89.5 degrees, so the camera cannot flip over. The horizon is level after every step.

A turn is applied half before and half after the move, so a curve has the same shape at any frame rate.

### Where it enters a frame

`ImGUI::update` reads the input once per menu frame. `RtCamera::update` advances the pose once per rendered frame, for the Main camera only, and stores the free view in a second set of matrices (`MatrixType::FreeCam*`). The getters of `RtCamera` return that set by default. Code that needs the game's own view passes `freecam = false`.

`RtCamera::isFreeCameraEnabled()` tells whether the current frame renders with the free camera. The option `rtx.camera.enableFreeCamera` can change in the middle of a frame, so render code does not read it.

When the free camera starts, the last frames of the game's camera become its history, so the picture does not reset. A jump of the view restarts the temporal effects.

When the host moves its render origin, the pose moves with it, so the camera keeps its place in the world.

### Camera sequences

A camera sequence file stores the free camera as a turn in the game camera's own frame. Files that hold such a turn play back with that formula. While recording, the free view is stored as the game camera's view instead.
