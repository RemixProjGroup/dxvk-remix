# Depth self-check

`rtx.depthCheck.enable` compares what the path tracer sees with what the game drew, using the game's own depth buffer as the reference. It is a diagnostic: it changes no image and is off by default. The control is in the developer menu under Performance Logging, "Check Path Traced Depth Against the Game's".

## What it measures

When the ray traced image is injected over the game's render target, the check takes the depth image bound with that target. Every 10th frame it copies one texel from each of two images at the centres of a 16 by 9 grid of screen cells:

- the game's depth buffer, depth aspect (16-bit, 24-bit and 32-bit float formats are read);
- the path tracer's primary linear view depth, at its own (possibly downscaled) extent.

The game's depth value is turned into a view depth with the scene camera's projection: `viewZ = zOffset / (depth - zScale)`, with `zScale = P[2][2] / P[2][3]` and `zOffset = P[3][2] / P[2][3]`. A game depth of 1 is empty. A path-traced depth at the denoiser's miss distance or beyond is empty.

Each sample falls in one class:

| Class | Meaning |
|-------|---------|
| empty in both | Sky or nothing in both images. |
| only the game has a surface | The game drew something the path tracer does not have: a missing object, or a hole in the capture. |
| only the path tracer has one | The path tracer has a surface where the game drew nothing: an extra or misplaced object. |
| both, more than 10% apart | Both have a surface, at different distances: an object off its place, a wall at the wrong height, or a raster draw over the image. |

Every 300 frames the runtime logs one line:

```
[DepthCheck] last 300 frames, 30 checks of 144 pixels: 3.2% disagree | empty in both ..., only the game has a surface ..., only the path tracer has one ..., both ... of which more than 10% apart ... | median path-traced / game depth 1.00
```

A median ratio far from 1 means the two cameras disagree (for example a different camera or a wrong scale), not single objects.

## When it does not run

The check skips a frame when there is no depth image bound, the depth image cannot be copied from or is multisampled, its format is not one of the read ones, or the projection does not write view depth to clip w (an orthographic camera). It assumes the standard depth range, where 1 is the far plane; with a reversed depth buffer every sample counts as a game surface.

The game's depth buffer only holds what the game drew into it before the injection. Draws without depth writes (glass, particles, decals) are not in it, so their pixels can count as "only the path tracer has one" or as apart when the path tracer sees them.

## Cost

The check adds no shader and no pipeline, so it does not affect shader compile time. When on, it records 288 one-texel image-to-buffer copies into a 2 KB host-visible buffer every 10 frames, with three buffers in rotation. It reads a buffer only once the GPU has finished with it and never waits on the GPU. When off, it costs one option read per frame.
