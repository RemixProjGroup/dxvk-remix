# Writing a proxy for world-space capture

A world-space capture proxy is a small `d3d9.dll` of your own that sits between a D3D9 game and Remix. The game loads
it as if it were Direct3D, and it passes every call on to Remix. On the way it can fix what Remix cannot know, or write
down what the game does.

This guide is for modders who know some C++ and want to run a shader-driven D3D9 game with
[world-space capture](WorldSpaceShaderCaptureGuide.md). The code to start from is in
[`examples/world_space_capture_proxy`](../examples/world_space_capture_proxy/README.md).

## Not the proxy that converts a game to fixed function

Two kinds of D3D9 proxy are used with Remix, and both are a `d3d9.dll` next to the game. The better known one converts
a game's shader draws to the fixed-function pipeline (FFP). This guide and its template are for the other kind:

| | FFP conversion proxy | World-space capture proxy (this guide) |
| :-- | :-- | :-- |
| The game's shaders | Taken off the draws that Remix should ray trace | Stay on. Every draw is passed on unchanged. |
| Who finds the camera and places the geometry | The proxy, usually from registers you look up for each game | Remix, with [world-space capture](WorldSpaceShaderCaptureGuide.md) |
| What the proxy adds | The matrices and texture stages of fixed function | The names of the constants, where the shaders lost them |
| `rtx.worldSpaceCapture.enable` | Not needed | Must be on |

Settings and advice for one kind do not apply to the other. Do not run both on the same draws: capture reads the vertex
shader, so it finds nothing in a draw that was converted.

## Do you need one?

Often not. Try the game with Remix alone first.

| What you see | What to do |
| :-- | :-- |
| The game renders, and capture finds the camera | No proxy. Set the game up in `rtx.conf`. |
| The log lists matrices as `traced`, and capture picks a wrong one, or none | The shaders have lost their constant names. A proxy can give them back. |
| You want to name textures in `rtx.worldSpaceCapture.albedoSamplers` or `normalSamplers`, but the log shows `samplers: none` | The same. These options find a texture only by its name in the shader. |
| The game's D3D9 calls do not hold what you need, such as the lights | A [Remix API plugin](RemixApi-Plugin-Guide.md). A proxy can be the way your plugin gets into the game. |
| The device uses software or mixed vertex processing | Capture does not work with such a device, whatever the proxy names. |

The log lines are in `remix-dxvk.log`, with capture on:

```
[WorldSpaceCapture] vertex shader 21cd49a62323e7f1: 2 named constants (matrices: WorldViewProjection c0x4, World c4x3), ...
[WorldSpaceCapture] pixel shader 206edcf5df0145ed: albedo s0 | samplers: DiffuseMap=s0
```

The `pixel shader` line appears once `rtx.worldSpaceCapture.albedoSamplers` is set.

## How the parts fit together

A 32-bit game goes through the bridge:

```
game.exe
  -> d3d9.dll                   your proxy
  -> d3d9_remix.dll             the bridge client, which is Remix's own d3d9.dll renamed
  -> .trex/NvRemixBridge.exe    the 64-bit bridge server
  -> .trex/d3d9.dll             the Remix Plus runtime
```

Rename only the `d3d9.dll` next to the game. The one in `.trex` keeps its name.

**Keep the proxy small.** World-space capture finds the camera, places the geometry and reads the materials. A proxy
that converts geometry or replaces matrices on top of that works against it. Two jobs are left for the proxy: giving
names back, and logging.

## Giving shaders their names back

Compiled HLSL normally carries a **constant table**, also called CTAB: a comment at the start of the bytecode that
lists each constant's name, type and registers. Remix reads it to find matrices and textures by name. Some games ship
their shaders without it. The proxy puts a new one in when the game creates the shader.

### 1. Find out what is missing

Install the template and play into a 3D scene. Its log, `d3d9_proxy.log`, has a line for each shader:

```
vertex shader e115d1969296c184, model 3.0: has a constant table
vertex shader 7c5e02d94a1b3f60, model 3.0: no constant table, and no names for it
```

If every shader has its table, you do not need the proxy. If some are missing, the report that follows every 600
frames shows which of them the game draws with most. Start with those.

### 2. Find the names

Look in this order:

1. **The game's own files.** Many engines ship a shader database, or effect files (`.fx`, `.fxo`), that hold the names
   for their own use. This is the best source, because it covers every shader. It needs a small reader for that format.
2. **Other shaders of the game.** If a few still have a table, the engine probably keeps the same constants in the same
   registers everywhere.
3. **The bytecode.** The template can write each shader to a file. In the disassembly, four `dp4` instructions that write
   the position name the registers of the matrix that places the object. The names you give are then your own choice.

