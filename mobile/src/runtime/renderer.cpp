#include "renderer.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifdef __ANDROID__
#include <android/log.h>
#endif

namespace {
const uint32_t kTraceSpv[] = {
#include "pathtrace.comp.inc"
};
const uint32_t kTemporalSpv[] = {
#include "temporal.comp.inc"
};
const uint32_t kAtrousSpv[] = {
#include "atrous.comp.inc"
};
const uint32_t kComposeSpv[] = {
#include "compose.comp.inc"
};
const char* const kExtensions[] = { VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME, VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME };
constexpr uint32_t kStorageImages = 10;
constexpr VkDeviceSize kBlockSize = 16u << 20;

VkDeviceSize alignUp(VkDeviceSize v, VkDeviceSize a) { return a ? (v + a - 1) / a * a : v; }

struct Features {
  VkPhysicalDeviceFeatures2 core{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
  VkPhysicalDeviceVulkan12Features v12{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
  VkPhysicalDeviceAccelerationStructureFeaturesKHR as{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR };
  VkPhysicalDeviceRayQueryFeaturesKHR rq{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR };
  Features() { core.pNext = &v12; v12.pNext = &as; as.pNext = &rq; }
};

bool createInstance(VkInstance& out, std::string& error) {
  uint32_t version = VK_API_VERSION_1_0;
  vkEnumerateInstanceVersion(&version);
  if (version < VK_API_VERSION_1_2) { error = "Vulkan 1.2 loader"; return false; }
  VkApplicationInfo app{ VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "remix-plus-mobile", 1, "remix-plus-mobile", 1, VK_API_VERSION_1_2 };
  VkInstanceCreateInfo ci{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app, 0, nullptr, 0, nullptr };
  const char* validation = "VK_LAYER_KHRONOS_validation";
  if (std::getenv("REMIX_MOBILE_VALIDATION")) { ci.enabledLayerCount = 1; ci.ppEnabledLayerNames = &validation; }
  VkResult r = vkCreateInstance(&ci, nullptr, &out);
  if (r != VK_SUCCESS) { error = "a Vulkan driver"; return false; }
  return true;
}

// Fills info for one GPU. info.missing names what it lacks.
void inspect(VkPhysicalDevice phys, rpm::DeviceInfo& info, uint32_t& family) {
  VkPhysicalDeviceProperties props; vkGetPhysicalDeviceProperties(phys, &props);
  info.name = props.deviceName; info.apiVersion = props.apiVersion; info.vendorId = props.vendorID; info.deviceId = props.deviceID;
  auto need = [&](bool ok, const char* what) { if (!ok) { if (!info.missing.empty()) info.missing += ", "; info.missing += what; } };
  need(props.apiVersion >= VK_API_VERSION_1_2, "Vulkan 1.2");
  uint32_t n = 0; vkEnumerateDeviceExtensionProperties(phys, nullptr, &n, nullptr);
  std::vector<VkExtensionProperties> ext(n); vkEnumerateDeviceExtensionProperties(phys, nullptr, &n, ext.data());
  bool haveExt = true;
  for (const char* e : kExtensions) {
    bool have = std::any_of(ext.begin(), ext.end(), [&](const VkExtensionProperties& p) { return !std::strcmp(p.extensionName, e); });
    haveExt &= have; need(have, e);
  }
  if (haveExt && props.apiVersion >= VK_API_VERSION_1_2) {
    Features f; vkGetPhysicalDeviceFeatures2(phys, &f.core);
    need(f.as.accelerationStructure, "accelerationStructure"); need(f.rq.rayQuery, "rayQuery");
    need(f.v12.bufferDeviceAddress, "bufferDeviceAddress"); need(f.v12.runtimeDescriptorArray, "runtimeDescriptorArray");
    need(f.v12.descriptorBindingPartiallyBound, "descriptorBindingPartiallyBound");
    need(f.v12.shaderSampledImageArrayNonUniformIndexing, "shaderSampledImageArrayNonUniformIndexing");
  }
  need(props.limits.maxPerStageDescriptorStorageImages >= kStorageImages, "10 storage images per stage");
  vkGetPhysicalDeviceQueueFamilyProperties(phys, &n, nullptr);
  std::vector<VkQueueFamilyProperties> q(n); vkGetPhysicalDeviceQueueFamilyProperties(phys, &n, q.data());
  family = ~0u;
  for (uint32_t i = 0; i < n; ++i) // texture mips are made with blits, which need a graphics queue
    if ((q[i].queueFlags & (VK_QUEUE_COMPUTE_BIT | VK_QUEUE_GRAPHICS_BIT)) == (VK_QUEUE_COMPUTE_BIT | VK_QUEUE_GRAPHICS_BIT)) { family = i; break; }
  need(family != ~0u, "a graphics and compute queue");
  uint32_t room = std::min(props.limits.maxPerStageDescriptorSampledImages, props.limits.maxDescriptorSetSampledImages);
  if (props.limits.maxPerStageResources > 32) room = std::min(room, props.limits.maxPerStageResources - 32);
  info.maxTextures = std::min(room, 2048u);
  need(info.maxTextures >= 16, "16 sampled images per stage");
  info.supported = info.missing.empty();
}
} // namespace

namespace rpm {

void logf(const char* fmt, ...) {
  va_list args; va_start(args, fmt);
#ifdef __ANDROID__
  __android_log_vprint(ANDROID_LOG_INFO, "RemixMobile", fmt, args);
#else
  std::fputs("[RemixMobile] ", stderr); std::vfprintf(stderr, fmt, args); std::fputc('\n', stderr);
#endif
  va_end(args);
}

DeviceInfo Renderer::probe() {
  DeviceInfo best; VkInstance inst = VK_NULL_HANDLE;
  if (!createInstance(inst, best.missing)) return best;
  uint32_t n = 0; vkEnumeratePhysicalDevices(inst, &n, nullptr);
  std::vector<VkPhysicalDevice> phys(n); vkEnumeratePhysicalDevices(inst, &n, phys.data());
  best.missing = "a Vulkan device";
  for (VkPhysicalDevice p : phys) { DeviceInfo i; uint32_t family; inspect(p, i, family); if (best.name.empty() || i.supported) best = i; if (i.supported) break; }
  vkDestroyInstance(inst, nullptr);
  return best;
}

bool Renderer::check(VkResult r, const char* what) {
  if (r == VK_SUCCESS) return true;
  if (r == VK_ERROR_DEVICE_LOST) m_lost = true;
  m_error = std::string(what) + " returned " + std::to_string(r);
  logf("%s", m_error.c_str());
  return false;
}

// ---------------------------------------------------------------- memory

bool Renderer::allocate(const VkMemoryRequirements& req, MemKind kind, bool image, Allocation& out) {
  const VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  // Phones share one memory between CPU and GPU, so the first Upload choice needs no staging copy there.
  const std::vector<VkMemoryPropertyFlags> wanted =
    kind == MemKind::Gpu ? std::vector<VkMemoryPropertyFlags>{ VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0 }
    : kind == MemKind::Upload ? std::vector<VkMemoryPropertyFlags>{ host | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, host }
    : std::vector<VkMemoryPropertyFlags>{ host | VK_MEMORY_PROPERTY_HOST_CACHED_BIT, host };
  for (VkMemoryPropertyFlags want : wanted) for (uint32_t type = 0; type < m_memProps.memoryTypeCount; ++type) {
    if (!(req.memoryTypeBits & (1u << type)) || (m_memProps.memoryTypes[type].propertyFlags & want) != want) continue;
    uint32_t pool = 0;
    while (pool < m_pools.size() && !(m_pools[pool].type == type && m_pools[pool].image == image)) ++pool;
    if (pool == m_pools.size()) m_pools.push_back({ type, image, {} });
    Pool& p = m_pools[pool];
    for (int attempt = 0; attempt < 2; ++attempt) {
      for (uint32_t b = 0; b < p.blocks.size(); ++b) {
        Block& block = p.blocks[b];
        if (!block.memory || ((want & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) && !block.map)) continue;
        for (size_t i = 0; i < block.free.size(); ++i) {
          Range r = block.free[i];
          VkDeviceSize start = alignUp(r.offset, req.alignment), pad = start - r.offset;
          if (pad + req.size > r.size) continue;
          block.free.erase(block.free.begin() + i);
          if (r.size > pad + req.size) block.free.insert(block.free.begin() + i, Range{ start + req.size, r.size - pad - req.size });
          if (pad) block.free.insert(block.free.begin() + i, Range{ r.offset, pad });
          out = { block.memory, start, req.size, block.map ? static_cast<char*>(block.map) + start : nullptr, pool, b };
          return true;
        }
      }
      if (attempt) break;
      VkMemoryAllocateFlagsInfo flags{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO, nullptr, VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT, 0 };
      VkMemoryAllocateInfo ai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, image ? nullptr : &flags, std::max(kBlockSize, req.size), type };
      Block block{ VK_NULL_HANDLE, ai.allocationSize, nullptr, { { 0, ai.allocationSize } } };
      if (vkAllocateMemory(m_dev, &ai, nullptr, &block.memory) != VK_SUCCESS) break;
      // Mapped whenever it can be, not only when asked for: a phone can have one kind of memory for everything, and then uploads land in this block too.
      if ((m_memProps.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) && vkMapMemory(m_dev, block.memory, 0, VK_WHOLE_SIZE, 0, &block.map) != VK_SUCCESS) {
        block.map = nullptr;
        if (want & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) { vkFreeMemory(m_dev, block.memory, nullptr); break; }
      }
      m_memoryBytes += block.size;
      auto slot = std::find_if(p.blocks.begin(), p.blocks.end(), [](const Block& b) { return !b.memory; });
      if (slot != p.blocks.end()) *slot = std::move(block); else p.blocks.push_back(std::move(block));
    }
  }
  m_error = "out of device memory"; logf("%s", m_error.c_str());
  return false;
}

void Renderer::release(Allocation& a) {
  if (!a.memory) return;
  Block& block = m_pools[a.pool].blocks[a.block];
  auto it = std::lower_bound(block.free.begin(), block.free.end(), a.offset, [](const Range& r, VkDeviceSize o) { return r.offset < o; });
  it = block.free.insert(it, Range{ a.offset, a.size });
  if (it + 1 != block.free.end() && it->offset + it->size == (it + 1)->offset) { it->size += (it + 1)->size; block.free.erase(it + 1); }
  if (it != block.free.begin() && (it - 1)->offset + (it - 1)->size == it->offset) { (it - 1)->size += it->size; block.free.erase(it); }
  if (block.free.size() == 1 && block.free[0].size == block.size) {
    vkFreeMemory(m_dev, block.memory, nullptr); m_memoryBytes -= block.size; block = Block{};
  }
  a = {};
}

bool Renderer::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, MemKind kind, Buffer& out, VkDeviceSize alignment) {
  VkBufferCreateInfo ci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, std::max<VkDeviceSize>(size, 16), usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr };
  Buffer b; b.size = ci.size;
  if (!check(vkCreateBuffer(m_dev, &ci, nullptr, &b.handle), "vkCreateBuffer")) return false;
  VkMemoryRequirements req; vkGetBufferMemoryRequirements(m_dev, b.handle, &req);
  req.alignment = std::max(req.alignment, alignment);
  if (!allocate(req, kind, false, b.mem)) { vkDestroyBuffer(m_dev, b.handle, nullptr); return false; }
  vkBindBufferMemory(m_dev, b.handle, b.mem.memory, b.mem.offset);
  b.map = b.mem.map;
  VkBufferDeviceAddressInfo ai{ VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO, nullptr, b.handle };
  b.address = m_bufferAddress(m_dev, &ai);
  out = b;
  return true;
}
void Renderer::destroyBuffer(Buffer& b) { if (b.handle) vkDestroyBuffer(m_dev, b.handle, nullptr); release(b.mem); b = {}; }
bool Renderer::reserve(Buffer& b, VkDeviceSize size, VkBufferUsageFlags usage, MemKind kind, VkDeviceSize alignment) {
  if (b.handle && b.size >= size) return true;
  destroyBuffer(b);
  return createBuffer(size + size / 2, usage, kind, b, alignment);
}

