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

## Lines in the log

The log of a session holds the numbers behind these tools (`remix-dxvk.log`, see [logs and crash reports](../wiki/players/logs-and-crash-reports.md)).