Names have no meaning to Remix by themselves. Capture decides what a matrix is by its values, and your `rtx.conf`
refers to the names you gave.

### 3. Give them to the proxy

For a handful of shaders, or an engine with fixed registers, write them in `shader_names.txt`. The template's
[README](../examples/world_space_capture_proxy/README.md#shader_namestxt) describes the format. For names from the game's own files,
replace the `ShaderNames` class with a reader for them. It has one function that matters: it gets the hash of a shader
and returns that shader's constants.

### 4. Use the names in `rtx.conf`

Start with automatic detection. It groups what it sees by constant name, so names alone make it more reliable:

```
rtx.worldSpaceCapture.enable = True
rtx.worldSpaceCapture.autoDetect = True
rtx.worldSpaceCapture.albedoSamplers = DiffuseMap
rtx.worldSpaceCapture.normalSamplers = NormalMap
```

If it still picks a wrong matrix, name the camera yourself. The
[setup guide](WorldSpaceShaderCaptureGuide.md#when-auto-detection-is-not-enough) lists the options.

### What to watch for

- **The table changes the shader's hash.** Remix hashes the bytecode it receives, table included. The proxy therefore
  logs both hashes. Look a shader up by the game's hash, and search Remix's log for the other one.
- **Leave shaders alone that already have a table.** The template does, and it does not change shader model 1 shaders.
- **Shaders from mods are not in the game's database.** Pass them on unchanged instead of failing.
- **Give each matrix its real register count.** A `float4x3` takes three registers and a `float4x4` takes four. An array
  of matrices, such as bones, is not a matrix to Remix, so give it its array length.
- **Row or column order rarely matters.** Remix takes the layout from the shader's own instructions when they read all of
  the matrix's registers in one way. The table's order counts only when they do not.

## Adding your own hooks

The template replaces functions in the device's function table. Every object of a class shares one table, so a single
change covers them all, and the game keeps talking to Remix's own objects. To watch another call, add a function, a
variable for the original, and a line in `onDeviceCreated`.

- **Pass every call on unchanged** unless changing it is the point. Return what the real function returned.
- **Do not hold a lock while you pass a call on.** Remix may call back into the proxy or wait for another thread.
- **Do nothing in `DllMain`.** Loading another DLL there can hang the game. The template loads Remix on the first call.
- **State blocks bypass the setters.** After `IDirect3DStateBlock9::Apply`, the shader, constants and textures can differ
  from what your hooks saw. Read them back from the device if you depend on them.
- **Count what you add.** A busy game makes thousands of calls per frame. Reading state back from the device or
  writing a log line in each one costs frame time.

The other way is to **wrap** the device: hand the game an object of your own that forwards every method. It is more
code, but it can keep data for each object. With the bridge, call `BridgeClient_SetOuterDevice` in the bridge client
after you create the device. `GetDevice` and `GetDirect3D` then return your objects instead of Remix's. Clear it with
null pointers before the last release.

## Using the Remix API at the same time

A 32-bit plugin finds the API with `remixapi::bridge_initRemixApi`, which looks in the module named `d3d9.dll`. That is
now the proxy, so the template passes `remixapi_InitializeLibrary` and `remixapi_RegisterCallbacks` on. Functions that a
plugin looks up by name itself, such as `remixapi_RegisterHostSetting`, need the same treatment, or the plugin can look
for them in `d3d9_remix.dll`.

## Check the result

1. `d3d9_proxy.log` says `Loaded d3d9_remix.dll` and lists the shaders with `added a constant table`.
2. `remix-dxvk.log` shows your names in the `[WorldSpaceCapture]` lines.
3. Turn and walk with the camera. Everything has to stay in place. Look at moving footage frame by frame, because most
   faults do not show in a still picture.
4. Do this with the game's time running, so that wind, water and characters move too.

## Problems

| What you see | Likely cause |
| :-- | :-- |
| No `d3d9_proxy.log` | The game did not load the proxy. Check that it lies next to the executable, and that it is 32-bit for a 32-bit game. Under Wine or Proton, set `WINEDLLOVERRIDES="d3d9=n,b"`. |
| `d3d9_remix.dll was not loaded (error 126)` | The file, or a DLL it needs, is missing. |
| `d3d9_remix.dll was not loaded (error 193)` | It is 64-bit and the game is 32-bit, or the other way round. |
| The log ends before `CreateDevice` | The game creates its device in a way the template does not hook, or it stopped before. |
| Tables are added, but Remix logs the shaders without names | Remix's log lists the shaders under the second hash in the proxy's log. |
| A shader is listed with `none can be added` | It is a shader model 1 shader, or its table is too large for the bytecode format. |