bool Renderer::createImage(uint32_t w, uint32_t h, uint32_t mips, VkFormat format, VkImageUsageFlags usage, Image& out) {
  VkImageCreateInfo ci{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
  ci.imageType = VK_IMAGE_TYPE_2D; ci.format = format; ci.extent = { w, h, 1 }; ci.mipLevels = mips; ci.arrayLayers = 1;
  ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.tiling = VK_IMAGE_TILING_OPTIMAL; ci.usage = usage;
  Image img;
  if (!check(vkCreateImage(m_dev, &ci, nullptr, &img.handle), "vkCreateImage")) return false;
  VkMemoryRequirements req; vkGetImageMemoryRequirements(m_dev, img.handle, &req);
  if (!allocate(req, MemKind::Gpu, true, img.mem)) { vkDestroyImage(m_dev, img.handle, nullptr); return false; }
  vkBindImageMemory(m_dev, img.handle, img.mem.memory, img.mem.offset);
  VkImageViewCreateInfo vi{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
  vi.image = img.handle; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = format; vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, mips, 0, 1 };
  if (!check(vkCreateImageView(m_dev, &vi, nullptr, &img.view), "vkCreateImageView")) { destroyImage(img); return false; }
  out = img;
  return true;
}
void Renderer::destroyImage(Image& i) {
  if (i.view) vkDestroyImageView(m_dev, i.view, nullptr);
  if (i.handle) vkDestroyImage(m_dev, i.handle, nullptr);
  release(i.mem); i = {};
}

// ---------------------------------------------------------------- startup

bool Renderer::init(std::string& error) {
  DeviceInfo info;
  if (!createInstance(m_instance, error)) return false;
  uint32_t n = 0; vkEnumeratePhysicalDevices(m_instance, &n, nullptr);
  std::vector<VkPhysicalDevice> phys(n); vkEnumeratePhysicalDevices(m_instance, &n, phys.data());
  for (VkPhysicalDevice p : phys) { DeviceInfo i; uint32_t f; inspect(p, i, f); info = i; if (i.supported) { m_phys = p; m_family = f; break; } }
  if (!m_phys) { error = (info.name.empty() ? std::string("no Vulkan device") : info.name + " lacks " + info.missing); shutdown(); return false; }
  m_maxTextures = info.maxTextures;
  vkGetPhysicalDeviceMemoryProperties(m_phys, &m_memProps);
  VkPhysicalDeviceAccelerationStructurePropertiesKHR asProps{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR };
  VkPhysicalDeviceProperties2 props{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &asProps, {} };
  vkGetPhysicalDeviceProperties2(m_phys, &props); m_props = props.properties;
  m_scratchAlign = std::max<VkDeviceSize>(asProps.minAccelerationStructureScratchOffsetAlignment, 16);

  Features have; vkGetPhysicalDeviceFeatures2(m_phys, &have.core);
  Features f;
  f.core.features.textureCompressionASTC_LDR = have.core.features.textureCompressionASTC_LDR;
  f.core.features.textureCompressionETC2 = have.core.features.textureCompressionETC2;
  f.core.features.textureCompressionBC = have.core.features.textureCompressionBC;
  f.v12.bufferDeviceAddress = f.v12.runtimeDescriptorArray = f.v12.descriptorBindingPartiallyBound = f.v12.shaderSampledImageArrayNonUniformIndexing = f.v12.descriptorIndexing = VK_TRUE;
  f.v12.descriptorIndexing = have.v12.descriptorIndexing;
  f.as.accelerationStructure = VK_TRUE; f.rq.rayQuery = VK_TRUE;
  float priority = 0.5f;
  VkDeviceQueueCreateInfo qi{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, m_family, 1, &priority };
  VkDeviceCreateInfo di{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f.core, 0, 1, &qi, 0, nullptr, uint32_t(std::size(kExtensions)), kExtensions, nullptr };
  if (!check(vkCreateDevice(m_phys, &di, nullptr, &m_dev), "vkCreateDevice")) { error = m_error; shutdown(); return false; }
  vkGetDeviceQueue(m_dev, m_family, 0, &m_queue);
#define RPM_LOAD(member, name) member = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(m_dev, #name))
  RPM_LOAD(m_createAS, vkCreateAccelerationStructureKHR); RPM_LOAD(m_destroyAS, vkDestroyAccelerationStructureKHR);
  RPM_LOAD(m_asSizes, vkGetAccelerationStructureBuildSizesKHR); RPM_LOAD(m_buildAS, vkCmdBuildAccelerationStructuresKHR);
  RPM_LOAD(m_bufferAddress, vkGetBufferDeviceAddress);
  RPM_LOAD(m_asAddress, vkGetAccelerationStructureDeviceAddressKHR);
#undef RPM_LOAD
  VkCommandPoolCreateInfo pi{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, m_family };
  bool ok = check(vkCreateCommandPool(m_dev, &pi, nullptr, &m_cmdPool), "vkCreateCommandPool");
  VkCommandBufferAllocateInfo ci{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, m_cmdPool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
  ok = ok && check(vkAllocateCommandBuffers(m_dev, &ci, &m_cmd), "vkAllocateCommandBuffers");
  VkFenceCreateInfo fi{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0 };
  ok = ok && check(vkCreateFence(m_dev, &fi, nullptr, &m_fence), "vkCreateFence");
  if (ok && m_props.limits.timestampComputeAndGraphics) {
    VkQueryPoolCreateInfo q{ VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, nullptr, 0, VK_QUERY_TYPE_TIMESTAMP, 2, 0 };
    vkCreateQueryPool(m_dev, &q, nullptr, &m_queries);
  }
  if (!ok || !createPipelines()) { error = m_error; shutdown(); return false; }
  for (uint32_t i = m_maxTextures; i > 0; --i) m_freeSlots.push_back(i - 1);
  logf("ray tracing on %s, Vulkan %u.%u, %u texture slots", m_props.deviceName, VK_API_VERSION_MAJOR(m_props.apiVersion), VK_API_VERSION_MINOR(m_props.apiVersion), m_maxTextures);
  return true;
}

bool Renderer::createPipelines() {
  for (uint32_t i = 0; i < 8; ++i) {
    VkSamplerCreateInfo si{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    si.magFilter = si.minFilter = (i & 4) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR; si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    si.addressModeU = (i & 1) ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.addressModeV = (i & 2) ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
    si.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT; si.maxLod = VK_LOD_CLAMP_NONE;
    if (!check(vkCreateSampler(m_dev, &si, nullptr, &m_samplers[i]), "vkCreateSampler")) return false;
  }
  std::vector<VkDescriptorSetLayoutBinding> b;
  auto add = [&](uint32_t binding, VkDescriptorType type, uint32_t count, const VkSampler* s = nullptr) { b.push_back({ binding, type, count, VK_SHADER_STAGE_COMPUTE_BIT, s }); };
  add(0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1); add(1, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1);
  for (uint32_t i = 2; i <= 5; ++i) add(i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1);
  for (uint32_t i = 6; i <= 15; ++i) add(i, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1);
  add(16, VK_DESCRIPTOR_TYPE_SAMPLER, 8, m_samplers); add(17, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, m_maxTextures);
  std::vector<VkDescriptorBindingFlags> flags(b.size(), 0); flags.back() = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
  VkDescriptorSetLayoutBindingFlagsCreateInfo bf{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO, nullptr, uint32_t(flags.size()), flags.data() };
  VkDescriptorSetLayoutCreateInfo li{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, &bf, 0, uint32_t(b.size()), b.data() };
  if (!check(vkCreateDescriptorSetLayout(m_dev, &li, nullptr, &m_setLayout), "vkCreateDescriptorSetLayout")) return false;
  VkPipelineLayoutCreateInfo pl{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &m_setLayout, 0, nullptr };
  if (!check(vkCreatePipelineLayout(m_dev, &pl, nullptr, &m_layout), "vkCreatePipelineLayout")) return false;
  VkDescriptorPoolSize sizes[] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2 }, { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 2 }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 8 },
    { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 * kStorageImages }, { VK_DESCRIPTOR_TYPE_SAMPLER, 16 }, { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2 * m_maxTextures } };
  VkDescriptorPoolCreateInfo dp{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 2, uint32_t(std::size(sizes)), sizes };
  if (!check(vkCreateDescriptorPool(m_dev, &dp, nullptr, &m_descPool), "vkCreateDescriptorPool")) return false;
  VkDescriptorSetLayout layouts[2] = { m_setLayout, m_setLayout };
  VkDescriptorSetAllocateInfo da{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, m_descPool, 2, layouts };
  if (!check(vkAllocateDescriptorSets(m_dev, &da, m_sets), "vkAllocateDescriptorSets")) return false;

  auto pipeline = [&](const uint32_t* code, size_t size, int32_t constant, VkPipeline& out) {
    VkShaderModuleCreateInfo mi{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, size, code };
    VkShaderModule module;
    if (!check(vkCreateShaderModule(m_dev, &mi, nullptr, &module), "vkCreateShaderModule")) return false;
    VkSpecializationMapEntry entry{ 0, 0, 4 }; VkSpecializationInfo spec{ 1, &entry, 4, &constant };
    VkComputePipelineCreateInfo pi{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    pi.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main", constant >= 0 ? &spec : nullptr };
    pi.layout = m_layout;
    bool ok = check(vkCreateComputePipelines(m_dev, VK_NULL_HANDLE, 1, &pi, nullptr, &out), "vkCreateComputePipelines");
    vkDestroyShaderModule(m_dev, module, nullptr);
    return ok;
  };
  bool ok = pipeline(kTraceSpv, sizeof(kTraceSpv), -1, m_trace) && pipeline(kTemporalSpv, sizeof(kTemporalSpv), -1, m_temporal)
         && pipeline(kComposeSpv, sizeof(kComposeSpv), 0, m_compose[0]) && pipeline(kComposeSpv, sizeof(kComposeSpv), 1, m_compose[1]);
  for (uint32_t i = 0; ok && i < m_atrous.size(); ++i) ok = pipeline(kAtrousSpv, sizeof(kAtrousSpv), int32_t(i), m_atrous[i]);
  return ok;
}

void Renderer::shutdown() {
  if (m_dev) {
    finishFrame();
    vkDeviceWaitIdle(m_dev);
    for (Upload& u : m_uploads) destroyBuffer(u.staging);
    m_uploads.clear();
    for (Image* i : { &m_light, &m_albedo, &m_base, &m_normal[0], &m_normal[1], &m_motion, &m_history[0], &m_history[1], &m_ping, &m_pong }) destroyImage(*i);
    if (m_tlas) m_destroyAS(m_dev, m_tlas, nullptr);
    for (Buffer* b : { &m_output[0], &m_output[1], &m_frameBuf, &m_surfaceBuf, &m_materialBuf, &m_lightBuf, &m_instanceBuf, &m_scratch, &m_tlasBuf }) destroyBuffer(*b);
    for (VkPipeline p : { m_trace, m_temporal, m_compose[0], m_compose[1] }) if (p) vkDestroyPipeline(m_dev, p, nullptr);
    for (VkPipeline p : m_atrous) if (p) vkDestroyPipeline(m_dev, p, nullptr);
    if (m_descPool) vkDestroyDescriptorPool(m_dev, m_descPool, nullptr);
    if (m_layout) vkDestroyPipelineLayout(m_dev, m_layout, nullptr);
    if (m_setLayout) vkDestroyDescriptorSetLayout(m_dev, m_setLayout, nullptr);
    for (VkSampler s : m_samplers) if (s) vkDestroySampler(m_dev, s, nullptr);
    if (m_queries) vkDestroyQueryPool(m_dev, m_queries, nullptr);
    if (m_fence) vkDestroyFence(m_dev, m_fence, nullptr);
    if (m_cmdPool) vkDestroyCommandPool(m_dev, m_cmdPool, nullptr);
    for (Pool& p : m_pools) for (Block& b : p.blocks) if (b.memory) vkFreeMemory(m_dev, b.memory, nullptr);
    vkDestroyDevice(m_dev, nullptr);
  }
  if (m_instance) vkDestroyInstance(m_instance, nullptr);
  *this = Renderer();
}

// ---------------------------------------------------------------- resources

Mesh* Renderer::createMesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices, std::vector<SurfaceRange> surfaces) {
  auto* mesh = new Mesh;
  mesh->indexOffset = vertices.size() * sizeof(Vertex);
  VkBufferUsageFlags usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  if (!createBuffer(mesh->indexOffset + indices.size() * 4, usage, MemKind::Upload, mesh->geometry, 16)) { delete mesh; return nullptr; }
  std::memcpy(mesh->geometry.map, vertices.data(), mesh->indexOffset);
  std::memcpy(static_cast<char*>(mesh->geometry.map) + mesh->indexOffset, indices.data(), indices.size() * 4);
  mesh->surfaces = std::move(surfaces); mesh->triangles = uint32_t(indices.size() / 3);
  m_unbuilt.push_back(mesh);
  return mesh;
}

