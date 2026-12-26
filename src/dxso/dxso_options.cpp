#include "dxso_options.h"

#include "../d3d9/d3d9_device.h"

namespace dxvk {

  DxsoOptions::DxsoOptions() {}

  DxsoOptions::DxsoOptions(D3D9DeviceEx* pDevice, const D3D9Options& options) {
    const Rc<DxvkDevice> device = pDevice->GetDXVKDevice();

    const Rc<DxvkAdapter> adapter = device->adapter();

    const DxvkDeviceFeatures& devFeatures = device->features();
    const DxvkDeviceInfo& devInfo = adapter->devicePropertiesExt();

    useDemoteToHelperInvocation
      = (devFeatures.extShaderDemoteToHelperInvocation.shaderDemoteToHelperInvocation);

    useSubgroupOpsForEarlyDiscard
       = (devInfo.coreSubgroup.subgroupSize >= 4)
      && (devInfo.coreSubgroup.supportedStages & VK_SHADER_STAGE_FRAGMENT_BIT)
      && (devInfo.coreSubgroup.supportedOperations & VK_SUBGROUP_FEATURE_BALLOT_BIT);

    // Disable early discard on Nvidia because it may hurt performance
    if (adapter->matchesDriver(DxvkGpuVendor::Nvidia, VK_DRIVER_ID_NVIDIA_PROPRIETARY_KHR, 0, 0))
      useSubgroupOpsForEarlyDiscard = false;
    
    // Apply shader-related options
    strictConstantCopies = options.strictConstantCopies;

    strictPow            = options.strictPow;
    d3d9FloatEmulation   = options.d3d9FloatEmulation;

    shaderModel          = options.shaderModel;

    invariantPosition    = options.invariantPosition;

    forceSamplerTypeSpecConstants = options.forceSamplerTypeSpecConstants;

    vertexFloatConstantBufferAsSSBO = pDevice->GetVertexConstantLayout().floatSize() > devInfo.core.properties.limits.maxUniformBufferRange;

    longMad = options.longMad;

    alphaTestWiggleRoom = options.alphaTestWiggleRoom;

    robustness2Supported = devFeatures.extRobustness2.robustBufferAccess2;

    // All of these change the compiled vertex shaders, so they are read once, here. Without the capture a shader is
    // compiled exactly as it is without these options. Software and mixed vertex processing devices never get it,
    // since the replay cannot patch their constant buffers.
    D3DDEVICE_CREATION_PARAMETERS creation = {};
    pDevice->GetCreationParameters(&creation);
    const bool softwareVertexProcessing =
      (creation.BehaviorFlags & (D3DCREATE_MIXED_VERTEXPROCESSING | D3DCREATE_SOFTWARE_VERTEXPROCESSING)) != 0;
    worldSpaceCapture = D3D9Rtx::WorldSpaceCapture::enable() && !softwareVertexProcessing;
    captureOutputNormal = worldSpaceCapture &&
      parseDxsoSemantic(D3D9Rtx::WorldSpaceCapture::normalOutput(), outputNormalUsage, outputNormalUsageIndex);
    autoOutputNormal = worldSpaceCapture && !captureOutputNormal &&
      (D3D9Rtx::WorldSpaceCapture::analyzeMaterials() || D3D9Rtx::WorldSpaceCapture::meshNormals());
    meshNormals = D3D9Rtx::WorldSpaceCapture::meshNormals();
    meshNormalsOfPlacedCopies = D3D9Rtx::WorldSpaceCapture::meshNormalsOfPlacedCopies();
    removeVertexLighting = worldSpaceCapture && D3D9Rtx::ShaderLights::vertexShaderLights();
    captureCutout = worldSpaceCapture && !D3D9Rtx::WorldSpaceCapture::opacitySamplers().empty();
    captureSecondCoordinate = captureCutout || (worldSpaceCapture && D3D9Rtx::WorldSpaceCapture::shaderLayers());
  }

  bool parseDxsoSemantic(const std::string& name, DxsoUsage& usage, uint32_t& usageIndex) {
    std::string lower;
    for (const char c : name) {
      if (c != ' ' && c != '	') {
        lower += char(std::tolower(static_cast<unsigned char>(c)));
      }
    }
    size_t digits = lower.size();
    while (digits > 0 && std::isdigit(static_cast<unsigned char>(lower[digits - 1]))) {
      --digits;
    }
    const std::string base = lower.substr(0, digits);
    static const std::pair<const char*, DxsoUsage> kUsages[] = {
      { "normal", DxsoUsage::Normal }, { "texcoord", DxsoUsage::Texcoord }, { "tangent", DxsoUsage::Tangent },
      { "binormal", DxsoUsage::Binormal }, { "color", DxsoUsage::Color },
    };
    for (const auto& [usageName, usageValue] : kUsages) {
      if (base == usageName) {
        usage = usageValue;
        // A semantic index has at most two digits (D3D9 allows 0 to 15). A longer one is not a semantic.
        const std::string index = lower.substr(digits);
        if (index.size() > 2) {
          return false;
        }
        usageIndex = index.empty() ? 0 : uint32_t(std::stoul(index));
        return true;
      }
    }
    return false;
  }

}
