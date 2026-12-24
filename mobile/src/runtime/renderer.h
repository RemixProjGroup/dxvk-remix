// Vulkan ray query path tracer behind the Remix API. One frame in flight; every method runs under the API lock.
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>
#include <vulkan/vulkan.h>

namespace rpm {

enum class MemKind { Gpu, Upload, Readback };

struct Allocation { VkDeviceMemory memory = VK_NULL_HANDLE; VkDeviceSize offset = 0, size = 0; void* map = nullptr; uint32_t pool = 0, block = 0; };
struct Buffer { VkBuffer handle = VK_NULL_HANDLE; VkDeviceAddress address = 0; void* map = nullptr; VkDeviceSize size = 0; Allocation mem; };
struct Image { VkImage handle = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; Allocation mem; };

struct Vertex { float pos[3]; uint32_t normal; float uv[2]; uint32_t color; uint32_t pad; };
static_assert(sizeof(Vertex) == 32, "matches VertexRef in pathtrace.comp");

struct SurfaceRange { uint32_t firstVertex, vertexCount, firstIndex, indexCount; };

struct Mesh {
  Buffer geometry;                       // vertices, then indices
  VkDeviceSize indexOffset = 0;
  std::vector<SurfaceRange> surfaces;
  Buffer asBuffer;
  VkAccelerationStructureKHR blas = VK_NULL_HANDLE;
  VkDeviceAddress blasAddress = 0;
  uint32_t triangles = 0;
};

struct Texture {
  Image image;
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0, mips = 1, slot = 0;
  bool linear = false;                   // the format decodes sRGB, or the data is linear
};

struct GpuSurface  { uint32_t vertices[2], indices[2], material, flags, pad[2]; float prev[3][4]; };
struct GpuMaterial { float albedo[4], tint[4], emissive[4]; float roughness, metallic, alphaRef, vertexColor; uint32_t texAlbedo, texEmissive, texRoughness, texMetallic, flags, pad[3]; float uvRow0[4], uvRow1[4]; };
struct GpuLight    { float posRadius[4], radianceType[4], dir[4], xAxis[4], yAxis[4], shapeDir[4]; };
struct GpuFrame {
  float camToWorld[16], prevViewProj[16], projXY[4], camera[4], skyZenith[4], skyHorizon[4], params[4];
  uint32_t size[4], counts[4];
  float worldUp[4];
};
static_assert(sizeof(GpuSurface) == 80 && sizeof(GpuMaterial) == 128 && sizeof(GpuLight) == 96, "std430 layouts");

enum : uint32_t { kNoTexture = 0xffffffffu, kAlphaOpaque = 0, kAlphaTest = 1, kAlphaBlend = 2, kAlphaAdditive = 3,
                  kMatClampU = 4, kMatClampV = 8, kMatAlbedoLinear = 16, kMatNearest = 32,
                  kMaskWorld = 1, kMaskSky = 2, kMaskAdditive = 4, kFlagHasSky = 1, kFlagHasAdditive = 2, kFlagReset = 4 };

struct InstanceInput {
  Mesh* mesh; uint32_t firstSurface; float transform[3][4]; uint32_t mask; bool opaque, doubleSided;
};
struct FrameInput {
  GpuFrame frame;                        // size and counts are completed by render()
  std::vector<GpuSurface> surfaces; std::vector<GpuMaterial> materials; std::vector<GpuLight> lights; std::vector<InstanceInput> instances;
  uint32_t width, height, denoisePasses;
  bool sync;
};

struct DeviceInfo { bool supported = false; std::string name, missing; uint32_t apiVersion = 0, vendorId = 0, deviceId = 0, maxTextures = 0; };

class Renderer {
public:
  static DeviceInfo probe();
  bool init(std::string& error);
  void shutdown();
  bool lost() const { return m_lost; }

  Mesh* createMesh(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices, std::vector<SurfaceRange> surfaces);
  void destroyMesh(Mesh* mesh);
  // Data holds all mips, tightly packed. With one mip of an uncompressed format, the chain is generated.
  Texture* createTexture(uint32_t w, uint32_t h, uint32_t mips, VkFormat format, const void* data, size_t size);
  void destroyTexture(Texture* texture);
  bool formatSupported(VkFormat format) const;

  void waitIdle() { finishFrame(); }
  void buildMeshes(uint32_t triangleBudget);           // starts the frame: picks the meshes to build this time
  bool render(FrameInput& input);

