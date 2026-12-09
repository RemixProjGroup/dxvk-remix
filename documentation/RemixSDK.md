# Remix SDK

The Remix SDK exposes an API that gives applications access to the renderer inside the Remix Runtime.

## Remix Runtime components:

* **Direct3D 9 Translation Layer:**  This component intercepts the D3D9 API and uses information in the API calls to reconstruct the scene hierarchy, then passes that to Remix's path traced renderer to generate the final image. This means that even if an application was built using older graphics technology, it can still benefit from the advanced lighting and rendering features of the Remix renderer. The source code for this component is in this repository.

* **Remix Bridge:** This optional component converts D3D9 calls from 32-bit to 64-bit, which is necessary for running 32-bit applications since the Remix renderer operates exclusively in a 64-bit environment. Native 64-bit applications do not require the Remix Bridge. Source code for this component is available in the `bridge` folder of this repository.

# Remix SDK Design

The Remix SDK is designed to give developers direct access to the advanced features of the Remix Renderer, bypassing the limitations of the older Direct3D 9 API. This SDK allows for more flexible control over materials, lighting, and other graphical elements that D3D9 cannot handle.

It consists of a [plain C header](../public/include/remix/remix_c.h) file with a straightforward API, and an [optional C++ wrapper](../public/include/remix/remix.h) that can help reduce boilerplate code for projects written in C++. The API implementation itself is part of d3d9.dll in dxvk-remix.

## Setting up the Remix SDK for development

The SDK needs no build step of its own:

