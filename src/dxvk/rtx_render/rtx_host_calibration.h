#pragma once

// The host's light calibration.
//
// A game's lights and emissives come in the game's own units, while a physical sky provider (NUMOS) lights the
// scene in physical units (FrameOutputs::luxPerUnit: one Remix illuminance unit in lux). These options convert
// the game's units to the same physical scale, so a street lamp and the moon land at their real ratio.
//
//   lightsEv            every game / API / converted light (not the sky provider's own sun, moons and
//                       lightning), as a scale 2^lightsEv on their radiance;
//   emissiveOffsetEv    emissive surfaces relative to the lights: their scale is 2^(lightsEv + emissiveOffsetEv).
//                       Games usually author emissives and lights on different scales, hence a separate offset,
//                       stated relative to the lights so the two move together.
//
// Both default to 0, which takes the game's units as Remix's. rtx.emissiveIntensity and
// rtx.lightConversionIntensityFactor stay content factors at 1, and a game integration's own light gain should
// only match the engine's falloff. Measure with the photometer (dev menu, Diagnostics) and the handoff's procedure.

#include <cmath>

#include "rtx_option.h"

namespace dxvk {

  class HostCalibration {
  public:
    RTX_OPTION("rtx.hostCalibration", float, lightsEv, 0.0f,
               "Converts the game's light units to physical units: the radiance of every game, API and converted light "
               "is scaled by 2^lightsEv (stops). The sky provider's own lights (the NUMOS sun, moons and lightning) are "
               "physical already and are not scaled. 0 = use the game's units as they are. Measure it with the "
               "photometer (Diagnostics).");
    RTX_OPTION("rtx.hostCalibration", float, emissiveOffsetEv, 0.0f,
               "The level of emissive surfaces relative to the lights, in stops: emissives are scaled by 2^(lightsEv + "
               "emissiveOffsetEv). Games author emissives and lights on different scales, and this sets the difference.");

    RTX_OPTION("rtx.hostCalibration", bool, exposureRelativeEmissiveBlends, false,
               "Caps the brightest colour channel of blended surfaces that emit (the alpha-blended, additive and "
               "screen-blended effects a game adds on top of its lit image: fire, explosions, muzzle flashes, sparks, "
               "glows) at emissiveBlendDisplayLevel for the current exposure, scaling the other channels with it. An "
               "over-driven coloured effect keeps its colour instead of the tone mapper turning it white; effects below "
               "the cap keep their physical emission.");
    RTX_OPTION("rtx.hostCalibration", float, emissiveBlendDisplayLevel, 0.5f,
               "With exposureRelativeEmissiveBlends: the exposed level, before tone mapping, that a blended emitter's "
               "brightest channel may reach. Range 0 to 16; around 1 is display white.");
    RTX_OPTION("rtx.hostCalibration", bool, emissiveBlendsKeepShading, false,
               "With exposureRelativeEmissiveBlends: emissiveBlendDisplayLevel is the level of a pure white, fully opaque "
               "part of a blended emitter, and its darker and fainter parts stay below it in proportion. Without it every "
               "part that would be brighter than that level is cut off there, so in a dark place a faint beam of light or a "
               "glow turns into a flat patch.");
    RTX_OPTION("rtx.hostCalibration", bool, emissiveBlendsFollowExposure, false,
               "With emissiveBlendsKeepShading: blended emitters are also brightened to emissiveBlendDisplayLevel where the "
               "exposure is low, so a fire looks the same in daylight as at night, as a game draws it over its finished "
               "picture. Without it an effect emits a fixed amount of light, which is lost beside the sun. An effect with the "
               "intensity of rtx.emissiveBlendOverrideEmissiveIntensity or more reaches the level, and a weaker one stays "
               "below it in proportion.");

    RTX_OPTION("rtx.hostCalibration", bool, exposureRelativeViewModelEmissive, false,
               "View model surfaces that glow (a first-person weapon's lights, a wrist computer's screen and lamps) glow "
               "relative to the exposure: their emission is multiplied by viewModelEmissiveReferenceExposure / exposure, "
               "so they look the same on screen in a dark room as in daylight, as a game draws them. Without it, auto "
               "exposure lifting a dark scene lifts these too, and a lit screen turns into a flat, clipped colour. Applies "
               "to every hit on a view model surface, so the light such a screen casts on the hands follows too. Its blended "
               "layers (a lamp's glow, a muzzle flash) follow this instead of exposureRelativeEmissiveBlends.");
    RTX_OPTION("rtx.hostCalibration", float, viewModelEmissiveReferenceExposure, 1.0f,
               "With exposureRelativeViewModelEmissive: the exposure (linear, rtx.tonemap.exposureBias included) at which "
               "view model surfaces glow at their authored level. Higher values make them brighter. Range 0.01 to 1024.");

    RTX_OPTION("rtx.hostCalibration", float, seenEmissiveDisplayLevel, 0.0f,
               "The brightest a glowing surface looks when the camera sees it directly, through glass or in a mirror: the "
               "exposed level, before tone mapping, of a solid white emitter with a material emissive intensity of 1. All "
               "directly seen emitters are dimmed by the same factor, so they keep their colours and their brightness "
               "relative to each other, and the light they cast on their surroundings stays the same. Use it when lit "
               "signs, lamps and screens burn out to white in dark scenes. With a game whose emitters have an intensity "
               "of 64, 1/64 shows white at about display white. Blended effects follow emissiveBlendDisplayLevel, and view "
               "models follow viewModelEmissiveReferenceExposure where those are on. Range 0 to 16. 0 = off.");

    RTX_OPTION("rtx", bool, emissiveFollowsAlphaBlend, false,
               "A surface with standard (or reverse) alpha blending emits in proportion to its opacity, as the game's "
               "blend (source x alpha) shows it. Off, its emission ignores the opacity, so a glowing particle card glows "
               "over its whole rectangle, transparent texels included. The additive blend modes already scale emission "
               "by alpha.");

    static float lightScale() { return std::exp2(lightsEv()); }
    static float emissiveScale() { return std::exp2(lightsEv() + emissiveOffsetEv()); }
  };

}
