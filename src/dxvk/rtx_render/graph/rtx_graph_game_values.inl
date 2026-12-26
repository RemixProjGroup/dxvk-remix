// The game values (SetGameValue keys) the runtime reads, for the Remix Logic catalogue.
// It mirrors the Convention namespaces table in docs/RemixApi.md. scripts/gen_logic_catalogue.py --check and
// test_graph_option_write_policy check that every key in that table is listed here.
//
// X(key, type, meaning, reader, enabledBy): a key ending in '*' is a pattern. type is number, bool or text.
// enabledBy is the option that turns the reader on, or empty when the reader always runs.

X("__sky.lightningStrike", "text", "Each new value is one lightning strike: \"<n>\" or \"<n> <x> <y> <z>\" in render space.", "NUMOS clouds", "rtx.atmosphere.lightningEnable")
X("__sky.lightningFromGame", "bool", "\"1\" stops the automatic lightning strikes, so the sky flashes only when the game does.", "NUMOS clouds", "rtx.atmosphere.lightningEnable")
X("__sky.settings", "text", "The game's live sky settings: \"key=value;key=value\" with NUMOS setting names.", "NUMOS weather", "rtx.weather.gameSky")
X("__sky.originalLight", "text", "The sun or moon of the game's original sky: \"<x> <y> <z> <r> <g> <b>\" with the direction toward it in render space and its linear color.", "Original game sky", "rtx.weather.gameSky")
X("__sky.originalFog", "text", "The fog under the game's original sky: \"<start> <end> <power> <r> <g> <b>\" with distances in render space and a linear color.", "Composite", "rtx.weather.gameSky")
X("__water.fog", "text", "The fog of the water around the camera, set while the camera is under water: \"<start> <end> <power> <r> <g> <b> <surface>\" with distances and the surface height in render space and a linear color of the exposed picture.", "Composite", "rtx.weather.gameSky")
X("__sky.originalStops", "number", "Stops on the brightness of the game's original sky, its light and its fog.", "Original game sky", "rtx.weather.gameSky")
X("__sky.originalExposureBias", "number", "Exposure bias in stops while the game's original sky is shown.", "Tone mapping", "rtx.weather.gameSky")
X("__sky.exposureBias", "number", "Exposure bias in stops, added to the tone mapper's.", "Tone mapping", "rtx.weather.gameSky")
X("__sky.nightCompensation", "number", "How much of the Halo Meter's night compensation applies, 0 to 1 (1 without the value): 0 keeps dim interiors from being darkened like a night.", "Auto exposure", "rtx.weather.gameSky")
X("__sky.interior", "bool", "\"1\" while the player is in an interior: the second cloud layer is off and the v3 haze uses its interior settings.", "NUMOS weather", "rtx.atmosphere.hazeMode")
X("__sky.sealed", "bool", "\"1\" while the interior has no sky at all: the v3 haze then leaves out the sun and the sky.", "NUMOS weather", "rtx.atmosphere.hazeMode")
X("__precip.scale", "number", "Multiplies the rain and snow amounts (0..1); 0 in interiors and wherever the game shows no weather.", "Raster particles", "rtx.rasterParticles.enable")
X("__precip.wind", "text", "Wind velocity added to the fall of rain and snow: \"<x> <y> <z>\" in render-space axes, metres per second.", "Raster particles", "rtx.rasterParticles.enable")
X("__precip.timeScale", "number", "Speed of the rain and snow simulation: 0 while the game is paused.", "Raster particles", "rtx.rasterParticles.enable")
X("__precip.amount", "text", "Rain and snow amounts that replace the weather presets': \"<rain> <snow>\", each 0..1.", "Raster particles", "rtx.rasterParticles.enable")
X("__mcrtx.world_origin.x", "number", "X of the render origin the host submits the scene relative to.", "Camera origin", "rtx.worldOrigin.enable")
X("__mcrtx.world_origin.y", "number", "Y of the render origin the host submits the scene relative to.", "Camera origin", "rtx.worldOrigin.enable")
X("__mcrtx.world_origin.z", "number", "Z of the render origin the host submits the scene relative to.", "Camera origin", "rtx.worldOrigin.enable")
X("__grade.saturation", "number", "Saturation of the game's colour grade.", "Game grade", "rtx.tonemap.gameGrade")
X("__grade.contrast", "number", "Contrast of the game's colour grade.", "Game grade", "rtx.tonemap.gameGrade")
X("__grade.brightness", "number", "Brightness of the game's colour grade.", "Game grade", "rtx.tonemap.gameGrade")
X("__grade.tint", "text", "Tint of the game's colour grade: \"<r> <g> <b> <amount>\".", "Game grade", "rtx.tonemap.gameGrade")
X("__world.id", "text", "Names the world or cell the game shows. Zones with \"Only in world\" set count only while it matches.", "Zones", "rtx.zones.enable")
X("logic.*", "text", "Values graphs share: one graph writes logic.<name> with a Game Value Write component, others read it.", "Remix Logic graphs", "")
X("*", "number", "Any key a RemixFx effect binds a parameter to with param.<id>.gameValue.", "RemixFx effects", "")