void Renderer::destroyMesh(Mesh* mesh) {
  m_unbuilt.erase(std::remove(m_unbuilt.begin(), m_unbuilt.end(), mesh), m_unbuilt.end());
  m_building.erase(std::remove(m_building.begin(), m_building.end(), mesh), m_building.end());
  auto kill = [this, mesh] { if (mesh->blas) m_destroyAS(m_dev, mesh->blas, nullptr); destroyBuffer(mesh->asBuffer); destroyBuffer(mesh->geometry); delete mesh; };
  if (m_inFlight) later(kill); else kill();
}

bool Renderer::formatSupported(VkFormat format) const {
  VkFormatProperties p; vkGetPhysicalDeviceFormatProperties(m_phys, format, &p);
  return (p.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) && (p.optimalTilingFeatures & VK_FORMAT_FEATURE_TRANSFER_DST_BIT);
}

static void blockSize(VkFormat f, uint32_t& w, uint32_t& h, uint32_t& bytes) {
  static const uint8_t astc[14][2] = { {4,4},{5,4},{5,5},{6,5},{6,6},{8,5},{8,6},{8,8},{10,5},{10,6},{10,8},{10,10},{12,10},{12,12} };
  w = h = 1; bytes = 4;
  if (f >= VK_FORMAT_ASTC_4x4_UNORM_BLOCK && f <= VK_FORMAT_ASTC_12x12_SRGB_BLOCK) { uint32_t i = (f - VK_FORMAT_ASTC_4x4_UNORM_BLOCK) / 2; w = astc[i][0]; h = astc[i][1]; bytes = 16; }
  else if (f >= VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK && f <= VK_FORMAT_EAC_R11G11_SNORM_BLOCK) {
    w = h = 4; bytes = (f <= VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK || f == VK_FORMAT_EAC_R11_UNORM_BLOCK || f == VK_FORMAT_EAC_R11_SNORM_BLOCK) ? 8 : 16;
  } else if (f >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && f <= VK_FORMAT_BC7_SRGB_BLOCK) {
    w = h = 4; bytes = (f <= VK_FORMAT_BC1_RGBA_SRGB_BLOCK || f == VK_FORMAT_BC4_UNORM_BLOCK || f == VK_FORMAT_BC4_SNORM_BLOCK) ? 8 : 16;
  } else if (f == VK_FORMAT_R8_UNORM) bytes = 1;
  else if (f == VK_FORMAT_R8G8_UNORM) bytes = 2;
  else if (f == VK_FORMAT_R16G16B16A16_SFLOAT) bytes = 8;
}

