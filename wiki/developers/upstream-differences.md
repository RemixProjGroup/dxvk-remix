# Differences from upstream

Remix Plus is a hard fork of NVIDIA's [`dxvk-remix`](https://github.com/NVIDIAGameWorks/dxvk-remix), called "upstream"
on this site. This page explains how the two relate: the fork policy, the main architecture and API differences, the
licences, and where to report bugs.

## A hard fork

- **Remix Plus never rebases onto upstream or merges it wholesale.** Upstream compatibility is not a design goal.
- **Upstream changes are ported one at a time.** Each one gets its own branch and a licence check, and is often
  rewritten to fit Remix Plus's code. Many upstream changes are skipped because Remix Plus replaced the code they touch.
- **New upstream commits are reviewed once a month.** Each commit gets a verdict, take, skip or maybe, with a one-line
  reason. The reviews, the ports and the last reviewed commit are recorded in
  [the upstream review log](../../docs/upstream-sync.md).
- **Before optimizing a subsystem, compare it with upstream's current version.** Upstream may already have a faster
  or more correct one.

The rules are in [`AGENTS.md`](../../AGENTS.md), under Upstream Policy. A pull request meant for upstream itself is
made from upstream's `main` and follows upstream's own contribution rules, not this repository's.

## Architecture

The renderer core is still upstream's DXVK-based path tracer, but the way scenes reach it is different.

| | Upstream | Remix Plus |
| :-- | :-- | :-- |
| Scene input | The D3D9 path builds the scene; Remix API draws join it per frame (or go to the GPU-resident scene). | An API-neutral scene interface in the backend. The D3D9 frontend and the Remix API are two frontends on it, and a configure-time check keeps the backend from depending on either. |
| Scene lifetime | Per-frame draws by default. An experimental, opt-in GPU-resident scene (`rtx.gpuResidentScene`) keeps Remix API instances and lights between frames; D3D9 geometry is not ray traced while it is on. | A retained scene, always on, for D3D9 draws and API instances alike: instances persist until the host changes or removes them, and only changes cost CPU time. |
| Hosts | A D3D9 device: the game's, or the API's own | A D3D9 device, the API's own device, or a D3D11 game's own device (the D3D11 host path). An API-only build leaves the D3D9 frontend out. |

[Architecture](architecture.md) describes the Remix Plus side in detail.

## Features

Remix Plus adds or replaces many features: rendering and image quality, performance work, the NUMOS sky and weather,
menus and tools, API additions, and compatibility fixes. Optional shader features are compile-time variants, and the
sky, clouds and weather come from NUMOS, a separate renderer included as a submodule. The README's
[What's new in Remix Plus v2](../../README.md#whats-new-in-remix-plus-v2) lists them, and
[`docs/CHANGELOG.md`](../../docs/CHANGELOG.md) has every change with its date. The ARM64 and ARM64EC files come from
upstream and are not maintained or built here.

## The API

Remix Plus and upstream share the Remix API's names, but their headers are **not interchangeable**.

- **Separate version lines.** The Remix Plus API is 1.x. Upstream's is 0.x (0.6 at the time of writing), and other forks
  use their own 0.x minors. A runtime rejects a header from another line with
  `REMIXAPI_ERROR_CODE_INCOMPATIBLE_VERSION`. See [Versions](../api/index.md#versions).
- **A different table.** `remixapi_Interface` has the same function names, but its slots are in another order. A plugin
  built against upstream's header and loaded into Remix Plus (or the other way round) would call the wrong functions,
  which is what the version check stops.
- **Different `sType` numbers.** The numbering of `REMIXAPI_STRUCT_TYPE_*` matches upstream up to 24 and diverges
  from 25 on, because both sides added their own structs after that point. Remix Plus's own newer structs and error
  codes use a separate range starting at `0x4E560000`, so they cannot collide with upstream's numbers again.
- **Extensions as named exports and chained structs.** Most Remix Plus additions are named exports found with
  `GetProcAddress`, or structs chained on `pNext`, so a plugin can check for each one.
  [Remix Plus extensions](../api/extensions.md) lists them.
- **Same names, different shape.** Upstream's `UpdateMaterial` is a table slot that needs its GPU-resident scene;
  Remix Plus's `remixapi_UpdateMaterial` is a named export.

A plugin written for upstream needs to be rebuilt against the Remix Plus header, and may need small changes.
[Migrating to the Remix Plus API](../../docs/RemixApi-Migration.md) covers the steps and the traps.

## Licences

| Part | Licence |
| :-- | :-- |
| DXVK's own code | zlib/libpng ([`LICENSE`](../../LICENSE)) |
| RTX Remix's code, and Remix Plus changes in files with NVIDIA's header | MIT ([`LICENSE-MIT`](../../LICENSE-MIT)) |
| NUMOS (`submodules/numos`) | Apache License 2.0, a separate project |
| NVIDIA SDKs such as NRD and SHaRC | Their own NVIDIA licences, used unmodified from submodules |
| Bundled libraries | [`ThirdPartyLicenses.txt`](../../ThirdPartyLicenses.txt) |

Each file's header says which licence applies to it. [`CREDITS.md`](../../CREDITS.md) explains the split in detail
and credits the code taken from other `dxvk-remix` forks. Check a dependency's licence before vendoring, porting or
shipping it, and add its notices in the same change.

## Reporting bugs

Report bugs in the Remix Plus runtime in this repository's issue tracker, not to NVIDIA: upstream does not support
Remix Plus builds. The README's [Reporting issues](../../README.md#reporting-issues) section lists what to include.
Problems with NVIDIA's RTX Remix Toolkit (the modding app) go to NVIDIA's
[`rtx-remix`](https://github.com/NVIDIAGameWorks/rtx-remix) repository. Game-specific problems with an integration go
to that integration's own tracker.
