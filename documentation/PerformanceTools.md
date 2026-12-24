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

## The ray views

A ray view replaces the picture with colors that show what the rays of the camera meet at each pixel.

Choose one under **Ray View**. A box at the bottom of the picture says what the colors mean, also after you close the menu. A view is never saved: the game always starts with the normal picture.

How a view works:

- For each pixel, Remix sends one extra ray from the camera and looks at what it meets on its way.
- **Follow the Rays for One Bounce** also follows each ray once more after its first hit, in a random direction. Light from the surroundings and in rough reflections takes such paths. A place can look cheap to the camera and still be expensive for all the light that passes through it, for example a tree beside a wall.
- A view costs frame rate while it is on. Judge the frame rate with the view off.
- The first time you open a view the game may stop for a moment, because its shader is compiled then.

### Ray cost

Shows how long the graphics card works to find what the ray of each pixel hits. Dark blue is cheap, then purple, red and orange, and pale yellow is the most expensive. The box names the number of clock cycles at the end of the scale and the average of the picture. The scale adjusts itself to the picture in round steps, so look at the number before you compare two places.

- **A whole object is bright.** The ray meets a lot there. Usually it is a cutout: leaves, fences, grates, hair, or smoke in many layers.
- **The empty space around an object is bright.** The rays pass through its box without hitting anything. Long, thin and diagonal objects do this, and so do meshes that reach far across the scene.
- **Everything is about equally bright.** No single object is to blame.

The number of cycles depends on the graphics card, so only compare numbers from the same card. The view needs a card and driver that can read the card's clock (`VK_KHR_shader_clock`). If yours cannot, the menu says so, and the other views still work.

### Cutout stops

Shows how often each ray had to stop at a cutout. A cutout is a surface with holes or soft edges in its texture, such as leaves, a fence, a grate, hair or a decal. When a ray meets one, the graphics card has to stop and look up whether the texture has a hole at that place. An [opacity micromap](OpacityMicromap.md) stores in advance which parts of the surface are open and which are solid, so that rays only stop in the few parts that are both.

- **Blue** means the rays stopped at cutouts that have a micromap.
- **Orange** means they stopped at cutouts without one. If a ray met both, the color shows the kind with more stops.
- The brighter the color, the more stops: from 1 to 8 or more.
- Dark gray shapes are places where no ray had to stop.

The box also names the average number of stops for each ray, and how much of the picture stops at a cutout without a micromap.

What to do about an **orange** place, for example "this fence has no micromap":