Texture* Renderer::createTexture(uint32_t w, uint32_t h, uint32_t mips, VkFormat format, const void* data, size_t size) {
  if (!formatSupported(format)) return nullptr;
  if (m_freeSlots.empty()) { logf("texture limit of %u reached", m_maxTextures); return nullptr; }
  uint32_t bw, bh, bytes; blockSize(format, bw, bh, bytes);
  Upload up{}; VkDeviceSize offset = 0;
  for (uint32_t m = 0; m < mips; ++m) {
    uint32_t mw = std::max(1u, w >> m), mh = std::max(1u, h >> m);
    VkBufferImageCopy r{}; r.bufferOffset = offset; r.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1 }; r.imageExtent = { mw, mh, 1 };
    up.regions.push_back(r);
    offset += VkDeviceSize((mw + bw - 1) / bw) * ((mh + bh - 1) / bh) * bytes;
  }
  if (offset > size) return nullptr;
  auto* t = new Texture; t->format = format; t->width = w; t->height = h; t->mips = mips;
  VkFormatProperties p; vkGetPhysicalDeviceFormatProperties(m_phys, format, &p);
  VkFormatFeatureFlags blit = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
  up.generate = mips == 1 && bw == 1 && (p.optimalTilingFeatures & blit) == blit;
  if (up.generate) t->mips = uint32_t(std::floor(std::log2(float(std::max(w, h))))) + 1;
  VkImageUsageFlags usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | (up.generate ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0);
  if (!createImage(w, h, t->mips, format, usage, t->image)) { delete t; return nullptr; }
  if (!createBuffer(offset, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemKind::Upload, up.staging, 16)) { destroyImage(t->image); delete t; return nullptr; }
  std::memcpy(up.staging.map, data, size_t(offset));
  t->slot = m_freeSlots.back(); m_freeSlots.pop_back();
  up.texture = t; m_uploads.push_back(std::move(up));
  return t;
}

