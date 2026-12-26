# World-space capture proxy template

A `d3d9.dll` that sits between a D3D9 game and Remix Plus, for games that run with
[world-space capture](../../documentation/WorldSpaceShaderCaptureGuide.md). It passes every call on, gives shaders their
constant names back and logs what the game draws with. Copy this folder and change it for your game.

**This is not a proxy that converts a game to fixed function (FFP).** It leaves the game's shaders on, and Remix captures
their output. The guide
[compares the two](../../documentation/WorldSpaceCaptureProxyGuide.md#not-the-proxy-that-converts-a-game-to-fixed-function).

[Writing a proxy for world-space capture](../../documentation/WorldSpaceCaptureProxyGuide.md) explains when you need
one, how to find the names, and [what else a proxy can do](../../documentation/WorldSpaceCaptureProxyGuide.md#what-else-a-proxy-can-do)
for an engine that needs more, such as one that draws relative to the camera.

## Files

| File | What it does |
| :-- | :-- |
| `src/proxy.cpp` | Loads Remix, passes the exports on, hooks the device and writes the log |
| `src/constant_table.*` | Builds a constant table and puts it in the bytecode. It fits any game. |
| `src/shader_names.*` | Reads the names from `shader_names.txt`. Replace it if the game ships the names itself. |
| `src/d3d9.def` | The functions the DLL exports |

## Build

Build for the game, not for your Windows: most D3D9 games are 32-bit.

**Windows.** Needs Visual Studio with the C++ tools. The result is `build\d3d9.dll`.

```
build.bat
build.bat x64
```

The first line is for a 32-bit game, the second for a 64-bit one.

**Linux.** Needs clang-cl, lld-link and the Microsoft files that [xwin](https://github.com/Jake-Shadle/xwin) downloads.
The runtime's own build fetches only the 64-bit ones, so a 32-bit proxy needs its own folder. Read
[Microsoft's license terms](https://go.microsoft.com/fwlink/?LinkId=2086102) before you accept them.

```bash
xwin --accept-license --arch x86 splat --output ~/.cache/xwin/x86
DXVK_XWIN_ROOT=~/.cache/xwin/x86 ./build-linux.sh
./build-linux.sh x64
```

**Outside this repository.** Copy `src/util/xxHash/xxhash.h` too and set `XXHASH_DIR` to the folder it is in. It has its
own license (BSD 2-Clause), so keep its notice when you ship the proxy.

## Install

For a 32-bit game that already runs with Remix Plus:

1. Rename `d3d9.dll` next to the game's executable to `d3d9_remix.dll`. Leave the one in `.trex` as it is.
2. Copy the proxy's `d3d9.dll` to its place.
3. Start the game and open `d3d9_proxy.log`, which is in the same folder.

Under Wine or Proton, set `WINEDLLOVERRIDES="d3d9=n,b"`.

To remove it, delete the proxy and rename `d3d9_remix.dll` back.

## `shader_names.txt`

The names of the constants of shaders that have no constant table. The file goes next to the proxy and is read when the
game starts.

```
# The 16 digits are the shader's hash from d3d9_proxy.log.
vs e115d1969296c184
  float4x4     WorldViewProjection  c0
  float4x3     World                c4
  float4x3[60] Bones                c10
  float4       CameraPosition       c7

# Every other pixel shader without a table.
ps *
  sampler      DiffuseMap           s0
  sampler      NormalMap            s1
```

- `vs` or `ps` starts a shader. Below it, each line is a type, a name and the first register.
- The types are those of HLSL: `float`, `float2` to `float4`, matrices such as `float4x4`, and arrays of them. `sampler`
  stands for a texture.
- `*` covers every shader of that kind that the file does not list. Use it only if the engine keeps these constants in the
  same registers in all of them.
- Everything after `#` is a comment.

The log names each line that cannot be read, and the proxy leaves that line out.

## The log

```
Loaded d3d9_remix.dll
CreateDevice returned 00000000, hardware vertex processing
vertex shader e115d1969296c184, model 3.0: added a constant table (4 constants), Remix logs it as 21cd49a62323e7f1
vertex shader 7c5e02d94a1b3f60, model 3.0: no constant table, and no names for it
Last 600 frames: 812.4 draws per frame, 31.0 of them without a vertex shader and 12.2 from user memory
  vertex shader e115d1969296c184: 402.7 draws per frame
  vertex shader 7c5e02d94a1b3f60: 98.1 draws per frame, no names
```

To get the bytecode of the shaders, create an empty folder named `shader_dump` next to the proxy before you start the
game.

## Limits

- It hooks devices made with `CreateDevice` and `CreateDeviceEx`, and counts frames by `Present` and `PresentEx` of the
  device. A game that presents through a swap chain gets no report.
- The report counts a draw for the vertex shader that was set last with `SetVertexShader`. A shader set by a state block
  is not seen.
- The 64-bit build compiles, but has not been used with a game.