- Wait a few seconds. Remix makes the micromaps while you play, a few in each frame.
- If everything is orange, micromaps are switched off or the graphics card has none. The menu says which, and what to switch on.
- If one mesh stays orange, check these reasons:
    - The mesh has no texture coordinates of its own, or its texture scrolls or is animated.
    - Its material has no opacity texture.
    - Its texture is tagged **Opacity Micromap Ignore Texture** or **Terrain Texture** in the [texture categories](../wiki/modders/texture-categories.md).
    - The same mesh is placed several times with different opacity textures. Its copies share one [tree](#kind-of-tree), and a tree can only hold a micromap that fits all of them.
    - Video memory is short, so there is no room for more micromaps. The [performance overlay](#the-performance-overlay) shows how much is free.
- If the surface has no holes at all, its material uses transparency for nothing. Make the material opaque, or tag the texture with **Ignore Alpha Channel of Textures**.

What to do about a **bright blue** place:

- The pattern may be too fine for its triangles, so that nearly every part of the micromap is both open and solid. Split the triangles, as [the micromap page](OpacityMicromap.md) explains.
- Many cutouts may stand behind each other, as in a dense bush. Use fewer and larger leaf cards, cut away the empty parts of each card, or model the leaves as real triangles without a cutout.

Smoke, sparks and other effects that Remix draws without a fixed order are not counted here. Rays meet every one of them in any case. The ray cost view includes them.

### Kind of tree

Rays do not test every triangle of the scene. They find a mesh through a search tree of boxes (a BLAS, see the [glossary](../wiki/reference/glossary.md)). Remix decides for each mesh what kind of tree it gets, and this view colors the picture by that decision. Different shades of one color are different trees.

| Color | Kind | What it means |
|---|---|---|
| Light blue | Merged | Several meshes share one tree. This is normal for small things that stand still. |
| Green | Own | One mesh has a tree for itself. This is normal for large meshes. |
| Yellow | Repeated | One tree is placed several times, for example the same rock all over a landscape. This needs the least memory and building time. |
| Orange red | Moving | The mesh is skinned (a character), changes its shape, or has moved a short time ago. Its tree is updated or built again whenever it changes. |

What to look for:

- **Something that stands still has the moving color.** The game or a mod sends its vertices again all the time, so Remix has to treat it as moving. This costs time in every frame.
- **Many copies of one thing are merged or have their own trees.** If each copy is a mesh with different vertices, Remix cannot see that they are the same. As a mod author, use one mesh and place it several times.
- **A merged tree reaches across the whole place.** Then every ray that crosses it has to search it. [Count the boxes](#boxes-on-the-way-of-a-ray) to see how much this matters.

### Boxes on the way of a ray

This one is a number and a small picture in the menu instead of a view: open **Boxes on the Way of a Ray** below the ray views and press **Count the Boxes**.

Every [tree](#kind-of-tree) has a box around it, and so has every place where a repeated tree stands. A ray has to look into each box on its way, even if it hits nothing in there. A scene is fast when few boxes lie behind each other, and slow when large boxes overlap. The menu names:

- how many boxes lie on the way of a ray: the average, the number that 95 % of the rays stay below, and the most;
- how many boxes the camera is inside of. Every ray starts in those and has to look into all of them;
- the same numbers for each kind of tree. *Effects* are smoke, sparks and others that Remix draws without a fixed order. They have trees of their own;
- a small picture of the scene as the camera saw it. The brighter a cell, the more boxes lie on its way.

Remix counts once for each press, on 64 x 36 rays, so you can count, change something and count again. The numbers also go to the log as `[RayBoxes]`. They are an upper limit: the count includes the boxes behind a wall, which a real ray does not reach. Boxes of characters are those of their rest pose.

What to do about high numbers:

- **The camera is inside many merged boxes.** Merged trees reach too far. Set a smaller **Merged BLAS World Cell Size** (in the Rendering tab under Geometry, Acceleration Structure Tuning), or check that the game's scene scale is right, because the automatic size follows it.
- **The camera is inside many boxes of single meshes.** Some meshes are much larger than what they show, for example one mesh that holds things from all over a level. Split them into parts that lie close together.
- **Many repeated boxes lie behind each other.** Dense grass or plants are the usual reason. Put several plants into one mesh, so that there are fewer places.

**Write the Boxes to a File** makes a table of all boxes in the log folder, `remix-ray-boxes-<date>-<time>.csv`, which any spreadsheet program opens. Use it to find the mesh behind a large box, or to try another grouping without the game.

| Column | What it holds |
|---|---|
| `level` | `tree` for a tree or one place of a repeated tree, `mesh in tree` for a mesh inside a merged tree. |
| `tree` | The number of the tree. The meshes of a merged tree have the same number as their tree. |
| `kind` | `merged`, `own`, `repeated` or `moving`, as in the [view](#kind-of-tree). |
| `scene` | `main`, or `effects` for smoke, sparks and the like. |
| `min_x` to `max_z` | Two opposite corners of the box, in the game's units. |
| `bounds` | `exact`; `approximate` for skinned and changing meshes, whose box is that of their rest pose; or `unknown` if the mesh came without a size. |
| `meshes`, `triangles` | How many meshes and triangles are inside. |
| `hash` | The hash of the mesh's vertex positions, or the number that a Remix API plugin gave the mesh. For a merged tree it combines those of its meshes. |

The first line holds the camera, so that the same rays can be counted again. For test runs, `rtx.rayViews.boxListFrame` writes the file once, in the frame it names.

## Slow frames

A stutter is one frame that takes much longer than the others. Tick **Explain Slow Frames in the Log** under **Slow Frames** in the same section of the menu (`rtx.profile.detailedLogging`), play until it stutters, and look for `[Spike]` in the log. Each slow frame has two lines. The first, `[Spike]`, names the time of every part of Remix that is measured. The second, `[SpikeRest]`, says where the remaining time went, and ends with the largest share in plain words:

```text
[SpikeRest] frame=5210 ms=96.40 | rest=71.90: shaders=68.20 draws=1.10 other=2.60 | timedParts=18.30: gpuWait=4.00 ownWork=14.30 | noWork=6.20: presentWait=1.00 calls=2.00 outsideRuntime=3.20 | most of it: building shaders
```

The three parts add up to the frame:

- `rest` is the work of Remix's render thread outside the measured parts.
- `timedParts` is what the `[Spike]` line names. Waits inside it are listed here, because the first line does not show them.
- `noWork` is the time in which the render thread had nothing to do, because the game had not sent the next frame yet. What follows is what the game's thread did in that time.

| Name | What the time went to | What to do |
|---|---|---|
| `shaders` | Building shaders. | Usually only the first time. If it happens again in the same place, check that the shader cache is kept between sessions. |
| `gpuWait` | Waiting for the graphics card. | Lower the resolution or the settings. The `[Spike]` line names the slowest passes. |
| `presentWait` | Waiting until a frame could be shown: the card or the display still had earlier frames, or a frame rate limit held this one back. | Nothing, if a limit or V-Sync is on. Otherwise as for `gpuWait`. |
| `lockWait` | One thread waited for another one of Remix or the game. | Report it with the log. |
| `draws` | Taking the game's draws into the ray traced scene. | Many draws in one frame, for example when a level loads. |
| `objects` | Creating and changing objects that a Remix API plugin sent. | Spread new objects over several frames. |
| `calls` | Remix's own work inside the calls of the game or the plugin. | The `[PerfApi]` lines say which calls. |
| `outsideRuntime` | The game's own work, a file it loads, or the bridge that passes its calls on. | Not something Remix can change. |
| `ownWork`, `other` | What is left of the measured parts, and of the rest. The latter is mostly the game's own drawing and uploads. | See the `[Spike]` line. |

Waits count for the thread that shows the frames. If a game sends its draws from another thread, the time that thread waited counts as `outsideRuntime`.

## Lines in the log

The log of a session holds the numbers behind these tools (`remix-dxvk.log`, see [logs and crash reports](../wiki/players/logs-and-crash-reports.md)).
