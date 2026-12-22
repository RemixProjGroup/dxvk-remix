# Precision in large worlds

Some games place their world far from the coordinate origin: open worlds, large cells, levels laid out in absolute map
coordinates. Remix renders in 32-bit floats, like the game's own GPU code. Far from the origin those floats get coarse,
and the image starts to shake. This guide covers how to recognize that, where the precision goes, and how to fix it
on the host side and in the runtime.

## 1. Recognize it

Typical symptoms, all worse the farther the camera is from the world origin:

- Vertices swim or wobble, most visibly on characters, foliage and first-person arms and weapons.
- Seams between meshes shimmer or open up as the camera moves.
- Shadows and light edges crawl, or light leaks through thin walls.
- The denoiser or upscaler smears or ghosts in motion, because motion vectors and history are noisy.
- Contact shadows break up into acne, because rays start inside the surface they left.

**The quick test:** load the same kind of scene near the world origin and far from it. If the problem is gone near
the origin, it is precision.

A 32-bit float has 24 bits of mantissa, so the step between two neighboring values grows with the magnitude:

| Coordinate (up to twice this) | Smallest step |
| --- | --- |
| 1,024 | 0.00012 |
| 4,096 | 0.00049 |
| 16,384 | 0.0020 |
| 65,536 | 0.0078 |
| 131,072 | 0.0156 |
| 262,144 | 0.031 |

Compare the step with the size of the detail that shakes. At 100 units per meter, a 0.0156-unit step is 0.16 mm,
which sounds small, but every float operation can add another rounding of that size. A vertex that goes through a few
matrix products, a skinning blend and a camera transform ends up several steps off, in a different direction each
frame, and the camera sees that up close.

## 2. Where the precision goes

These are the places that most often lose it:

- **Matrices composed in float at world magnitude.** `view * world` computed in float rounds the large translations
  before they cancel. Compose in double and convert the result.
- **Skinning in world space.** Bone matrices with world-space translations are blended per vertex on the GPU in float.
  Every bone carries the full magnitude, and the blend rounds each of them.
- **The first-person view model.** Arms and weapons are drawn right in front of the camera, so even a tiny error is
  large on screen. If the game composes them with the absolute camera position, they wobble first.
- **Fixed ray offsets.** A ray that starts at a surface is pushed off by a small offset. When that offset is smaller
  than the coordinate step, the ray starts inside the surface.
- **Temporal history.** Motion vectors are differences of two nearly equal large numbers, so their error is the full
  coordinate step.

## 3. The fix: keep the numbers small near the camera

Render everything relative to a **render origin** near the camera instead of the world origin. Render position plus
origin equals the absolute position. Near the camera the render positions are small, so the float step there is
fine again.

On the host side:

1. **Pick the origin on a grid.** Snap it to a multiple of a power of two in render units, for example 4096. A shift
   by a power-of-two multiple is exact in float, so every position moves by exactly the same amount.
2. **Move it rarely.** Move the origin only when the camera is a full grid step away from it, so a camera standing at
   a cell border doesn't move it back and forth. Shifts are cheap but not free.
3. **Subtract in double, then convert.** Compute `absolute - origin` in double precision and convert the small result
   to float. Converting the absolute value first throws away the precision you are trying to keep.
4. **Skinned meshes:** send bone matrices relative to an anchor near the actor, and put the anchor in the instance
   transform. The bones then hold small numbers, and the GPU blend stays exact.
5. **The view model:** compose its transform relative to the camera, in double, so it doesn't depend on where in the
   world the camera is.
6. **One origin per frame.** Everything sent in a frame uses that frame's origin: camera, instances, lights and any
   world-space parameters such as a water height.

## 4. Telling Remix about the origin

Remix needs to know when the origin moves. Otherwise a shift looks like the whole world teleporting, and temporal
history (denoiser, upscaler, ReSTIR, caches) breaks for that frame. Three mechanisms exist; use whichever fits the host.

