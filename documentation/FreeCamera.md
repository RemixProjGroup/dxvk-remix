# Free camera

The free camera flies through the scene on its own. It starts where the game's camera is, and the game's camera no longer moves it after that. The game keeps running and keeps drawing from its own camera.

It works in every game that Remix renders, both D3D9 games and games that use the Remix API.

## Using it

Press **Ctrl + Alt + C**, or open the developer menu and press **Open Camera Window** in the Camera section of Dev Settings. Press **Start Free Camera** in the window.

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
| N | Add a key to the camera path |
| P | Play or stop the camera path |
| M | Start or stop recording your movement as a path |
| H | Hide everything that Remix draws over the picture, or bring it back |
| Middle mouse button | Switch between moving the camera and playing the game |
| Ctrl + Alt + C | Open or close the camera window |
| Right mouse button (hold), while the window or the menu is open | Look around |

Every key can be changed under **Keys** on the window's Move tab. The list warns when a key also does something else in Remix. A key that also takes or copies a screenshot only does that, so the camera does not move while you take a picture.

### The camera window

The camera window holds all controls of the free camera. It can be moved and resized, and it keeps its place and size after a restart of the game (in `imgui.ini`). Opening it hides the developer menu.

- **Show Remix Menu** opens the developer menu beside the window, and **Hide Remix Menu** closes it again.
- **Close** closes the window. The free camera stays on, and the mouse turns the camera without a held button.
- **Play the Game** closes the window and gives the keyboard and mouse to the game. The middle mouse button brings both back.
- **Take Screenshot** saves the next frame, and **Copy Screenshot to Clipboard** puts it on the clipboard without a file. The window and the menu are not in the image. The game's own interface is. Copying has no key until you set **Copy Screenshot Key** under Keys.

With the window open, the keys still move the camera, except while you type in a text field. Hold the right mouse button outside of the window to look around. The cursor comes back to where it was when you release the button. The mouse wheel changes the speed when the cursor is outside of the window.

Who gets the cursor, the keyboard and the mouse:

| What is open | Cursor | Keyboard and mouse |
|---|---|---|
| The window, the menu, or both | Shown, and hidden only while the right mouse button turns the camera | Remix, and the camera's keys while it is on |
| Neither, and you are moving the camera | Hidden | The camera |
| Neither, and you are playing the game, or the camera is off or locked | The game decides | The game |

The menu hotkey (Alt + X) opens and closes the menu as always, and the window stays as it is. The graphics settings menu covers the whole screen, so the window waits behind it. The window is always closed when the game starts.

### Playing the game while the camera stays

The keyboard and mouse either move the camera or play the game. The middle mouse button switches between the two, and a short note on the screen and a sentence in the menu say which one is active:

- "You are moving the camera."
- "You are playing the game. The camera stays where it is."

The window closes while you play the game, because it needs the cursor. It opens again when you switch back.

While you move the camera, Remix holds back the game's keyboard and mouse input, so the player character stands still. Whether it can do so depends on the game:

| Game | Input is held back |
|---|---|
| 32-bit D3D9 games, which run through the bridge | Yes |
| 64-bit D3D9 games and games that use the Remix API | Only with **Hold Game Input in Native Hosts (restart)** under Developer Options (`rtx.holdGameInputInNativeHosts`), and after a restart of the game |
| Games of the second kind that read input through DirectInput or buffered raw input | No |

Where Remix cannot hold back the input, your keys and mouse move the camera and the player at the same time. The menu says so. Gamepad input is never held back.

The game also gets its input back while it draws no 3D scene, as in its main menu or on a loading screen. Close the camera window to use the game's menus.

**Hold Back Game Input While Moving the Camera** turns the hold off. **Lock the Camera in Place** holds the view still and gives the keyboard and mouse to the game.

### Movement

These settings are on the window's Move tab.