* **Headers:** `public/include/remix/` (`remix_c.h`, `remix.h`) and, for 32-bit plugins that use the bridge, `public/include/remixapi/`. Copy them into your project.
* **Runtime:** a Remix Plus release from the [Releases](https://github.com/RemixProjGroup/dxvk-remix/releases) page (its `api/` folder also has the `remix` headers and the API documents), or your own build. To build the runtime, meet the requirements in the [README's build instructions](../README.md#build-from-source) and run `.\scripts\build.ps1`; it installs the runtime's `d3d9.dll` and the files it loads into `_output/`.

<br>

# Using the Remix SDK in your application

> *For a step-by-step guide to writing a plugin, with a complete first-frame example, see the
> [Remix API plugin guide](RemixApi-Plugin-Guide.md).*

As with other rendering engines, there are common steps of
initialiazation, resource registration (meshes, materials, lights), and submitting the said resources to each frame to be rendered.

[remixapi_example_c.c](/tests/rtx/apps/RemixAPI_C/remixapi_example_c.c) contains a minimal example in C to render a path traced triangle using the Remix API.


<details>

<summary>How to compile remixapi_example_c? [click to open]</summary>

1. Copy Remix SDK contents to the `dxvk-remix/tests/rtx/apps/RemixAPI_C/` folder
    * So there would be `RemixAPI_C/bin/` and `RemixAPI_C/include/` folders
1. From the Windows Start menu, search for `x64 Native Tools Command Prompt for VS 2019` or other version, but must be `x64`, launch it
    * This step is needed to be able to use `cl.exe` (Microsoft C/C++ compiler)
1. `cd <your dxvk-remix folder>\tests\rtx\apps\RemixAPI_C`
1. `cl -Iinclude remixapi_example_c.c user32.lib`
    * This will compile `.exe`
1. Launch the `remixapi_example_c.exe`. A triangle should be rendered:

</details>

<br>

![image info](RemixAPI.jpg)

---

### Init

1. To load the Remix Renderer library, call the helper function `remixapi_lib_loadRemixDllAndInitialize`. It loads the Remix Renderer's dynamic library (`.dll`), and returns a `remixapi_Interface` struct that contains all the RemixAPI functions.

    <details>

    <summary>Why dynamic linking? [click to open]</summary>

    * Remix API is using *explicit* dynamic linking rather than implicit dynamic linking or static linking.
    With explicit dynamic linking, an API user can avoid dealing with build systems in a target application: it is assumed that a target appication may have a legacy build system that might be time-consuming to modify.

    </details>

    <details>
    
    <summary>Versioning [click to open]</summary>
    
    * When a target application (e.g. `.exe`) is being compiled with the API header, the version numbers `REMIXAPI_VERSION_*` are statically bound into the compiled target app binaries.
    That way, the target app is compatible only with specific versions of Remix Renderer binaries (`d3d9.dll`). 
    
    * The runtime accepts a caller whose major version equals its own and whose minor version is at most its own. The patch is not compared. A 1.x runtime also accepts 0.1000.x callers (the previous Remix Plus release), whose table and structs are the same. Other 0.x callers, such as NVIDIA dxvk-remix and other forks, are rejected. See [RemixApi-Migration.md](../docs/RemixApi-Migration.md#2-version-and-compatibility).

    * If a target app is not compatible with a given Remix Renderer binaries, initialization will return `REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION` error code.

    * Initialization writes only the part of `remixapi_Interface` that the target app's version knows.

    </details>

    <br>

1. To start the Remix Renderer, call `remixapi_Interface::Startup` providing a filled `remixapi_StartupInfo` struct.
    * Note: an extra care is needed for `.sType` member in all of the Remix API structs, as `.sType` value is used internally to determine a type of a pointer.

---

### Resources

The main resource types in the Remix API are: mesh, material, light.
Each needs to be registered to be used in the rendering of a frame.

Mesh:
* To register, call `remixapi_Interface::CreateMesh`
* A mesh (`remixapi_MeshInfo`) consists of a set of surfaces (`remixapi_MeshInfoSurfaceTriangles`)
    * Each surface is a set of triangles, defined by vertex/index buffer
* Each surface can reference a material (i.e. a mesh can consist of different materials)
* *Note: at the time of writing, the structure of a Remix API vertex (`remixapi_HardcodedVertex`) is defined statically, without an option to define the element offsets and types (position, normal, etc). A subject to change.*

Material:
* To register, call `remixapi_Interface::CreateMaterial` specifying `remixapi_MaterialInfo`, but `.pNext` must be a pointer to one of:
    * `remixapi_MaterialInfoOpaqueEXT` -- for a generic material
    * `remixapi_MaterialInfoTranslucentEXT` -- for a glass material
    * `remixapi_MaterialInfoPortalEXT` -- for a ray portal
* For the default values, corresponding default constructors can be examined in the C++ wrapper [remix.h](/public/include/remix/remix.h)
* *Note: at the time of writing, the material API is still not refined to work with non-file image data, and overall structure just reflects the internal representation of materials, which might be not as simple to use. The primary subject to change.*

Light:
* To register, call `remixapi_Interface::CreateLight` specifying `remixapi_LightInfo`, but `.pNext` must be a pointer to one of:
    * `remixapi_LightInfoSphereEXT` -- sphere light; or spot light if a light shaping is configured
    * `remixapi_LightInfoRectEXT` -- rect
    * `remixapi_LightInfoDiskEXT` -- disk
    * `remixapi_LightInfoCylinderEXT` -- cylinder
    * `remixapi_LightInfoDistantEXT` -- distant (sun)
    * `remixapi_LightInfoDomeEXT` - dome (sky)
* `.hash` should be a unique ID, it is used to identify the light source between the current and previous frame for a more stable denoising / light sampling
* A created light stays in the scene every frame until `remixapi_Interface::DestroyLight`. To change its parameters, call `remixapi_Interface::UpdateLightDefinition` with the same handle. Do not destroy and re-create the same `.hash` in one frame: the destroy is applied at the end of the frame, after the create.

---

### In Each Frame

Push a camera, mesh instances and lights to define a scene for the *current* frame.

* Call `remixapi_Interface::SetupCamera`
    * Either specify view / projection matrices in `remixapi_CameraInfo`
    * Or specify parameters in `remixapi_CameraInfoParameterizedEXT`, and link the struct to `remixapi_CameraInfo::pNext`, so Renderer would calculate matrices internally

* Call `remixapi_Interface::DrawInstance` to push a mesh instance with a corresponding transform. There can be many instances that reference a single `remixapi_MeshHandle` (instancing).

* Lights created with `CreateLight` are in every frame already. `remixapi_Interface::DrawLightInstance` is optional.

* Call `remixapi_Interface::Present` to render a frame and present to the window

*Note: to set `rtx.conf` options at runtime, use `remixapi_Interface::SetConfigVariable`*

*Note: [remixapi_example_c.c](/tests/rtx/apps/RemixAPI_C/remixapi_example_c.c) contains all the steps listed above, and should draw a triangle.*



<br>

# Remix API in the existing Direct3D 9 apps

While the given example is D3D9-agnostic, the API can be used interchangeably with D3D9. 
The steps below are for a 64-bit game. A 32-bit game reaches a subset of the API through the bridge, with `exposeRemixApi = True` in `bridge.conf`; see the [plugin guide](RemixApi-Plugin-Guide.md#a-32-bit-game-through-the-bridge).

So given an existing 64-bit D3D9 application, here are the steps to integrate Remix API:

* Ensure that the app works with the original Remix Runtime
* In the D3D9 app's source files, there will be `IDirect3D9::CreateDevice` call or similar, so after that:

    1. Call `remixapi_lib_loadRemixDllAndInitialize(L"d3d9.dll")` to init the Remix API
    1. Call `remixapi_Interface::dxvk_RegisterD3D9Device`, passing the D3D9 device
        * Make a static_cast to `IDirect3DDevice9Ex*`, if needed

After that, Remix API calls can be used.

For example:
`g_remix.SetConfigVariable("rtx.fallbackLightMode", timer() ? "2" : "0");`
to turn on/off the fallback light programmatically.



# Extensibility

Remix API is designed to be extensible and backward compatible.

To add new struct types, add a type and corresponding entry to `remixapi_StructType` enum. Then follow the instructions in `src/dxvk/rtx_render/rtx_remix_specialization.inl`. Add handling code to the `src/dxvk/rtx_render/rtx_remix_api.cpp` to tie the API with an internal implementation.

Every change to `public/include/remix/remix_c.h` follows these rules:
* Interface pointers and struct fields are only appended, at the end of `remixapi_Interface` or of their struct. A zero-initialized new field must leave behavior unchanged.
* An appended interface pointer bumps `REMIXAPI_VERSION_MINOR` and adds a branch to `remixapi_version::clientInterfaceSize` in `src/util/util_remix_api_version.h`, so clients of older minor versions get only the prefix they allocate.
* The change gets an entry in [RemixApiChangelog.md](RemixApiChangelog.md).

A change that cannot follow these rules is not compatible with previous versions and increases `REMIXAPI_VERSION_MAJOR`.



<br>
<br>
<br>

---

Note: Remix API was originally designed for the USD Hydra Delegate in the Remix Toolkit renderer, so it has been tested mostly for that specific use case.