  const void* framePixels() const { return m_done.index ? m_output[m_done.index & 1].map : nullptr; }
  uint32_t frameWidth() const { return m_done.width; }
  uint32_t frameHeight() const { return m_done.height; }
  uint64_t frameIndex() const { return m_done.index; }
  float gpuMs() const { return m_gpuMs; }
  uint64_t memoryBytes() const { return m_memoryBytes; }
  uint32_t pendingBuilds() const { return uint32_t(m_unbuilt.size()); }
  uint32_t maxTextures() const { return m_maxTextures; }

private:
  struct Range { VkDeviceSize offset, size; };
  struct Block { VkDeviceMemory memory; VkDeviceSize size; void* map; std::vector<Range> free; };
  struct Pool { uint32_t type; bool image; std::vector<Block> blocks; };
  struct Upload { Texture* texture; Buffer staging; std::vector<VkBufferImageCopy> regions; bool generate; };
  struct FrameId { uint64_t index = 0; uint32_t width = 0, height = 0; };

  bool check(VkResult r, const char* what);
  bool allocate(const VkMemoryRequirements& req, MemKind kind, bool image, Allocation& out);
  void release(Allocation& a);
  bool createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, MemKind kind, Buffer& out, VkDeviceSize alignment = 0);
  void destroyBuffer(Buffer& b);
  bool createImage(uint32_t w, uint32_t h, uint32_t mips, VkFormat format, VkImageUsageFlags usage, Image& out);
  void destroyImage(Image& i);
  bool reserve(Buffer& b, VkDeviceSize size, VkBufferUsageFlags usage, MemKind kind, VkDeviceSize alignment = 0);
  bool createPipelines();
  bool resize(uint32_t w, uint32_t h);
  void writeFrameDescriptors();
  void finishFrame();
  void later(std::function<void()> fn) { m_trash.push_back(std::move(fn)); }
  void recordUploads();
  bool recordBlasBuilds();
  bool recordTlas(const FrameInput& input);
  void barrier(VkPipelineStageFlags src, VkAccessFlags srcAccess, VkPipelineStageFlags dst, VkAccessFlags dstAccess);

  VkInstance m_instance = VK_NULL_HANDLE; VkPhysicalDevice m_phys = VK_NULL_HANDLE; VkDevice m_dev = VK_NULL_HANDLE;
  VkQueue m_queue = VK_NULL_HANDLE; uint32_t m_family = 0;
  VkPhysicalDeviceMemoryProperties m_memProps{}; VkPhysicalDeviceProperties m_props{};
  VkDeviceSize m_scratchAlign = 256; uint32_t m_maxTextures = 0;
  std::vector<Pool> m_pools; uint64_t m_memoryBytes = 0;

  PFN_vkCreateAccelerationStructureKHR m_createAS = nullptr; PFN_vkDestroyAccelerationStructureKHR m_destroyAS = nullptr;
  PFN_vkGetAccelerationStructureBuildSizesKHR m_asSizes = nullptr; PFN_vkCmdBuildAccelerationStructuresKHR m_buildAS = nullptr;
  PFN_vkGetAccelerationStructureDeviceAddressKHR m_asAddress = nullptr;
  PFN_vkGetBufferDeviceAddress m_bufferAddress = nullptr; // not exported by libvulkan.so before Android 13

  VkCommandPool m_cmdPool = VK_NULL_HANDLE; VkCommandBuffer m_cmd = VK_NULL_HANDLE; VkFence m_fence = VK_NULL_HANDLE; VkQueryPool m_queries = VK_NULL_HANDLE;
  VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE; VkPipelineLayout m_layout = VK_NULL_HANDLE; VkDescriptorPool m_descPool = VK_NULL_HANDLE; VkDescriptorSet m_sets[2]{};
  VkSampler m_samplers[8]{};
  VkPipeline m_trace = VK_NULL_HANDLE, m_temporal = VK_NULL_HANDLE, m_compose[2]{}; std::array<VkPipeline, 5> m_atrous{};

  uint32_t m_width = 0, m_height = 0;
  Image m_light, m_albedo, m_base, m_normal[2], m_motion, m_history[2], m_ping, m_pong; bool m_imagesNew = false;
  Buffer m_output[2], m_frameBuf, m_surfaceBuf, m_materialBuf, m_lightBuf, m_instanceBuf, m_scratch, m_tlasBuf;
  VkAccelerationStructureKHR m_tlas = VK_NULL_HANDLE; VkDeviceSize m_tlasSize = 0;

  std::vector<Mesh*> m_unbuilt, m_building; std::vector<Upload> m_uploads; std::vector<uint32_t> m_freeSlots; std::vector<std::function<void()>> m_trash;
  FrameId m_done, m_pending; uint64_t m_next = 1; bool m_inFlight = false, m_lost = false, m_resetHistory = true; float m_gpuMs = 0; std::string m_error;
};

void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

} // namespace rpm