- **Keep the Horizon Level** turns the camera around the world's up direction and stops it before it looks straight up or down. Off, the camera turns around its own axes without limits, so it can loop over and fly upside down.
- **Stay at the Same Height When Moving Forward** keeps the height when the camera looks up or down.
- **Movement Smoothing** and **Turn Smoothing** set how softly the camera starts, stops and turns. 0 reacts at once.
- **Follow the Game Camera's Movement** moves the camera along with a walking character. It keeps its own view direction.
- **Glide Back to the Game Camera** moves the view back over up to 3 seconds when the free camera is turned off. With 0, it cuts back.
- **Jump to Game Camera** moves the free camera to where the game's camera is now and levels the horizon.
- **World Up Direction** tells the free camera which way is up. Change it when turning left and right tilts the horizon.

### Gamepad

**Move the Camera With a Gamepad** under **Gamepad** on the Move tab is off by default. The keyboard and mouse keep working beside it.

| Control | Action |
|---|---|
| Left stick | Move |
| Right stick | Look around |
| Right trigger, left trigger | Move up and down |
| Shoulder buttons | Lean |
| D-pad up, down | Move faster and slower |
| D-pad right, left | Zoom in and out |

The gamepad only moves the camera while you are moving the camera, not while you play the game. Remix cannot hold back a gamepad's input from the game, so the player character may move at the same time. It works with gamepads that Windows or Wine offer through XInput.

### Saved positions

**Saved Positions** on the Move tab keeps places with their view direction and lens. Type a name and press **Save This Position**. Each position has its buttons:

- **Jump** moves the camera there at once.
- **Glide** moves it there in a straight line over the **Glide Time**. Moving the camera with the keys stops the glide.
- **Delete** removes it. **Bring Back** restores the last one that you deleted.

Click a name to change it. The positions are in the file `Saved Positions.txt`, so they are still there after a restart. A focus that was measured at the center of the screen is not saved, because only the GPU knows its distance. Set the focus distance by hand to keep it.

### Camera paths

The **Path** tab moves the camera through keys. A key holds a time, a place, a view direction and a lens.

To make a path, move the camera to where it starts and press N or **Add a Key Here**. Move on and add more keys. Each new key comes three seconds after the last one, which **Seconds Between New Keys** changes. Press P or **Play** to watch it. While a path plays, the keys and the mouse do not move the camera.

**Record My Movement as a Path**, or M, turns the way you move the camera into a path. It keeps only the keys that the movement needs. A recording can last up to 10 minutes. This is no video recording.

The timeline shows the keys and a red marker for the current time:

| Action | Result |
|---|---|
| Drag next to the keys | The camera moves along the path |
| Click a key | Selects it |
| Double-click a key | The camera goes there |
| Drag a key | Changes its time |
| Shift + drag a key | Moves all later keys along |
| Mouse wheel | Shows more or less time |
| Shift + mouse wheel | Shows an earlier or later part |
| Ctrl + Z, Ctrl + Y | Undo and redo |

A new key goes to the red marker. With the marker at the end, the path gets longer. With the marker in the middle, the key goes between its neighbors.

The selected key can be changed:

- **Set to Current View** gives it the place, view direction and lens that the camera has now.
- **The Camera Comes Here** sets the way from the key before: on a smooth curve, in a straight line, or with a cut. With a cut, the camera waits at the key before and then jumps.
- **Slow Down Here** lets the camera come to rest at the key.
- Its name, time, field of view and position can be typed. Ctrl + click on a slider to type a number.

These settings change the whole path:

- **Length** makes it faster or slower. **Playback Speed** only changes how it plays now.
- **Move at One Speed** keeps the speed the same from start to end, however the keys are spread. The times of the keys then follow from their places, so keys cannot be dragged.
- **Start Slowly** and **End Slowly** let the camera speed up and slow down at the ends.
- **Repeat** plays it again and again. When the last key has the same view as the first one, it repeats without a jump. A button adds such a key.

While the window is open and the path does not play, the path is drawn over the picture with a small camera at each key. It is also visible through walls. Screenshots never show it.

**Files** saves the path under a name and opens saved ones. Opening a path, starting a new one and recording replace the path that is open. **Undo** brings it back.

### Lens

The **Lens** tab sets the field of view, from 5 to 150 degrees. The number in millimeters is the matching lens of a full-frame camera. The mouse turns the camera slower while it is zoomed in.

