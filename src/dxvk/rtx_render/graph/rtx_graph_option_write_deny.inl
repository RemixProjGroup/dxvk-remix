// The options a Remix Logic graph may not write although their type and flags allow it.
// documentation/RemixLogic.md, "Which options a graph can write", says how this list was decided.
//
// X(name, reason): a name ending in '.' matches every option under that prefix, any other name matches one option.
// Every entry must match at least one registered option (checked by scripts/gen_logic_catalogue.py --check).

// Graphs would control their own evaluation.
X("rtx.graph.", "Controls graph evaluation itself.")

// Read when the Vulkan instance, adapter or device is created.
X("rtx.disableAMDSwitchableGraphics", "Read once, when the Vulkan instance is created.")
X("rtx.present.disableNvPresentLayer", "Read once, when the Vulkan instance is created.")
X("rtx.present.queueGlobalPriority", "Read once, when the Vulkan device and its queues are created.")
X("rtx.debug.logPipelineStats", "Read once, when the Vulkan device is created.")
X("rtx.deviceFaultDiagnostics", "Read once, when the Vulkan device is created.")
X("rtx.nsight.", "Read once, before the Vulkan instance is created.")
X("rtx.io.", "Read once, when RTX IO is initialized. Later reads assume the start-up value.")

// Read when pipelines and shaders are first set up.
X("rtx.pipelineCache.persist", "Read once, when the pipeline cache is created.")
X("rtx.pipelineCache.keepAcrossBuilds", "Read once, when the pipeline cache is loaded at start-up.")
X("rtx.shader.recompileOnLaunch", "Read once, when the shader manager is created.")
X("rtx.initializer.asyncShaderFinalizing", "Read once, when the runtime initializes.")
X("rtx.alphaBake.softwareOmmSimulateNoExtension", "Read once and cached for the life of the process.")

// Read by one-time initialization.
X("rtx.raytraceModePreset", "Read once, when the runtime initializes.")
X("rtx.applicationId", "Read once, when NGX is initialized.")
X("rtx.denoiserMode", "Read once, when the denoiser is created.")
X("rtx.denoiserIndirectMode", "Read once, when the denoiser is created.")
X("rtx.denoiser.maxDirectHitTContribution", "Read once, when the denoiser is created.")
X("rtx.debugView.composite.numColumnsInRuntimeValuesSets", "Read once, when the debug views are created.")
X("rtx.rayPortalCameraInBetweenPortalsCorrectionThreshold", "Read once, when the ray portal manager is created.")
X("rtx.numGeometryProcessingThreads", "Read once, when the geometry worker threads are started.")
X("rtx.autoScaleGeometryProcessingThreads", "Read once, when the geometry worker threads are started.")
X("rtx.enableInputQueuePing", "Read once, when the swap chain is created.")
X("rtx.useNewGuiInputMethod", "Read once, when the menu overlay is created.")
X("rtx.holdGameInputInNativeHosts", "Read once, when the input hooks and the menu overlay are set up.")
X("rtx.apiRecord.enable", "Read once, when the API host registers its device.")
X("rtx.displacement.coneMap.cacheMaxMB", "Read once, when the cone map cache is trimmed at start-up.")

// Sizes an allocation made once and has no change handler that rebuilds it.
X("rtx.volumetrics.enableInPortals", "Sizes the froxel volumes when they are allocated. A later change leaves them inconsistent.")

// Read only before the first frames.
X("rtx.hideSplashMessage", "Read only while the start-up splash message is shown.")
X("rtx.adaptiveResolutionReservedGPUMemoryGiB", "Read only before the render targets are created.")