**Game values.** With `rtx.worldOrigin.enable` on, publish the origin in render units before each `SetupCamera`. The
runtime moves the camera and instance history with it. See section 4.9 of
[RemixApi-Migration.md](RemixApi-Migration.md).

```c
remix.SetGameValue("__mcrtx.world_origin.x", "4096.0");
remix.SetGameValue("__mcrtx.world_origin.y", "-8192.0");
remix.SetGameValue("__mcrtx.world_origin.z", "0.0");
remix.SetupCamera(&camera);
```

**The origin shift frame event.** Chain `remixapi_CameraInfoFrameEventsEXT` on the main camera with
`REMIXAPI_CAMERA_FRAME_EVENT_ORIGIN_SHIFT` and the shift in `originShift` (new = old + `originShift`). The runtime
then treats the move as neither camera motion nor a camera cut. See section 4.10 of the same guide.

**Retained instances.** `DrawRetainedInstances(sceneOrigin)` subtracts the origin from every retained transform at
replay, so retained transforms can stay absolute while everything else is sent relative to the origin. Rebase the
camera and lights to match. See "Origin shifts" in [RemixApi-Performance.md](RemixApi-Performance.md).

Rules that avoid most problems:

- Declare the origin before the main camera of the frame.
- Send the same origin through every mechanism you use. Two different origins in one frame are a bug.
- Don't move the origin every frame. Move it in grid steps, as in section 3.
- Check the extremes. Walk to the far edge of the map, and fast travel across it and back. Nothing should jump,
  swim or flicker when the origin moves.

## 5. In the runtime: what has to follow a shift

This section is for work on the runtime itself. When the origin moves, everything the runtime keeps between frames
has to be re-expressed around the new origin, or it is wrong for at least one frame:

- **Camera history:** the previous, and previous-previous, view matrices of every camera type, not only the main
  camera. Also any free camera's history.
- **The previous frame's light buffer.** Temporal light sampling reads it, so a light that moved by the shift gives a
  wrong previous sample.
- **Retained instances and lights.** Anything the host doesn't send again after a shift.
- **Acceleration structures.** Rebuilding every BLAS on a shift is slow. Anchor merged BLASes to fixed points in
  world space and move only their TLAS instance. Vertices baked far from their anchor lose precision, so give the ray
  offset a floor that follows the coordinate step.
- **Caches in world space** (radiance caches, hash grids). Give them their own space, anchored where the session
  started, so a shift doesn't invalidate them.

Three mistakes show up again and again:

1. **Chaining float shifts.** Shifting a stored float position by each delta rounds once per shift, and the error
   builds up over a long session. Keep the source value, for example the original position and the origin it was sent
   around, and recompute from it on every shift. Then every shift rounds exactly once.
2. **Keying by render position.** A hash of a render-space position changes on every shift, so whatever it keys (light
   identity, replacements, history) is destroyed and created again. Key by something stable: an asset id, a handle,
   or the absolute position.
3. **Assuming a power-of-two grid.** Not every host uses one. Test the math with an odd grid (for example 4096 times
   1.428571) as well as a power of two.

**Test the math offline.** Unit tests catch most of this without a game:

- Rebase a transform across many origins.
- Shift a value a thousand times and check that it stays within one float step of the exact result.
- Shift back to the first origin and check that you get the original bits.

## 6. Checklist

- [ ] The problem goes away near the world origin (it is precision).
- [ ] The origin is on a grid and moves only in grid steps.
- [ ] Origin subtraction happens in double, before the conversion to float.
- [ ] Skinned meshes send bones relative to an anchor near the actor.
- [ ] The view model is composed relative to the camera.
- [ ] One origin per frame, declared before the main camera, the same in every mechanism.
- [ ] Camera, lights and world-space parameters are rebased with the instances.
- [ ] Walking and fast travel across the whole map show no jumps or flicker at a shift.