The buttons from 14 mm to 200 mm set common lenses.

**Keep the Subject's Size While Zooming** is a dolly zoom. Type the distance to the subject, or take over the focus distance. The camera then moves closer or away while you change the field of view, so the subject stays as large and the background seems to move. A camera path between two such views keeps the size only roughly. Record the zoom as a path, or add more keys, to keep it closely.

**Blur the Background** is the depth of field effect. **Focus This Camera by Hand** gives the camera a focus distance and an aperture of its own. **Focus on the Center of the Screen** measures the distance there once and keeps it. The lens settings last until the free camera is turned off.

### Exact numbers

**Exact Numbers** on the Move tab shows the position in the game's world, the heading, the tilt, the lean and the field of view, and lets you type them. A number applies when you press Enter or leave the field. A heading of 0 looks along the world's x axis, and turning right adds to it.

### Guides

The **View** tab draws guides over the picture while the free camera is on: lines at the thirds, a mark in the center, frames around 90 and 80 percent of the picture, and dark areas around a picture of another shape, such as 2.39:1. The other guides follow that shape. Guides are not in screenshots, so a screenshot always shows the whole screen.

### A clean picture

Press H, or **Hide Everything From Remix** on the View tab, to hide the window, the menu, the guides, the path, all notes and the DXVK HUD. The camera keeps working, and so does a path. H brings everything back, and so do opening a menu or the window and turning the camera off. While you play the game, H belongs to the game. Screenshots are clean in any case, so this is for video recording programs.

Remix cannot hide the game's own interface in general. Turn it off in the game if it offers that. In D3D9 games, **Skip What the Game Draws After the Scene** (`rtx.skipDrawCallsPostRTXInjection`) can help. It also hides the game's menus, and it stays on until you turn it off.

### First-person weapon and hands

**Hide the First-Person Weapon and Hands** on the View tab hides them while the free camera is on. It needs Remix's view model support (`rtx.viewModel.enable`), because the weapon is an ordinary object of the scene without it.

### Starting away from the game's camera

`rtx.camera.freeCameraPosition`, `rtx.camera.freeCameraYaw` and `rtx.camera.freeCameraPitch` place the free camera at an offset from the game's camera when it starts. Flying does not change these options. If an old configuration holds an offset that you do not want, **Start and Stop** on the Move tab shows **Clear the Saved Start Offset**.

### Objects missing from the view

