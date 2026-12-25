"""Writes a libvulkan replacement for the emulator, whose own Vulkan has no ray queries. It calls Mesa's software driver from /data/local/tmp/lvp."""
import re, sys
names = sorted({n for f in sys.argv[2:] for n in re.findall(r'\b(vk[A-Z]\w+)\s*\(', open(f).read())} - {'vkCreateInstance'})
out = '''#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <android/log.h>
#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "RemixMobile", __VA_ARGS__)
static PFN_vkGetInstanceProcAddr gipa;
extern "C" {
'''
for n in names:
    out += f'__attribute__((visibility("hidden"))) void* p_{n}; __asm__(".text\\n.globl {n}\\n.hidden {n}\\n.type {n},@function\\n{n}:\\n jmpq *p_{n}(%rip)\\n");\n'
out += 'static struct { const char* name; void** p; } table[] = {' + ', '.join(f'{{"{n}", &p_{n}}}' for n in names) + '};\n'
out += '''}
static void resolve(VkInstance i) { for (auto& e : table) if (void* f = reinterpret_cast<void*>(gipa(i, e.name))) *e.p = f; else if (i) LOG("shim: no %s", e.name); }
__attribute__((constructor)) static void load() {
  void* lib = dlopen("/data/local/tmp/lvp/libvulkan_lvp.so", RTLD_NOW); if (!lib) { LOG("shim: %s", dlerror()); return; }
  auto negotiate = reinterpret_cast<VkResult (*)(uint32_t*)>(dlsym(lib, "vk_icdNegotiateLoaderICDInterfaceVersion")); uint32_t v = 5; if (negotiate) negotiate(&v);
  gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vk_icdGetInstanceProcAddr")); LOG("shim: Mesa's software driver, interface %u", v); resolve(nullptr);
}
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo* c, const VkAllocationCallbacks* a, VkInstance* i) {
  if (!gipa) return VK_ERROR_INITIALIZATION_FAILED;
  VkResult r = reinterpret_cast<PFN_vkCreateInstance>(gipa(nullptr, "vkCreateInstance"))(c, a, i); if (r == VK_SUCCESS) resolve(*i); return r;
}
'''
open(sys.argv[1], 'w').write(out)
