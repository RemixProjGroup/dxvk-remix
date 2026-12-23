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
    - The same mesh is placed several times with different opacity textures. Its copies share one tree, and a tree can only hold a micromap that fits all of them.
    - Video memory is short, so there is no room for more micromaps. The [performance overlay](#the-performance-overlay) shows how much is free.
- If the surface has no holes at all, its material uses transparency for nothing. Make the material opaque, or tag the texture with **Ignore Alpha Channel of Textures**.

What to do about a **bright blue** place:

- The pattern may be too fine for its triangles, so that nearly every part of the micromap is both open and solid. Split the triangles, as [the micromap page](OpacityMicromap.md) explains.
- Many cutouts may stand behind each other, as in a dense bush. Use fewer and larger leaf cards, cut away the empty parts of each card, or model the leaves as real triangles without a cutout.

Smoke, sparks and other effects that Remix draws without a fixed order are not counted here. Rays meet every one of them in any case. The ray cost view includes them.

## Lines in the log

The log of a session holds the numbers behind these tools (`remix-dxvk.log`, see [logs and crash reports](../wiki/players/logs-and-crash-reports.md)).