A game draws only what its own camera sees. Anti-culling keeps the rest of the scene, see [AntiCullingSystem.md](AntiCullingSystem.md#free-camera).

## How it works

### Pose and axes

`RtFreeCamera` (`rtx_free_camera.cpp`, with its window in `rtx_free_camera_window.cpp`) keeps a pose in world space: a position in double precision and a unit quaternion that gives the camera's right, up and forward axes. The maths is in `rtx_free_camera_math.h`, which needs no device, so `tests/rtx/unit/test_free_camera_math.cpp` covers it.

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

### Camera paths

`rtx_camera_path.h` holds the path and its curves and needs no device, so `tests/rtx/unit/test_camera_path.cpp` covers them. `CameraPathEditor` plays, records and edits the path.

| Part of the view | Curve |
|---|---|
| Position | Centripetal Catmull-Rom spline through the keys. It does not loop or overshoot where keys are unevenly spaced |
| Speed along the spline | Monotone cubic (Fritsch and Butland) of the distance over time. The distance comes from the length of the spline, so the camera never goes back |
| View direction | Bezier curve on the sphere of rotations, whose turning speed at a key is the same on both sides |
| Field of view, focus, aperture | Monotone cubic of the logarithm. The field of view counts as focal length, so a zoom looks even |

When no key leans, the view is leveled after the blend, so the horizon stays level between keys. At one speed, the times of the keys between two cuts are replaced by their distance along the spline.

A path is evaluated from its time alone, so a frame at a given time is the same in every run. A cut key restarts the temporal effects in its frame, and so does a start of the playback that moves the view by more than 2 meters or 20 degrees.

A recording takes ten views per second. Then the path starts with the first and the last view, and the view that is furthest off is added until the path stays within 2 centimeters and a quarter of a degree of all of them.

### Where it enters a frame

`ImGUI::update` reads the input once per menu frame (`RtFreeCamera::readInput`). `RtCamera::update` advances the pose once per rendered frame, for the Main camera only, and stores the free view in a second set of matrices (`MatrixType::FreeCam*`). The getters of `RtCamera` return that set by default. Code that needs the game's own view or projection passes `freecam = false`, as anti-culling, the view model and the frontends do.

`RtCamera::isFreeCameraEnabled()` tells whether the current frame renders with the free camera. The option `rtx.camera.enableFreeCamera` can change in the middle of a frame, so render code does not read it.

The free camera's projection is the game's projection with its x and y scale changed to the free camera's field of view. Depth range, offsets and jitter stay the same.

When the free camera starts, the last frames of the game's camera become its history, so the picture does not reset. A jump of the view restarts the temporal effects. A glide back does not, since it ends exactly at the game's view.

When the host moves its render origin, the pose moves with it, so the camera keeps its place in the world. `CameraManager` moves it before the Main camera is updated for the frame. Afterwards, a camera that follows the game's camera would already have followed it into the new origin, and the move would count twice.

### Files

Saved positions and paths are in a `CameraPaths` folder next to the game's executable. `rtx.freeCam.folder` names another folder. The files are plain text with one statement per line, and `#` starts a comment. This is the file of the saved positions:

```
camera_positions 1
up z
mirror 1
scene_scale 0.0142875
position -78740 89130 7932  0 0 0.3827 0.9239  55 focus=3.2 f=2.8 name="Bridge"
```

A position has its place in the world, the quaternion of the view and the field of view in degrees. `focus` in meters and `f` are only there when the camera had a focus of its own. Readers skip statements and details that they do not know, so later versions can add some. A line that cannot be read refuses the whole file.

A camera path has the extension `.campath`:

```
camera_path 1
up z
mirror 1
scene_scale 0.0142875
path name="Bridge"
constant_speed off
loop off
key 0    -78740 89130 7932  0 0 0.3827 0.9239  55  smooth 1
key 4.5  -79130 89435 7948  0 0 0.5 0.866      50  straight 0  focus=3.2 f=2.8
key 8    -79460 89695 7942  0 0 0.6088 0.7934  45  cut 1  name="End"
```

A key starts with its time in seconds. After the view come the way from the key before (`smooth`, `straight` or `cut`) and how far the camera slows down there, from 0 to 1. Keys are sorted by time. The menu says when a path was saved in a game with another up direction, handedness or scene scale.

Places are in the world: the place in the host's coordinates plus its render origin. A host that publishes its origin (`rtx.worldOrigin.enable`) gets the same places after a restart. A host that only reports how its origin moves starts at zero in every session, so its files only fit while the origin starts at the same place.

The code is in `rtx_camera_shot.h`, which needs no device, and `rtx_camera_files.cpp`. `tests/rtx/unit/test_camera_path.cpp` covers the format.

### Input

The overlay window receives the mouse as raw input, and a game that registers the mouse itself receives it instead. Both add to the same counter in `GameOverlay`. The camera uses these movements while it holds the mouse, and the cursor is moved back to the middle of the window when it comes near an edge. Without raw input the cursor's own movement turns the camera.

`ImGUI::updateGameInputHold` decides in one place whether the game gets input. The menu, the camera window, the free camera and the shader wait screen can each hold it. `RtFreeCamera` never has its window open while the user plays the game, so the window can hold the input whenever it is open. The bridge client gets the result as a message, and the window procedure and input hooks of other games read `ImGUI::holdsGameInput`.

### Focus

`RtFreeCamera::getDofLens` hands the lens to `DxvkPostFx::dispatchDof`. A held focus is measured on the GPU by the auto focus pass in one frame and then kept in its state image, so the distance is not known to the CPU.

### Camera sequences

A camera sequence file stores the free camera as a turn in the game camera's own frame. Files that hold such a turn play back with that formula. While recording, the free view is stored as the game camera's view instead.