void Renderer::destroyTexture(Texture* t) {
  for (size_t i = 0; i < m_uploads.size(); ++i) if (m_uploads[i].texture == t) { destroyBuffer(m_uploads[i].staging); m_uploads.erase(m_uploads.begin() + i); break; }
  auto kill = [this, t] { m_freeSlots.push_back(t->slot); destroyImage(t->image); delete t; };
  if (m_inFlight) later(kill); else kill();
}

// ---------------------------------------------------------------- frame

void Renderer::finishFrame() {
  if (m_inFlight) {
    // The first frames can include work that the driver put off, such as compiling shaders. A software driver is slow at everything.
    const uint64_t seconds = m_props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? 600 : m_next < 8 ? 30 : 6;
    VkResult r = vkWaitForFences(m_dev, 1, &m_fence, VK_TRUE, seconds * 1000000000ull);
    if (r == VK_TIMEOUT) { logf("the GPU did not finish a frame in %u s", unsigned(seconds)); m_lost = true; vkDeviceWaitIdle(m_dev); }
    else if (!check(r, "vkWaitForFences")) m_lost = true;
    m_inFlight = false; m_done = m_pending;
    uint64_t ticks[2];
    if (m_queries && vkGetQueryPoolResults(m_dev, m_queries, 0, 2, sizeof(ticks), ticks, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
      m_gpuMs = float(double(ticks[1] - ticks[0]) * m_props.limits.timestampPeriod * 1e-6);
  }
  std::vector<std::function<void()>> trash; trash.swap(m_trash);
  for (auto& fn : trash) fn();
}

void Renderer::barrier(VkPipelineStageFlags src, VkAccessFlags srcAccess, VkPipelineStageFlags dst, VkAccessFlags dstAccess) {
  VkMemoryBarrier b{ VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, srcAccess, dstAccess };
  vkCmdPipelineBarrier(m_cmd, src, dst, 0, 1, &b, 0, nullptr, 0, nullptr);
}

static void imageBarrier(VkCommandBuffer cmd, VkImage image, uint32_t mip, uint32_t count, VkImageLayout from, VkImageLayout to,
                         VkPipelineStageFlags src, VkAccessFlags srcAccess, VkPipelineStageFlags dst, VkAccessFlags dstAccess) {
  VkImageMemoryBarrier b{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, srcAccess, dstAccess, from, to, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image, { VK_IMAGE_ASPECT_COLOR_BIT, mip, count, 0, 1 } };
  vkCmdPipelineBarrier(cmd, src, dst, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void Renderer::recordUploads() {
  const auto T = VK_PIPELINE_STAGE_TRANSFER_BIT; const auto C = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  for (Upload& u : m_uploads) {
    Texture* t = u.texture; VkImage img = t->image.handle;
    imageBarrier(m_cmd, img, 0, t->mips, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, T, VK_ACCESS_TRANSFER_WRITE_BIT);
    vkCmdCopyBufferToImage(m_cmd, u.staging.handle, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, uint32_t(u.regions.size()), u.regions.data());
    if (u.generate) {
      for (uint32_t m = 1; m < t->mips; ++m) {
        imageBarrier(m_cmd, img, m - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, T, VK_ACCESS_TRANSFER_WRITE_BIT, T, VK_ACCESS_TRANSFER_READ_BIT);
        auto extent = [&](uint32_t level) { return VkOffset3D{ int32_t(std::max(1u, t->width >> level)), int32_t(std::max(1u, t->height >> level)), 1 }; };
        VkImageBlit r{ { VK_IMAGE_ASPECT_COLOR_BIT, m - 1, 0, 1 }, { {}, extent(m - 1) }, { VK_IMAGE_ASPECT_COLOR_BIT, m, 0, 1 }, { {}, extent(m) } };
        vkCmdBlitImage(m_cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r, VK_FILTER_LINEAR);
      }
      if (t->mips > 1) imageBarrier(m_cmd, img, 0, t->mips - 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, T, VK_ACCESS_TRANSFER_READ_BIT, C, VK_ACCESS_SHADER_READ_BIT);
      imageBarrier(m_cmd, img, t->mips - 1, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, T, VK_ACCESS_TRANSFER_WRITE_BIT, C, VK_ACCESS_SHADER_READ_BIT);
    } else {
      imageBarrier(m_cmd, img, 0, t->mips, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, T, VK_ACCESS_TRANSFER_WRITE_BIT, C, VK_ACCESS_SHADER_READ_BIT);
    }
    VkDescriptorImageInfo ii{ VK_NULL_HANDLE, t->image.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet w[2];
    for (int s = 0; s < 2; ++s) w[s] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_sets[s], 17, t->slot, 1, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, &ii, nullptr, nullptr };
    vkUpdateDescriptorSets(m_dev, 2, w, 0, nullptr);
    Buffer staging = u.staging; later([this, staging]() mutable { destroyBuffer(staging); });
  }
  m_uploads.clear();
}

void Renderer::buildMeshes(uint32_t budget) {
  uint32_t used = 0; size_t n = 0;
  while (n < m_unbuilt.size() && (n == 0 || used + m_unbuilt[n]->triangles <= budget)) used += m_unbuilt[n++]->triangles;
  std::vector<Mesh*> batch(m_unbuilt.begin(), m_unbuilt.begin() + n);
  m_unbuilt.erase(m_unbuilt.begin(), m_unbuilt.begin() + n);
  for (Mesh* mesh : batch) {
    std::vector<VkAccelerationStructureGeometryKHR> geo; std::vector<uint32_t> counts;
    for (const SurfaceRange& s : mesh->surfaces) { geo.push_back({ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR, nullptr, VK_GEOMETRY_TYPE_TRIANGLES_KHR, {}, 0 }); counts.push_back(s.indexCount / 3);
      auto& t = geo.back().geometry.triangles; t = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR }; t.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT; t.vertexStride = sizeof(Vertex); t.maxVertex = s.vertexCount - 1; t.indexType = VK_INDEX_TYPE_UINT32; }
    VkAccelerationStructureBuildGeometryInfoKHR bi{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
    bi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR; bi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR; bi.geometryCount = uint32_t(geo.size()); bi.pGeometries = geo.data();
    VkAccelerationStructureBuildSizesInfoKHR sz{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    m_asSizes(m_dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, counts.data(), &sz);
    if (!createBuffer(sz.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, MemKind::Gpu, mesh->asBuffer)) continue;
    VkAccelerationStructureCreateInfoKHR ci{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR, nullptr, 0, mesh->asBuffer.handle, 0, sz.accelerationStructureSize, VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, 0 };
    if (!check(m_createAS(m_dev, &ci, nullptr, &mesh->blas), "vkCreateAccelerationStructureKHR")) { destroyBuffer(mesh->asBuffer); continue; }
    VkAccelerationStructureDeviceAddressInfoKHR ai{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR, nullptr, mesh->blas };
    mesh->blasAddress = m_asAddress(m_dev, &ai);
    m_building.push_back(mesh);
  }
}

bool Renderer::recordBlasBuilds() {
  if (m_building.empty()) return true;
  size_t n = m_building.size();
  std::vector<std::vector<VkAccelerationStructureGeometryKHR>> geos(n); std::vector<std::vector<VkAccelerationStructureBuildRangeInfoKHR>> ranges(n);
  std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos(n); std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> rangePtrs(n); std::vector<VkDeviceSize> scratch(n);
  VkDeviceSize total = 0;
  for (size_t i = 0; i < n; ++i) {
    Mesh* m = m_building[i]; std::vector<uint32_t> counts;
    for (const SurfaceRange& s : m->surfaces) {
      VkAccelerationStructureGeometryKHR g{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR }; g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR; g.flags = VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
      auto& t = g.geometry.triangles; t = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR };
      t.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT; t.vertexData.deviceAddress = m->geometry.address + s.firstVertex * sizeof(Vertex); t.vertexStride = sizeof(Vertex); t.maxVertex = s.vertexCount - 1;
      t.indexType = VK_INDEX_TYPE_UINT32; t.indexData.deviceAddress = m->geometry.address + m->indexOffset + s.firstIndex * 4ull;
      geos[i].push_back(g); counts.push_back(s.indexCount / 3); ranges[i].push_back({ s.indexCount / 3, 0, 0, 0 });
    }
    auto& bi = infos[i]; bi = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
    bi.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR; bi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR; bi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bi.dstAccelerationStructure = m->blas; bi.geometryCount = uint32_t(geos[i].size()); bi.pGeometries = geos[i].data(); rangePtrs[i] = ranges[i].data();
    VkAccelerationStructureBuildSizesInfoKHR sz{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
    m_asSizes(m_dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, counts.data(), &sz);
    scratch[i] = total; total += alignUp(sz.buildScratchSize, m_scratchAlign);
  }
  if (!reserve(m_scratch, total, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, MemKind::Gpu, m_scratchAlign)) return false;
  for (size_t i = 0; i < n; ++i) infos[i].scratchData.deviceAddress = m_scratch.address + scratch[i];
  m_buildAS(m_cmd, uint32_t(n), infos.data(), rangePtrs.data());
  m_building.clear();
  barrier(VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
          VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
  return true;
}

bool Renderer::recordTlas(const FrameInput& in) {
  std::vector<VkAccelerationStructureInstanceKHR> list; list.reserve(in.instances.size());
  for (const InstanceInput& i : in.instances) {
    VkAccelerationStructureInstanceKHR a{};
    std::memcpy(&a.transform, i.transform, sizeof(a.transform));
    a.instanceCustomIndex = i.firstSurface; a.mask = i.mask; a.accelerationStructureReference = i.mesh->blasAddress;
    const auto& m = i.transform;
    float det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    // Front means cross(e1, e2) points at the viewer in world space: clockwise in Remix's left-handed worlds, counter-clockwise in GL's
    // right-handed ones. Vulkan judges in object space, so a mirroring transform flips it.
    VkGeometryInstanceFlagsKHR f = det < 0 ? VK_GEOMETRY_INSTANCE_TRIANGLE_FRONT_COUNTERCLOCKWISE_BIT_KHR : 0;
    if (i.doubleSided) f |= VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    a.flags = f | (i.opaque ? VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR : VK_GEOMETRY_INSTANCE_FORCE_NO_OPAQUE_BIT_KHR);
    list.push_back(a);
  }
  uint32_t count = uint32_t(list.size());
  if (!reserve(m_instanceBuf, std::max<size_t>(count, 1) * sizeof(list[0]), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, MemKind::Upload, 16)) return false;
  if (count) std::memcpy(m_instanceBuf.map, list.data(), count * sizeof(list[0]));
  VkAccelerationStructureGeometryKHR g{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR }; g.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
  g.geometry.instances = { VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR }; g.geometry.instances.data.deviceAddress = m_instanceBuf.address;
  VkAccelerationStructureBuildGeometryInfoKHR bi{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR };
  bi.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR; bi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR; bi.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR; bi.geometryCount = 1; bi.pGeometries = &g;
  VkAccelerationStructureBuildSizesInfoKHR sz{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR };
  m_asSizes(m_dev, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, &count, &sz);
  if (!m_tlas || m_tlasSize < sz.accelerationStructureSize) {
    if (m_tlas) m_destroyAS(m_dev, m_tlas, nullptr);
    m_tlas = VK_NULL_HANDLE; m_tlasSize = sz.accelerationStructureSize * 3 / 2;
    if (!reserve(m_tlasBuf, m_tlasSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, MemKind::Gpu)) return false;
    VkAccelerationStructureCreateInfoKHR ci{ VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR, nullptr, 0, m_tlasBuf.handle, 0, m_tlasSize, VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, 0 };
    if (!check(m_createAS(m_dev, &ci, nullptr, &m_tlas), "vkCreateAccelerationStructureKHR")) return false;
  }
  // The BLAS builds of this command buffer may still use m_scratch, so growing it here has to keep the old one alive.
  if (m_scratch.size < sz.buildScratchSize) {
    Buffer old = m_scratch; m_scratch = {}; later([this, old]() mutable { destroyBuffer(old); });
    if (!reserve(m_scratch, sz.buildScratchSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, MemKind::Gpu, m_scratchAlign)) return false;
  }
  bi.dstAccelerationStructure = m_tlas; bi.scratchData.deviceAddress = m_scratch.address;
  VkAccelerationStructureBuildRangeInfoKHR range{ count, 0, 0, 0 }; const VkAccelerationStructureBuildRangeInfoKHR* pr = &range;
  m_buildAS(m_cmd, 1, &bi, &pr);
  barrier(VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR);
  return true;
}

bool Renderer::resize(uint32_t w, uint32_t h) {
  if (w == m_width && h == m_height) return true;
  Image* all[] = { &m_light, &m_albedo, &m_base, &m_normal[0], &m_normal[1], &m_motion, &m_history[0], &m_history[1], &m_ping, &m_pong };
  for (Image* i : all) destroyImage(*i);
  m_width = m_height = 0;
  for (Image* i : all) if (!createImage(w, h, 1, i == &m_albedo ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_STORAGE_BIT, *i)) return false;
  for (Buffer& b : m_output) { destroyBuffer(b); if (!createBuffer(VkDeviceSize(w) * h * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, MemKind::Readback, b)) return false; }
  m_done = {};
  m_width = w; m_height = h; m_imagesNew = true; m_resetHistory = true;
  return true;
}

void Renderer::writeFrameDescriptors() {
  const uint32_t s = uint32_t(m_next & 1);
  VkDescriptorBufferInfo buf[6] = { { m_frameBuf.handle, 0, VK_WHOLE_SIZE }, {}, { m_surfaceBuf.handle, 0, VK_WHOLE_SIZE }, { m_materialBuf.handle, 0, VK_WHOLE_SIZE }, { m_lightBuf.handle, 0, VK_WHOLE_SIZE }, { m_output[s].handle, 0, VK_WHOLE_SIZE } };
  const Image* img[kStorageImages] = { &m_light, &m_albedo, &m_base, &m_normal[s], &m_normal[s ^ 1], &m_motion, &m_history[s ^ 1], &m_history[s], &m_ping, &m_pong };
  VkDescriptorImageInfo ii[kStorageImages];
  VkWriteDescriptorSetAccelerationStructureKHR as{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR, nullptr, 1, &m_tlas };
  std::vector<VkWriteDescriptorSet> w;
  for (uint32_t b = 0; b < 6; ++b)
    w.push_back({ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, b == 1 ? &as : nullptr, m_sets[s], b, 0, 1, b == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : b == 1 ? VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, b == 1 ? nullptr : &buf[b], nullptr });
  for (uint32_t i = 0; i < kStorageImages; ++i) {
    ii[i] = { VK_NULL_HANDLE, img[i]->view, VK_IMAGE_LAYOUT_GENERAL };
    w.push_back({ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, m_sets[s], 6 + i, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &ii[i], nullptr, nullptr });
  }
  vkUpdateDescriptorSets(m_dev, uint32_t(w.size()), w.data(), 0, nullptr);
}

bool Renderer::render(FrameInput& in) {
  if (m_lost || !resize(in.width, in.height)) return false;
  if (m_resetHistory) in.frame.counts[3] |= kFlagReset;
  in.frame.size[0] = in.width; in.frame.size[1] = in.height; in.frame.counts[2] = uint32_t(m_next);
  auto fill = [&](Buffer& b, const void* data, size_t bytes, VkBufferUsageFlags usage) {
    if (!reserve(b, std::max<size_t>(bytes, 128), usage, MemKind::Upload)) return false;
    if (bytes) std::memcpy(b.map, data, bytes);
    return true;
  };
  if (!fill(m_frameBuf, &in.frame, sizeof(in.frame), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) ||
      !fill(m_surfaceBuf, in.surfaces.data(), in.surfaces.size() * sizeof(GpuSurface), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
      !fill(m_materialBuf, in.materials.data(), in.materials.size() * sizeof(GpuMaterial), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) ||
      !fill(m_lightBuf, in.lights.data(), in.lights.size() * sizeof(GpuLight), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) return false;

  VkCommandBufferBeginInfo bi{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
  if (!check(vkBeginCommandBuffer(m_cmd, &bi), "vkBeginCommandBuffer")) return false;
  if (m_queries) { vkCmdResetQueryPool(m_cmd, m_queries, 0, 2); vkCmdWriteTimestamp(m_cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, m_queries, 0); }
  const auto C = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  if (m_imagesNew) {
    for (Image* i : { &m_light, &m_albedo, &m_base, &m_normal[0], &m_normal[1], &m_motion, &m_history[0], &m_history[1], &m_ping, &m_pong })
      imageBarrier(m_cmd, i->handle, 0, 1, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, C, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
    m_imagesNew = false;
  }
  recordUploads();
  if (!recordBlasBuilds() || !recordTlas(in)) { vkEndCommandBuffer(m_cmd); return false; }
  writeFrameDescriptors();

  vkCmdBindDescriptorSets(m_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 1, &m_sets[m_next & 1], 0, nullptr);
  auto dispatch = [&](VkPipeline p) {
    vkCmdBindPipeline(m_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, p);
    vkCmdDispatch(m_cmd, (in.width + 7) / 8, (in.height + 7) / 8, 1);
    barrier(C, VK_ACCESS_SHADER_WRITE_BIT, C, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
  };
  dispatch(m_trace); dispatch(m_temporal);
  uint32_t passes = std::min<uint32_t>(in.denoisePasses, uint32_t(m_atrous.size()));
  for (uint32_t i = 0; i < passes; ++i) dispatch(m_atrous[i]);
  dispatch(m_compose[passes & 1]);
  barrier(C, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
  if (m_queries) vkCmdWriteTimestamp(m_cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, m_queries, 1);
  if (!check(vkEndCommandBuffer(m_cmd), "vkEndCommandBuffer")) return false;
  vkResetFences(m_dev, 1, &m_fence);
  VkSubmitInfo si{ VK_STRUCTURE_TYPE_SUBMIT_INFO }; si.commandBufferCount = 1; si.pCommandBuffers = &m_cmd;
  if (!check(vkQueueSubmit(m_queue, 1, &si, m_fence), "vkQueueSubmit")) { m_lost = true; return false; }
  m_inFlight = true; m_pending = { m_next++, in.width, in.height }; m_resetHistory = false;
  if (in.sync) finishFrame();
  return !m_lost;
}

} // namespace rpm
