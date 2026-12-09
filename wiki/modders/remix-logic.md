# Remix Logic

Remix Logic lets a mod react to the game. A **graph** connects **components**: senses (what the camera sees, which
key is pressed, a value the game publishes), transforms (math, comparisons, smoothing) and actions (change a light,
a material, a mesh, or blend in a set of options). The runtime runs every graph each frame. This page is a practical
guide; the reference is [Remix Logic](../../documentation/RemixLogic.md) and the
[component list](../../documentation/components/index.md).

## What graphs are for

- Turn a light, an emissive surface or a whole config layer on and off with the game's state: day and night, indoors
  and outdoors, a switch the player pulls.
- Animate: flicker a light, pulse an emissive, scroll or fade with time.
- Respond to the player: brighten something as the camera comes near, change the look in a region.
- Blend option layers, so a mod can carry its own lighting or post-processing look for a place or a moment.

## Where graphs live

A graph is an `OmniGraph` prim under a mesh or light replacement in a mod, so it gets one instance per drawn copy of
that mesh or light, and its Prim inputs can target the replacement's own prims. Each component is an
`OmniGraphNode` whose `node:type` names the component (`lightspeed.trex.logic.<Component>`), with its inputs as
`inputs:*` attributes and connections from other nodes' `outputs:*`. Graphs must not loop: a component can only use
values from components before it.

Graphs are normally authored in a toolkit: NVIDIA's
[Remix Toolkit tutorials](https://docs.omniverse.nvidia.com/kit/docs/rtx_remix/latest/docs/howto/learning-logic.html)
walk through creating one. See [Toolkits](toolkits.md) for which tools can edit graphs.

## A first graph: an indoor look near a mesh

This graph blends in a config layer as the camera comes close to a replaced mesh, for example a building's interior
lighting.

1. **Make the config file.** Change the options you want in the developer menu, then use **Create .conf file for
   Logic** at the bottom of the developer menu, as described in
   [Remix Config](../../documentation/RemixConfig.md#creating-a-config-file-for-dynamic-layers). Put the file in your
   mod folder, for example `rtx-remix/mods/MyMod/interior.conf`.
2. **Add a graph** under the mesh replacement of the building.
3. **Camera** (sense): its `Position` output is the camera's world position.
4. **Mesh Proximity** (sense): set `Target` to the building's mesh, connect `World Position` to the camera's
   `Position`, and set `Inactive Distance` and `Full Activation Distance` to the distances where the blend starts and
   where it is complete. Its `Activation Strength` output goes from 0 to 1. The distance is in the mesh's object
   space.
5. **Rtx Option Layer Action** (action): set `Config Path` to `interior.conf` (relative to the layer the graph is in),
   and connect `Blend Strength` to `Activation Strength`. Optionally put a **Smooth** component between them.
6. **Test.** Save the mod; it reloads in game. The developer menu's **Enhancements** tab lists the graph instances
   under **Remix Logic**, with their values, and **Dev Settings** > **Option Layers** shows the layer and its blend
   strength.

## Common patterns

| Goal | Components |
| :-- | :-- |
| Toggle with a key | Keyboard Input (`Was Just Pressed`) to Toggle (`Trigger Toggle`) to an action's `Enabled` |
| Fade over time | Time to Remap to the value you drive |
| React to a texture or mesh being drawn | Texture Hash Checker, Mesh Hash Checker or Light Hash Checker |
| React to where the camera looks | Camera and Angle To Mesh, or Ray Mesh Intersection |
| Smooth a jumpy value | Smooth |
| Detect a change between frames | Previous Frame Value with Equal To |
| Change a light | Sphere Light Override, targeting a light under the replacement |
| Hold a value until a condition changes | Conditionally Store |

## Inputs from the game and from options

- **Game values.** A game plugin publishes text values with `remixapi_SetGameValue(key, value)`. **Game Value Read
  Number** and **Game Value Read Bool** read them in a graph, with a default for when the key is unset or does not
  parse. Bool accepts `1`, `0`, `true` and `false`, in any case. These two components are a Remix Plus addition. The
  keys are the plugin's choice; the runtime's own `__<ns>.*` keys, such as `__sky.*` and `__grade.*`, are listed in the
  [Convention namespaces](../../docs/RemixApi.md#convention-namespaces) table. Ask the game plugin's author which keys
  it publishes.
- **Options.** **Rtx Option Read Number**, **Bool**, **Vector2**, **Vector3**, **Color3** and **Color4** read any
  runtime option, so a graph can follow a setting, such as the sky mode or a preset choice.
- **Option layers as outputs.** **Rtx Option Layer Action** blends a whole `.conf` file in, by priority and strength.
  **Rtx Option Layer Sensor** reports a layer's state.

## Controls in the menu

- **Enhancements** tab, **Remix Logic**: **Enable** (`rtx.graph.enable`) loads and runs graphs; **Pause**
  (`rtx.graph.pauseGraphUpdates`) stops updates but keeps their state; **Reset Graph State** recreates every graph.
  The instance list shows each graph's values.
- **Dev Settings** tab, **Option Layers**: the option layers, including those graphs create, with their blend
  strengths.

## Option writes, game value writes and global graphs

!!! info "On `dev`, not in a release yet"
    This feature is on `dev` and in development builds, but not in a release yet.

Remix Plus adds three things to Remix Logic:

- **Rtx Option Write** components (Bool, Number, Vector2, Vector3, Color3, Color4) set one option each, with a
  strength, while their graph runs. The values go into one in-memory layer per priority that is never saved, and
  they are removed when the component stops. Options that are the player's settings, that are read only at startup
  or that cannot be saved are refused. The writes run only while a developer-menu switch allows them (off by default).
- **Game Value Write** components (Number, Bool, String) write game values, and a **Game Value Read String** reads
  them as text. A written value reaches every reader of the key: other graphs, RemixFX effects bound to it and the
  runtime's own conventions. Keys that only graphs use are meant to start with `logic.`.
- **Global graphs** under `/RootNode/logic` run once while the mod is loaded, whether or not anything is drawn, for
  logic about the game as a whole, such as a day and night cycle. They cannot target prims. They run only while a
  developer-menu switch is on (off by default).

The runtime also writes a generated catalogue of its components, options and game values, for tools that edit
graphs. The details are in [Remix Logic](../../documentation/RemixLogic.md#option-writes).
