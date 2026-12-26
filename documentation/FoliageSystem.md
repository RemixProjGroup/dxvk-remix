# Foliage System

To achieve realistic foliage rendering in games, Remix employs a subsurface scattering simulation using a single scattering approximation. The complexity of the volumetric equation is simplified by focusing solely on the boundary-to-volume interaction and restricting it to single-time scattering. This reduces the problem to a scattering radiance equation, similar to the well-known reflection rendering equation. The only difference is the BSDF based on foliage surface fresnel, thickness, volume absorption, and anisotropic properties.

User Instructions:
1. Enable Thin Opaque Surface Globally: Set [rtx.subsurface.enableThinOpaque] to true in your global settings.
2. Material Replacement
3. Foliage Properties Setup in Editor:
    a. [Subsurface Transmittance Color]: The transmittance color of subsurface material. The unit is [mm^-1].
    b. [Subsurface Measurement Distance]: The thickness of the foliage surface in the range [0, 16]. Incidence radiance is attenuated proportionally to the thickness. The unit is [mm].
    c. [Subsurface Single Scattering Albedo]: The coefficient determines how much energy is scattered when trace through subsurface materials.
    d. [Subsurface Volumetric Anisotropy]: The anisotropy of the scattering phase function (-1 being backscattering, 0 being isotropic, 1 being forward scattering).
4. Optional: Setup Foliage Texture Maps:
    a. [Subsurface Transmittance Color Map]
    b. [Subsurface Measurement Distance Map]
    c. [Subsurface Single Scattering Albedo Map]

Real-time debug interface:
1. Debugging View: Enable [Is Thin Opaque](../RtxOptions.md) or [rtx.debugView.debugViewIdx = 800] to verify if thin opaque materials are correctly set up.

## Colors of replacement plants

A mesh replacement can tint its leaves one by one with `displayColor`, which Remix reads as vertex colors in linear light. By default they only count where the game's own draw uses vertex colors.

- [rtx.replacementMeshVertexColor](../RtxOptions.md) multiplies the albedo of each replacement mesh that has a material of its own by its vertex colors, with their full strength and brightness. Light that passes through a leaf takes the same tint (see below). Vertex colors end at 1, so a mod that needs brighter tints divides them by a common factor and puts that factor into the material's `albedo_tint`.
- [rtx.replacementFoliageColorVariation](../RtxOptions.md) tints whole plants by the place they stand at, from yellow green to blue green, and darkens some. It applies to meshes whose material is thin opaque, so trunks and other objects keep their color. The tint changes smoothly over the ground, with differences between neighbors and between patches of about 20 meters (`rtx_foliage_tint.h`). A tint never adds light. Placements that the host GPU-instances in one draw share one tint.

## Thin-walled transmission

Where the energy-conserving BSDF shades a thin-opaque material (`rtx.opaqueMaterial.energyConservingBsdf.mode` "All opaque materials", or "Opt-in materials only" with OpenPBR inputs), a measurement distance of 0.05 or less (after `rtx.subsurface.surfaceThicknessScale`, `THIN_WALLED_MAX_MEASUREMENT_DISTANCE`) selects OpenPBR's thin-walled diffuse transmission instead of the legacy models below. It is meant for leaves and grass: alpha-tested cards that let the diffuse light through.

- Inputs: the transmission colour t is `subsurfaceSingleScatteringAlbedo` times `subsurfaceSingleScatteringAlbedoTexture` (each 1 when absent), times the opacity. When the texture is the material's albedo texture and `rtx.subsurface.transmittanceFollowsAlbedo` is on, it is read like the albedo: no second gamma decode of an sRGB view, and the albedo tint and the color stage with its vertex colors applied (the same extension flags as the diffusion-profile transmittance). A grey constant w with the albedo texture transmits w times the albedo. The transmittance colour, the thickness texture and the anisotropy are not used.
- Share: s = max(t) / max(albedo), clamped to [0, 1]. The diffuse reflection keeps 1 - s of the base diffuse energy, so (1 - s) albedo + t stays at or below 1 per channel. With t = w albedo, s = w and reflection plus transmission is the albedo.
- Transmission: (1 - E_spec(n.v)) t / pi on the far side, a cosine lobe. E_spec is the specular lobe's directional albedo, as for the diffuse reflection, so a white base with any share reflects plus transmits exactly 1. Indirect rays sample it and light sampling evaluates it with the same function.
- Layers: the transmission passes the coat and the fuzz on the view's side and on the light's side (the card has the same layers on both faces): coat base weight and fuzz base weight at n.v and at |n.l|. The light reflected back by the far face's coat is not followed, so a coated leaf transmits a little less than the energy allows.
- Lobe probability: the transmission lobe is weighted by (1 - E_spec) t and the view-side layer factors, the diffuse reflection by 1 - s. The minimum probability of `rtx.minOpaqueDiffuseTransmissionLobeSamplingProbability` still applies. The RTXDI target and the light-selection weight use t and 1 - s.
- Shadows: a thin-walled surface lets no straight-through light pass. Shadow rays see its opacity only, so leaves cast cutout shadows. Coloured shadows through leaves are not modelled. The integrators therefore keep their lean shadow-ray kernels while every thin-opaque material of the scene is thin-walled (`RtFrameFeatures::kSceneThinOpaqueShadows`). The shadow ray of a leaf still starts on the light's side of the card.
- Signals: the transmission goes to the diffuse signal, as before. With t following the albedo, demodulation by the albedo removes the leaf texture from it as from the reflection.
- Kernels: the code is in every kernel, so a leaf does not select the larger `layers` kernels (`docs/ShaderVariants.md`), and looks the same with and without a coated material in the scene. Only the coat and fuzz factors are in the `layers` kernels. Under "Opt-in materials only", OpenPBR inputs select the `layers` kernels. The G-buffer pass leaves its lean kernels while a thin-opaque material exists, since it reads the transmission there.
- Debug view 924 is a furnace for this model (`documentation/EnergyConservingBsdf.md`, "Furnace debug view"). `scripts/verify_thin_transmission.py` checks the formulas on the CPU.

Legacy shading and distances above 0.05 keep the legacy models:

- At or below 0.05 ("Lambert"): indirect rays halve the diffuse reflection and transmit (1 - F(n.v)) albedo / 2 through a cosine lobe, while light sampling evaluates the full reflection and the Hanrahan term below. The two disagree. `scripts/verify_thin_transmission.py` shows the numbers.
- Above 0.05: Hanrahan's single-scattering transmission with the transmittance colour, the distance and the anisotropy. It transmits at most about 0.10 (isotropic) to 0.29 (anisotropy 0.8) of the single-scattering albedo and does not reduce the reflection. Its response to the transmittance colour is not monotonic.

Limitations and Future consideration:
1. Multiple Scattering Support: Future iterations may provide support for multiple scattering, allowing some radiance to scatter back to the same side of the surface. This aligns closer with realism and has the potential to enhance render quality.
