# Free camera

The free camera flies through the scene on its own. It starts where the game's camera is, and the game's camera no longer moves it after that. The game keeps running and keeps drawing from its own camera.

It works in every game that Remix renders, both D3D9 games and games that use the Remix API.

## Using it

Open the developer menu, go to the Camera section and turn on **Free Camera On** under **Free Camera**. Close the menu to fly.

| Control | Action |
|---|---|
| Mouse | Look around |
| W, S | Move forward and back |
| A, D | Move left and right |
| E, Q | Move up and down |
| Mouse wheel | Change the movement speed |
| Left Shift (hold) | Move four times as fast |
| C (hold) | Move at a quarter of the speed |
| I, K | Look up and down |
| J, L | Look left and right |
| U, O | Lean left and right |
| R | Level the horizon |
| Home | Jump to the game's camera |
| Middle mouse button | Switch between moving the camera and playing the game |

Every key can be changed under **Free Camera Keys**. While the menu is open, hold the left mouse button outside of it to look around.

### Playing the game while the camera stays

The keyboard and mouse either move the camera or play the game. The middle mouse button switches between the two, and a short note on the screen and a sentence in the menu say which one is active:

- "You are moving the camera."
- "You are playing the game. The camera stays where it is."

While you move the camera, Remix holds back the game's keyboard and mouse input, so the player character stands still. Whether it can do so depends on the game:

| Game | Input is held back |
|---|---|
| 32-bit D3D9 games, which run through the bridge | Yes |
| 64-bit D3D9 games and games that use the Remix API | Only with **Hold Game Input in Native Hosts (restart)** under Developer Options (`rtx.holdGameInputInNativeHosts`), and after a restart of the game |
| Games of the second kind that read input through DirectInput or buffered raw input | No |

Where Remix cannot hold back the input, your keys and mouse move the camera and the player at the same time. The menu says so. Gamepad input is never held back.

The game also gets its input back while it draws no 3D scene, as in its main menu or on a loading screen.

**Hold Back Game Input While Moving the Camera** turns the hold off. **Lock the Camera in Place** holds the view still and gives the keyboard and mouse to the game.

### Movement

- **Keep the Horizon Level** turns the camera around the world's up direction and stops it before it looks straight up or down. Off, the camera turns around its own axes without limits, so it can loop over and fly upside down.
- **Stay at the Same Height When Moving Forward** keeps the height when the camera looks up or down.
- **Movement Smoothing** and **Turn Smoothing** set how softly the camera starts, stops and turns. 0 reacts at once.
- **Follow the Game Camera's Movement** moves the camera along with a walking character. It keeps its own view direction.
- **Glide Back to the Game Camera** moves the view back over up to 3 seconds when the free camera is turned off. With 0, it cuts back.
- **Jump to Game Camera** moves the free camera to where the game's camera is now and levels the horizon.
- **World Up Direction** tells the free camera which way is up. Change it when turning left and right tilts the horizon.

### Lens

The **Lens** section sets the field of view, from 5 to 150 degrees. The number in millimeters is the matching lens of a full-frame camera. The mouse turns the camera slower while it is zoomed in.

**Blur the Background** is the depth of field effect. **Focus This Camera by Hand** gives the camera a focus distance and an aperture of its own. **Focus on the Center of the Screen** measures the distance there once and keeps it. The lens settings last until the free camera is turned off.

### First-person weapon and hands

**Hide the First-Person Weapon and Hands** hides them while the free camera is on. It needs Remix's view model support (`rtx.viewModel.enable`), because the weapon is an ordinary object of the scene without it.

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

Turning rotates around the world's up direction, and tilting rotates around the camera's horizontal right axis. The tilt stops at 89.5 degrees, so the camera cannot flip over. The roll is the angle between the camera and a level one with the same view direction. Turning and tilting keep it.

With free rotation, one rotation around the camera's own axes is multiplied onto the quaternion instead.

### Frame rate

Keys set a target speed, which the camera follows with an exponential delay. Each step uses the exact distance that this delay covers, not the speed at the end of the step. Smoothed turns spread each mouse movement over time, and the camera always ends up turned by the full angle.

A turn is applied half before and half after the move, so a curve has the same shape at any frame rate.

### Where it enters a frame

`ImGUI::update` reads the input once per menu frame (`RtFreeCamera::readInput`). `RtCamera::update` advances the pose once per rendered frame, for the Main camera only, and stores the free view in a second set of matrices (`MatrixType::FreeCam*`). The getters of `RtCamera` return that set by default. Code that needs the game's own view or projection passes `freecam = false`, as anti-culling, the view model and the frontends do.

`RtCamera::isFreeCameraEnabled()` tells whether the current frame renders with the free camera. The option `rtx.camera.enableFreeCamera` can change in the middle of a frame, so render code does not read it.

The free camera's projection is the game's projection with its x and y scale changed to the free camera's field of view. Depth range, offsets and jitter stay the same.

When the free camera starts, the last frames of the game's camera become its history, so the picture does not reset. A jump of the view restarts the temporal effects. A glide back does not, since it ends exactly at the game's view.

When the host moves its render origin, the pose moves with it, so the camera keeps its place in the world.

### Input

The overlay window receives the mouse as raw input, and a game that registers the mouse itself receives it instead. Both add to the same counter in `GameOverlay`. The camera uses these movements while it holds the mouse, and the cursor is moved back to the middle of the window when it comes near an edge. Without raw input the cursor's own movement turns the camera.

`ImGUI::updateGameInputHold` decides in one place whether the game gets input. The menu, the free camera and the shader wait screen can each hold it. The bridge client gets the result as a message, and the window procedure and input hooks of other games read `ImGUI::holdsGameInput`.

### Focus

`RtFreeCamera::getDofLens` hands the lens to `DxvkPostFx::dispatchDof`. A held focus is measured on the GPU by the auto focus pass in one frame and then kept in its state image, so the distance is not known to the CPU.

### Camera sequences

A camera sequence file stores the free camera as a turn in the game camera's own frame. Files that hold such a turn play back with that formula. While recording, the free view is stored as the game camera's view instead.
