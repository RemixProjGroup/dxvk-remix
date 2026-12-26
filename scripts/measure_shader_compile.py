#!/usr/bin/env python3
"""Measures the cold driver compile time of every compute and ray tracing shader of a build, and compares two builds.

For each .spv in the shader output directory it creates the pipeline with an empty VkPipelineCache and the
driver's disk cache turned off, in a fresh process per run, and keeps the median of --runs runs. A run counts
the wall time or the processor time of the compile, whichever is shorter, so a busy PC skews it less. It also
records the SPIR-V size and instruction count after spirv-opt (the .spv) and before it (the build's
<name>.slangc.bin, when the build kept one). Vertex and fragment shaders are skipped: their pipelines
need render state, and the runtime compiles them per draw state anyway.

A ray tracing shader is compiled on its own: a ray generation shader as a pipeline, any other stage as a
pipeline library. The runtime links them into bigger pipelines, so the numbers are per module.

Usage:
  measure_shader_compile.py --base <build dir or .spv dir> --new <build dir or .spv dir> [options]
  measure_shader_compile.py --new <dir> [options]   (absolute budget only)

A build dir is one that holds src/dxvk/rtx_shaders. The exit code is 0 within the budgets, 1 on a budget
breach and 2 on a usage or driver error. See .agents/skills/shader-compile-time/SKILL.md.
"""

import argparse
import concurrent.futures
import ctypes
import fnmatch
import hashlib
import json
import os
import statistics
import struct
import subprocess
import sys
import tempfile
import time

# ---------------------------------------------------------------------------------------------------------------
# SPIR-V parsing
# ---------------------------------------------------------------------------------------------------------------

EXECUTION_MODELS = {
    5: 'comp', 5313: 'rgen', 5314: 'rint', 5315: 'rahit', 5316: 'rchit', 5317: 'rmiss', 5318: 'rcall',
}

DESCRIPTOR_SAMPLER = 0
DESCRIPTOR_COMBINED_IMAGE_SAMPLER = 1
DESCRIPTOR_SAMPLED_IMAGE = 2
DESCRIPTOR_STORAGE_IMAGE = 3
DESCRIPTOR_UNIFORM_TEXEL_BUFFER = 4
DESCRIPTOR_STORAGE_TEXEL_BUFFER = 5
DESCRIPTOR_UNIFORM_BUFFER = 6
DESCRIPTOR_STORAGE_BUFFER = 7
DESCRIPTOR_ACCELERATION_STRUCTURE = 1000150000

# The descriptor count given to a runtime-sized array (bindless tables). It is bound partially.
RUNTIME_ARRAY_COUNT = 1024


def readWords(path):
    data = open(path, 'rb').read()
    if len(data) < 20 or len(data) % 4:
        return None
    words = struct.unpack('<%dI' % (len(data) // 4), data)
    if words[0] != 0x07230203:
        return None
    return words


def codeSignature(path):
    """Hashes the opcodes and lengths of the instructions in the function bodies, without their operands.

    Two shaders with the same signature do the same work with other constants, offsets or names, as when a field
    is added to a constant buffer they share."""
    words = readWords(path)
    body = []
    inFunction = False
    i = 5
    while i < len(words):
        wc = words[i] >> 16
        if wc == 0:
            break
        inFunction = inFunction or (words[i] & 0xffff) == 54  # OpFunction
        if inFunction:
            body.append(words[i])
        i += wc
    return hashlib.sha256(struct.pack('<%dI' % len(body), *body)).hexdigest()


def spirvStats(path):
    """Returns the size in bytes and the instruction count of a SPIR-V file, or None when it is missing."""
    if not os.path.isfile(path):
        return None
    words = readWords(path)
    if words is None:
        return None
    count = 0
    i = 5
    while i < len(words):
        wc = words[i] >> 16
        if wc == 0:
            break
        count += 1
        i += wc
    return {'bytes': len(words) * 4, 'instructions': count}


def neededExtensions(words):
    """Returns the device extensions the shader's capabilities need, of those in EXTENSION_OF_CAPABILITY."""
    needed = set()
    i = 5
    while i < len(words) and words[i] & 0xffff == 17:  # OpCapability, always first in a module
        needed.add(EXTENSION_OF_CAPABILITY.get(words[i + 1]))
        i += words[i] >> 16
    return needed - {None}


def reflect(words):
    """Returns (stage, descriptor bindings {set: {binding: (type, count)}}, uses push constants)."""
    decorations = {}
    types = {}
    constants = {}
    variables = []
    stage = None
    i = 5
    while i < len(words):
        wc = words[i] >> 16
        op = words[i] & 0xffff
        ops = words[i + 1:i + wc]
        if wc == 0:
            break
        if op == 15 and stage is None:  # OpEntryPoint
            stage = EXECUTION_MODELS.get(ops[0])
        elif op == 71:  # OpDecorate
            decorations.setdefault(ops[0], {})[ops[1]] = list(ops[2:])
        elif op in (19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 32, 5341):
            types[ops[0]] = (op, list(ops[1:]))
        elif op == 43:  # OpConstant
            constants[ops[1]] = ops[2]
        elif op == 59:  # OpVariable
            variables.append((ops[1], ops[0], ops[2]))
        i += wc

    sets = {}
    push = False
    for variable, pointerType, storageClass in variables:
        if storageClass == 9:  # PushConstant
            push = True
            continue
        decoration = decorations.get(variable, {})
        if 34 not in decoration or 33 not in decoration:  # DescriptorSet, Binding
            continue
        pointee = types[pointerType][1][1]
        count = 1
        op, operands = types[pointee]
        if op == 28:  # OpTypeArray
            count = constants.get(operands[1], 1)
            op, operands = types[operands[0]]
        elif op == 29:  # OpTypeRuntimeArray
            count = RUNTIME_ARRAY_COUNT
            pointee = operands[0]
            op, operands = types[pointee]
        if op == 26:
            descriptorType = DESCRIPTOR_SAMPLER
        elif op == 27:
            descriptorType = DESCRIPTOR_COMBINED_IMAGE_SAMPLER
        elif op == 25:  # OpTypeImage: sampled type, dim, depth, arrayed, ms, sampled, format
            buffer = operands[1] == 5
            sampled = operands[5] == 1
            if buffer:
                descriptorType = DESCRIPTOR_UNIFORM_TEXEL_BUFFER if sampled else DESCRIPTOR_STORAGE_TEXEL_BUFFER
            else:
                descriptorType = DESCRIPTOR_SAMPLED_IMAGE if sampled else DESCRIPTOR_STORAGE_IMAGE
        elif op == 5341:
            descriptorType = DESCRIPTOR_ACCELERATION_STRUCTURE
        elif op == 30:
            pointeeDecorations = decorations.get(pointee, {})
            storage = storageClass == 12 or 3 in pointeeDecorations  # StorageBuffer class, or BufferBlock
            descriptorType = DESCRIPTOR_STORAGE_BUFFER if storage else DESCRIPTOR_UNIFORM_BUFFER
        else:
            raise ValueError('unknown descriptor type (opcode %d)' % op)
        sets.setdefault(decoration[34][0], {}).setdefault(decoration[33][0], (descriptorType, count))
    return stage, sets, push


# ---------------------------------------------------------------------------------------------------------------
# Vulkan through ctypes: one pipeline per process (the --probe mode)
# ---------------------------------------------------------------------------------------------------------------

VK_SUCCESS = 0
VK_API_VERSION_1_3 = (1 << 22) | (3 << 12)
VK_SHADER_STAGE_ALL = 0x7fffffff
VK_PIPELINE_CREATE_LIBRARY_BIT_KHR = 0x800
VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT = 0x4

STAGE_BITS = {
    'comp': 0x20, 'rgen': 0x100, 'rahit': 0x200, 'rchit': 0x400, 'rmiss': 0x800, 'rint': 0x1000, 'rcall': 0x2000,
}

# Device extensions enabled when the driver has them, with the sType of their feature struct (0: none).
OPTIONAL_EXTENSIONS = [
    ('VK_KHR_acceleration_structure', 1000150013),
    ('VK_KHR_ray_tracing_pipeline', 1000347000),
    ('VK_KHR_ray_query', 1000348013),
    ('VK_KHR_deferred_host_operations', 0),
    ('VK_KHR_pipeline_library', 0),
    ('VK_EXT_shader_atomic_float', 1000260000),
    ('VK_EXT_shader_atomic_float2', 1000273000),
    ('VK_NV_ray_tracing_invocation_reorder', 1000490000),
    ('VK_KHR_shader_clock', 1000181000),
    ('VK_EXT_shader_image_atomic_int64', 1000234000),
    ('VK_KHR_fragment_shader_barycentric', 1000203000),
    ('VK_EXT_opacity_micromap', 1000396005),
]

# SPIR-V capabilities that need a device extension, which a CPU driver may lack.
EXTENSION_OF_CAPABILITY = {5383: 'VK_NV_ray_tracing_invocation_reorder', 5381: 'VK_EXT_opacity_micromap'}

# The probe's exit code when the driver lacks an extension the shader needs.
EXIT_UNSUPPORTED = 3

Handle = ctypes.c_void_p
U32 = ctypes.c_uint32


class Struct(ctypes.Structure):
    pass


class ApplicationInfo(Struct):
    _fields_ = [('sType', U32), ('pNext', ctypes.c_void_p), ('pApplicationName', ctypes.c_char_p),
                ('applicationVersion', U32), ('pEngineName', ctypes.c_char_p), ('engineVersion', U32),
                ('apiVersion', U32)]


class InstanceCreateInfo(Struct):
    _fields_ = [('sType', U32), ('pNext', ctypes.c_void_p), ('flags', U32),
                ('pApplicationInfo', ctypes.POINTER(ApplicationInfo)), ('enabledLayerCount', U32),
                ('ppEnabledLayerNames', ctypes.c_void_p), ('enabledExtensionCount', U32),
                ('ppEnabledExtensionNames', ctypes.c_void_p)]


class DeviceQueueCreateInfo(Struct):
    _fields_ = [('sType', U32), ('pNext', ctypes.c_void_p), ('flags', U32), ('queueFamilyIndex', U32),
                ('queueCount', U32), ('pQueuePriorities', ctypes.POINTER(ctypes.c_float))]


class DeviceCreateInfo(Struct):
    _fields_ = [('sType', U32), ('pNext', ctypes.c_void_p), ('flags', U32), ('queueCreateInfoCount', U32),
                ('pQueueCreateInfos', ctypes.POINTER(DeviceQueueCreateInfo)), ('enabledLayerCount', U32),
                ('ppEnabledLayerNames', ctypes.c_void_p), ('enabledExtensionCount', U32),
                ('ppEnabledExtensionNames', ctypes.POINTER(ctypes.c_char_p)), ('pEnabledFeatures', ctypes.c_void_p)]


class ExtensionProperties(Struct):
    _fields_ = [('extensionName', ctypes.c_char * 256), ('specVersion', U32)]


class DescriptorSetLayoutBinding(Struct):
    _fields_ = [('binding', U32), ('descriptorType', U32), ('descriptorCount', U32), ('stageFlags', U32),
                ('pImmutableSamplers', ctypes.c_void_p)]


class DescriptorSetLayoutBindingFlagsCreateInfo(Struct):
    _fields_ = [('sType', U32), ('pNext', ctypes.c_void_p), ('bindingCount', U32),
                ('pBindingFlags', ctypes.POINTER(U32))]


class DescriptorSetLayoutCreateInfo(Struct):
    _fields_ = [('sType', U32), ('pNext', ctypes.c_void_p), ('flags', U32), ('bindingCount', U32),
                ('pBindings', ctypes.POINTER(DescriptorSetLayoutBinding))]


class PushConstantRange(Struct):
    _fields_ = [('stageFlags', U32), ('offset', U32), ('size', U32)]


class PipelineLayoutCreateInfo(Struct):
    _fields_ = [('sType', U32), ('pNext', ctypes.c_void_p), ('flags', U32), ('setLayoutCount', U32),
                ('pSetLayouts', ctypes.POINTER(Handle)), ('pushConstantRangeCount', U32),
                ('pPushConstantRanges', ctypes.POINTER(PushConstantRange))]


class ShaderModuleCreateInfo(Struct):
    _fields_ = [('sType', U32), ('pNext', ctypes.c_void_p), ('flags', U32), ('codeSize', ctypes.c_size_t),
                ('pCode', ctypes.c_void_p)]


class PipelineShaderStageCreateInfo(Struct):
    _fields_ = [('sType', U32), ('pNext', ctypes.c_void_p), ('flags', U32), ('stage', U32), ('module', Handle),
                ('pName', ctypes.c_char_p), ('pSpecializationInfo', ctypes.c_void_p)]


class ComputePipelineCreateInfo(Struct):
    _fields_ = [('sType', U32), ('pNext', ctypes.c_void_p), ('flags', U32), ('stage', PipelineShaderStageCreateInfo),
                ('layout', Handle), ('basePipelineHandle', Handle), ('basePipelineIndex', ctypes.c_int32)]


class RayTracingShaderGroupCreateInfo(Struct):
    _fields_ = [('sType', U32), ('pNext', ctypes.c_void_p), ('type', U32), ('generalShader', U32),
                ('closestHitShader', U32), ('anyHitShader', U32), ('intersectionShader', U32),
                ('pShaderGroupCaptureReplayHandle', ctypes.c_void_p)]


class RayTracingPipelineInterfaceCreateInfo(Struct):
    _fields_ = [('sType', U32), ('pNext', ctypes.c_void_p), ('maxPipelineRayPayloadSize', U32),
                ('maxPipelineRayHitAttributeSize', U32)]


class RayTracingPipelineCreateInfo(Struct):
    _fields_ = [('sType', U32), ('pNext', ctypes.c_void_p), ('flags', U32), ('stageCount', U32),
                ('pStages', ctypes.POINTER(PipelineShaderStageCreateInfo)), ('groupCount', U32),
                ('pGroups', ctypes.POINTER(RayTracingShaderGroupCreateInfo)), ('maxPipelineRayRecursionDepth', U32),
                ('pLibraryInfo', ctypes.c_void_p),
                ('pLibraryInterface', ctypes.POINTER(RayTracingPipelineInterfaceCreateInfo)),
                ('pDynamicState', ctypes.c_void_p), ('layout', Handle), ('basePipelineHandle', Handle),
                ('basePipelineIndex', ctypes.c_int32)]


def loadVulkan():
    if os.name == 'nt':
        return ctypes.WinDLL('vulkan-1.dll')
    for name in ('libvulkan.so.1', 'libvulkan.so', 'libvulkan.1.dylib'):
        try:
            return ctypes.CDLL(name)
        except OSError:
            pass
    raise OSError('the Vulkan loader was not found')


def check(result, what):
    if result != VK_SUCCESS:
        raise RuntimeError('%s failed: VkResult %d' % (what, result))


def rawStruct(sType, nextPointer, size=2048):
    """A zeroed buffer that starts like any Vulkan struct (sType, pNext), for structs only passed through."""
    buffer = ctypes.create_string_buffer(size)
    struct.pack_into('<I', buffer, 0, sType)
    pointerFormat, pointerOffset = ('<Q', 8) if ctypes.sizeof(ctypes.c_void_p) == 8 else ('<I', 4)
    struct.pack_into(pointerFormat, buffer, pointerOffset, nextPointer or 0)
    return buffer


def timed(create):
    """Returns the result of create() with its wall time and its processor time in seconds."""
    wall = time.perf_counter()
    processor = time.process_time()
    result = create()
    return result, time.perf_counter() - wall, time.process_time() - processor


def probe(spvPath, timeoutPayload):
    """Creates the pipeline once and prints a JSON line with the times in seconds and the device."""
    words = readWords(spvPath)
    stage, sets, push = reflect(words)
    vk = loadVulkan()
    vk.vkGetInstanceProcAddr.restype = ctypes.c_void_p

    app = ApplicationInfo(sType=0, pApplicationName=b'measure_shader_compile', apiVersion=VK_API_VERSION_1_3)
    instanceInfo = InstanceCreateInfo(sType=1, pApplicationInfo=ctypes.pointer(app))
    instance = Handle()
    check(vk.vkCreateInstance(ctypes.byref(instanceInfo), None, ctypes.byref(instance)), 'vkCreateInstance')

    count = U32()
    vk.vkEnumeratePhysicalDevices(instance, ctypes.byref(count), None)
    devices = (Handle * count.value)()
    vk.vkEnumeratePhysicalDevices(instance, ctypes.byref(count), devices)
    if not count.value:
        raise RuntimeError('no Vulkan device')
    selected = int(os.environ.get('MEASURE_SHADER_COMPILE_DEVICE', '0'))
    physical = Handle(devices[min(selected, count.value - 1)])

    properties = ctypes.create_string_buffer(4096)
    vk.vkGetPhysicalDeviceProperties(physical, properties)
    driverVersion, vendorId = struct.unpack_from('<II', properties, 4)
    deviceName = properties.raw[20:276].split(b'\0')[0].decode()
    # VkPhysicalDeviceLimits starts at offset 296 (8-byte aligned); maxPushConstantsSize is its 9th uint32.
    maxPushConstants = struct.unpack_from('<I', properties, 296 + 8 * 4)[0]

    extensionCount = U32()
    vk.vkEnumerateDeviceExtensionProperties(physical, None, ctypes.byref(extensionCount), None)
    extensionList = (ExtensionProperties * extensionCount.value)()
    vk.vkEnumerateDeviceExtensionProperties(physical, None, ctypes.byref(extensionCount), extensionList)
    available = {e.extensionName.decode() for e in extensionList}
    missing = neededExtensions(words) - available
    if missing:
        print(json.dumps({'unsupported': sorted(missing), 'device': deviceName, 'driverVersion': driverVersion}), flush=True)
        os._exit(EXIT_UNSUPPORTED)

    # Every feature the device has is enabled, as the runtime enables what its shaders use.
    enabled = []
    chainBuffers = []
    nextPointer = 0
    for name, sType in OPTIONAL_EXTENSIONS:
        if name not in available:
            continue
        enabled.append(name.encode())
        if sType:
            buffer = rawStruct(sType, nextPointer)
            chainBuffers.append(buffer)
            nextPointer = ctypes.addressof(buffer)
    for sType in (53, 51, 49):  # Vulkan 1.3, 1.2 and 1.1 features
        buffer = rawStruct(sType, nextPointer)
        chainBuffers.append(buffer)
        nextPointer = ctypes.addressof(buffer)
    features2 = rawStruct(1000059000, nextPointer)
    vk.vkGetPhysicalDeviceFeatures2(physical, features2)

    priority = ctypes.c_float(1.0)
    queueInfo = DeviceQueueCreateInfo(sType=2, queueFamilyIndex=0, queueCount=1, pQueuePriorities=ctypes.pointer(priority))
    extensionNames = (ctypes.c_char_p * max(1, len(enabled)))(*enabled)
    deviceInfo = DeviceCreateInfo(sType=3, pNext=ctypes.addressof(features2), queueCreateInfoCount=1,
                                  pQueueCreateInfos=ctypes.pointer(queueInfo), enabledExtensionCount=len(enabled),
                                  ppEnabledExtensionNames=extensionNames)
    device = Handle()
    check(vk.vkCreateDevice(physical, ctypes.byref(deviceInfo), None, ctypes.byref(device)), 'vkCreateDevice')

    def deviceFunction(name, restype=ctypes.c_int32):
        getter = vk.vkGetDeviceProcAddr
        getter.restype = ctypes.c_void_p
        address = getter(device, name.encode())
        if not address:
            raise RuntimeError('%s is not available' % name)
        return ctypes.CFUNCTYPE(restype, *([ctypes.c_void_p] * 8))(address)

    setLayouts = []
    maxSet = max(sets.keys()) + 1 if sets else 0
    keep = []
    for setIndex in range(maxSet):
        bindings = sorted(sets.get(setIndex, {}).items())
        layoutBindings = (DescriptorSetLayoutBinding * max(1, len(bindings)))()
        flags = (U32 * max(1, len(bindings)))()
        for k, (binding, (descriptorType, descriptorCount)) in enumerate(bindings):
            layoutBindings[k] = DescriptorSetLayoutBinding(binding, descriptorType, descriptorCount, VK_SHADER_STAGE_ALL, None)
            flags[k] = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT if descriptorCount > 1 else 0
        flagsInfo = DescriptorSetLayoutBindingFlagsCreateInfo(sType=1000161000, bindingCount=len(bindings), pBindingFlags=flags)
        layoutInfo = DescriptorSetLayoutCreateInfo(sType=32, pNext=ctypes.addressof(flagsInfo), bindingCount=len(bindings),
                                                   pBindings=layoutBindings)
        keep += [layoutBindings, flags, flagsInfo, layoutInfo]
        setLayout = Handle()
        check(vk.vkCreateDescriptorSetLayout(device, ctypes.byref(layoutInfo), None, ctypes.byref(setLayout)),
              'vkCreateDescriptorSetLayout')
        setLayouts.append(setLayout)

    setLayoutArray = (Handle * max(1, len(setLayouts)))(*[s.value for s in setLayouts])
    pushRange = PushConstantRange(VK_SHADER_STAGE_ALL, 0, min(256, maxPushConstants))
    layoutInfo = PipelineLayoutCreateInfo(sType=30, setLayoutCount=len(setLayouts), pSetLayouts=setLayoutArray,
                                          pushConstantRangeCount=1 if push else 0, pPushConstantRanges=ctypes.pointer(pushRange))
    pipelineLayout = Handle()
    check(vk.vkCreatePipelineLayout(device, ctypes.byref(layoutInfo), None, ctypes.byref(pipelineLayout)),
          'vkCreatePipelineLayout')

    code = ctypes.create_string_buffer(struct.pack('<%dI' % len(words), *words), len(words) * 4)
    moduleInfo = ShaderModuleCreateInfo(sType=16, codeSize=len(words) * 4, pCode=ctypes.addressof(code))
    module = Handle()
    check(vk.vkCreateShaderModule(device, ctypes.byref(moduleInfo), None, ctypes.byref(module)), 'vkCreateShaderModule')

    stageInfo = PipelineShaderStageCreateInfo(sType=18, stage=STAGE_BITS[stage], module=module, pName=b'main')
    pipeline = Handle()
    if stage == 'comp':
        pipelineInfo = ComputePipelineCreateInfo(sType=29, stage=stageInfo, layout=pipelineLayout, basePipelineIndex=-1)
        result, wall, processor = timed(lambda: vk.vkCreateComputePipelines(
            device, None, 1, ctypes.byref(pipelineInfo), None, ctypes.byref(pipeline)))
    else:
        unused = 0xffffffff
        if stage in ('rgen', 'rmiss', 'rcall'):
            group = RayTracingShaderGroupCreateInfo(1000150016, None, 0, 0, unused, unused, unused, None)
        elif stage == 'rchit':
            group = RayTracingShaderGroupCreateInfo(1000150016, None, 1, unused, 0, unused, unused, None)
        elif stage == 'rahit':
            group = RayTracingShaderGroupCreateInfo(1000150016, None, 1, unused, unused, 0, unused, None)
        else:
            group = RayTracingShaderGroupCreateInfo(1000150016, None, 2, unused, unused, unused, 0, None)
        interface = RayTracingPipelineInterfaceCreateInfo(1000150018, None, timeoutPayload, 32)
        library = stage != 'rgen'
        pipelineInfo = RayTracingPipelineCreateInfo(
            sType=1000150015, flags=VK_PIPELINE_CREATE_LIBRARY_BIT_KHR if library else 0, stageCount=1,
            pStages=ctypes.pointer(stageInfo), groupCount=1, pGroups=ctypes.pointer(group),
            maxPipelineRayRecursionDepth=1, pLibraryInterface=ctypes.pointer(interface) if library else None,
            layout=pipelineLayout, basePipelineIndex=-1)
        createRayTracingPipelines = deviceFunction('vkCreateRayTracingPipelinesKHR')
        result, wall, processor = timed(lambda: createRayTracingPipelines(
            device, None, None, 1, ctypes.addressof(pipelineInfo), None, ctypes.addressof(pipeline), None))
    check(result, 'pipeline creation')
    # On a busy PC the driver waits for its turn, which only the wall time counts.
    # On a quiet one, threads of the driver that run side by side can make the processor time the longer one.
    print(json.dumps({'seconds': min(wall, processor), 'wallSeconds': wall, 'processorSeconds': processor,
                      'device': deviceName, 'vendorId': vendorId, 'driverVersion': driverVersion}), flush=True)
    # The NVIDIA driver keeps threads busy after it returns a ray generation pipeline, and its cleanup at a normal
    # exit crashes while they run.
    os._exit(0)


# ---------------------------------------------------------------------------------------------------------------
# Measuring a set of shaders
# ---------------------------------------------------------------------------------------------------------------

# A changed pipeline that the time limit or a missing driver extension leaves unmeasured may have this many more
# instructions than its base.
MAX_UNMEASURED_GROWTH_PCT = 5.0


def shaderDir(path):
    candidate = os.path.join(path, 'src', 'dxvk', 'rtx_shaders')
    return candidate if os.path.isdir(candidate) else path


def listShaders(directory, patterns):
    shaders = {}
    for name in sorted(os.listdir(directory)):
        if not name.endswith('.spv'):
            continue
        pipeline = name[:-4]
        if patterns and not any(fnmatch.fnmatch(pipeline, p) for p in patterns):
            continue
        path = os.path.join(directory, name)
        words = readWords(path)
        if words is None:
            continue
        stage, _, _ = reflect(words)
        if stage is None:
            continue
        shaders[pipeline] = {'path': path, 'stage': stage, 'hash': hashlib.sha256(open(path, 'rb').read()).hexdigest()}
    return shaders


def probeEnvironment(icd, cacheDir):
    env = dict(os.environ)
    # The NVIDIA, Mesa and AMD drivers' own disk caches. The cache path points at an empty directory as well,
    # in case a driver ignores the switch.
    env['__GL_SHADER_DISK_CACHE'] = '0'
    env['__GL_SHADER_DISK_CACHE_PATH'] = cacheDir
    env['MESA_SHADER_CACHE_DISABLE'] = 'true'
    env['MESA_DISK_CACHE_SINGLE_FILE'] = '0'
    env['AMD_VK_PIPELINE_CACHE_FILENAME'] = ''
    env['AMD_VK_USE_PIPELINE_CACHE'] = 'false'
    if icd:
        env['VK_DRIVER_FILES'] = icd
        env['VK_ICD_FILENAMES'] = icd
    return env


def measureOne(path, runs, timeout, icd, payload):
    times = []
    wallTimes = []
    info = {}
    error = None
    unsupported = None
    for _ in range(runs):
        try:
            with tempfile.TemporaryDirectory(prefix='measure_shader_compile_', ignore_cleanup_errors=True) as cacheDir:
                out = subprocess.run([sys.executable, os.path.abspath(__file__), '--probe', path, '--payload', str(payload)],
                                     env=probeEnvironment(icd, cacheDir), capture_output=True, text=True, timeout=timeout)
        except subprocess.TimeoutExpired:
            times.append(float(timeout))
            error = 'timed out after %d s' % timeout
            break
        if out.returncode == EXIT_UNSUPPORTED:
            info = json.loads(out.stdout.strip().splitlines()[-1])
            unsupported = info['unsupported']
            break
        if out.returncode != 0:
            error = (out.stderr.strip().splitlines() or ['probe failed'])[-1]
            break
        info = json.loads(out.stdout.strip().splitlines()[-1])
        times.append(info['seconds'])
        wallTimes.append(info['wallSeconds'])
    return {
        'runs': times,
        'wallRuns': wallTimes,
        'median': statistics.median(times) if times else None,
        'error': error,
        'unsupported': unsupported,
        'device': info.get('device'),
        'driverVersion': info.get('driverVersion'),
    }


def addRuns(measured, more):
    """Appends the runs of a second measurement of the same shader."""
    measured['runs'] += more['runs']
    measured['wallRuns'] += more['wallRuns']
    measured['median'] = statistics.median(measured['runs']) if measured['runs'] else None
    measured['error'] = more['error']
    measured['unsupported'] = more['unsupported']


def measureSideBySide(base, new, runs, args):
    """Compiles both versions at the same time in each round, so that the runs of a pair see the same load."""
    measured = None
    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        for _ in range(runs):
            jobs = [pool.submit(measureOne, shader['path'], 1, args.timeout, args.icd, args.payload) for shader in (base, new)]
            pair = [j.result() for j in jobs]
            if measured is None:
                measured = pair
            else:
                for first, more in zip(measured, pair):
                    addRuns(first, more)
            if any(m['error'] or m['unsupported'] for m in pair):
                break
    return measured


def hasFailure(row):
    """Returns whether a version of the pipeline that exists did not compile in every run."""
    return any(row.get(k) and (row[k].get('error') or row[k].get('median') is None) for k in ('base', 'new'))


def measurePair(base, new, args):
    """Measures both versions once, and args.runs times when it is close to a limit."""
    if base is None:
        return None, measureOne(new['path'], 1, args.timeout, args.icd, args.payload)
    first = measureSideBySide(base, new, 1, args)
    if args.runs == 1 or any(m['error'] or m['median'] is None for m in first):
        return first
    if first[1]['median'] - first[0]['median'] <= 0.5 * allowedIncrease(first[0]['median'], args):
        return first
    more = measureSideBySide(base, new, args.runs - 1, args)
    for a, b in zip(first, more):
        addRuns(a, b)
    return first


def allowedIncrease(baseSeconds, args):
    return max(baseSeconds * args.max_regress_pct / 100.0, args.max_regress_seconds)


def measureWithinLimit(baseShaders, newShaders, args):
    """Measures the pipelines whose code changed until the time limit, the likeliest regressions first.

    A field added to a shared constant buffer changes nearly every .spv, and compiling all of them takes a CPU
    driver many hours. Returns (results, notes, breaches)."""
    start = time.monotonic()
    deadline = start + args.time_limit_minutes * 60
    results = {}
    sameCode = 0
    families = {}
    for name in sorted(newShaders):
        base = baseShaders.get(name)
        if base and base['hash'] == newShaders[name]['hash']:
            continue
        if base and codeSignature(base['path']) == codeSignature(newShaders[name]['path']):
            sameCode += 1
            continue
        count = spirvStats(newShaders[name]['path'])['instructions']
        growth = 100.0 * (count / spirvStats(base['path'])['instructions'] - 1) if base else float('inf')
        families.setdefault('_'.join(name.split('_')[:3]), []).append((growth, name))

    # Variants of one shader change alike, so each family's most grown one goes first, then its second, and so on.
    ranked = []
    for members in families.values():
        members.sort(key=lambda m: (-m[0], m[1]))
        ranked += [(rank, -growth, name) for rank, (growth, name) in enumerate(members)]
    ranked.sort()

    skipped = []

    def run(item):
        _, shrink, name = item
        if time.monotonic() >= deadline:
            skipped.append((-shrink, name))
            return
        base, new = measurePair(baseShaders.get(name), newShaders[name], args)
        row = {'pipeline': name, 'new': describe(newShaders, name, new)}
        if base:
            row['base'] = describe(baseShaders, name, base)
        results[name] = row
        print('[%d/%d, %.0f min] %s: %s -> %s s%s' % (
            len(results), len(ranked), (time.monotonic() - start) / 60, name, formatTime(base and base['median']),
            formatTime(new['median']), ' (%s)' % describeFailure(new) if describeFailure(new) else ''), file=sys.stderr, flush=True)

    with concurrent.futures.ThreadPoolExecutor(max(args.jobs, 1)) as pool:
        list(pool.map(run, ranked))

    measured = sum(1 for r in results.values() if r['new']['median'] is not None)
    notes = ['%d changed pipeline(s) have new code, %d of them measured.' % (len(ranked), measured)]
    if sameCode:
        notes.append('%d more changed only in constants, offsets or names, so they were not measured.' % sameCode)
    breaches = []
    if skipped:
        known = [s for s in skipped if s[0] != float('inf')]
        added = len(skipped) - len(known)
        notes.append('%d not measured within %g minutes%s.%s' % (
            len(skipped), args.time_limit_minutes, ' (%d of them new)' % added if added else '',
            ' Their instruction counts grew by %.2f %% at most.' % max(max(known)[0], 0) if known else ''))
        for growth, name in sorted(known, reverse=True):
            if growth > MAX_UNMEASURED_GROWTH_PCT:
                breaches.append('%s: %.1f %% more instructions, and the time limit left it unmeasured' % (name, growth))
    return results, notes, breaches


def describeFailure(measured):
    if measured['unsupported']:
        return 'the driver has no ' + ', '.join(measured['unsupported'])
    return measured['error']


def compareUnsupported(results):
    """Compares the instruction counts of the pipelines the driver has no extension for. Returns (notes, breaches)."""
    rows = [r for r in results.values() if (r.get('new') or {}).get('unsupported')]
    if not rows:
        return [], []
    growth = {r['pipeline']: 100.0 * (r['new']['spv']['instructions'] / r['base']['spv']['instructions'] - 1)
              for r in rows if r.get('base')}
    extensions = sorted({e for r in rows for e in r['new']['unsupported']})
    note = '%d pipeline(s) need %s, which this driver does not have, so they were not measured.' % (
        len(rows), ' or '.join(extensions))
    if growth:
        note += ' Their instruction counts grew by %.2f %% at most.' % max(max(growth.values()), 0)
    return [note], ['%s: %.1f %% more instructions, and this driver cannot compile it' % (name, value)
                    for name, value in sorted(growth.items()) if value > MAX_UNMEASURED_GROWTH_PCT]


def describe(shaders, name, measured):
    entry = {'stage': shaders[name]['stage'], 'spv': spirvStats(shaders[name]['path']),
             'preOpt': spirvStats(shaders[name]['path'][:-4] + '.slangc.bin')}
    entry.update(measured)
    return entry


def formatSize(stats):
    return '-' if not stats else '%d KB / %d' % (round(stats['bytes'] / 1024), stats['instructions'])


def formatTime(value):
    return '-' if value is None else '%.2f' % value


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--base', help='The base build dir, or a directory of .spv files.')
    parser.add_argument('--new', help='The build dir or .spv directory to check.')
    parser.add_argument('--runs', type=int, default=3, help='Cold compiles per pipeline; the median is kept (default 3).')
    parser.add_argument('--filter', action='append', default=[],
                        help='Only pipelines whose name matches this glob (repeatable), e.g. "composite*".')
    parser.add_argument('--all', action='store_true',
                        help='Also measure the new build\'s pipelines whose .spv is identical to the base\'s. By default '
                             'they take the base\'s time.')
    parser.add_argument('--icd', help='Vulkan driver manifest (ICD json) to use, e.g. Mesa lavapipe\'s lvp_icd.json.')
    parser.add_argument('--timeout', type=int, default=1800, help='Seconds before one compile counts as failed (default 1800).')
    parser.add_argument('--payload', type=int, default=256,
                        help='Ray payload size in bytes declared for ray tracing pipeline libraries (default 256).')
    parser.add_argument('--json', default='shader_compile_times.json', help='Where to write the results.')
    parser.add_argument('--budget-seconds', type=float, default=30.0,
                        help='Largest cold compile time of one pipeline (default 30). 0 turns the check off.')
    parser.add_argument('--max-regress-pct', type=float, default=20.0,
                        help='Allowed increase per pipeline in percent of the base (default 20)...')
    parser.add_argument('--max-regress-seconds', type=float, default=2.0,
                        help='...or in seconds, whichever is larger (default 2). Also the least increase of the sum that counts.')
    parser.add_argument('--max-total-pct', type=float, default=10.0,
                        help='Allowed increase of the sum over all pipelines, in percent (default 10).')
    parser.add_argument('--time-limit-minutes', type=float, default=0.0,
                        help='Start no compile after this many minutes (default 0, no limit). Needs --base. Measures only '
                             'pipelines whose code changed, the most grown of each family first, once each and --runs '
                             'times when it is close to a limit. A pipeline it leaves out fails if its instruction count '
                             'grew by more than %g %%%%.' % MAX_UNMEASURED_GROWTH_PCT)
    parser.add_argument('--jobs', type=int, default=1,
                        help='With --time-limit-minutes, pipelines measured at once, each with a base and a new compile '
                             '(default 1).')
    parser.add_argument('--probe', help=argparse.SUPPRESS)
    args = parser.parse_args()

    if args.probe:
        try:
            probe(args.probe, args.payload)
        except Exception as e:
            print(str(e), file=sys.stderr)
            return 2
        return 0

    if not args.new:
        parser.error('--new is required')
    if args.time_limit_minutes > 0 and (not args.base or args.all):
        parser.error('--time-limit-minutes needs --base and does not go with --all')
    newDir = shaderDir(args.new)
    newShaders = listShaders(newDir, args.filter)
    baseShaders = listShaders(shaderDir(args.base), args.filter) if args.base else {}
    if not newShaders:
        print('No compute or ray tracing .spv files in %s' % newDir, file=sys.stderr)
        return 2

    results = {}
    notes = []
    breaches = []
    names = sorted(set(newShaders) | set(baseShaders))
    if args.time_limit_minutes > 0:
        results, notes, breaches = measureWithinLimit(baseShaders, newShaders, args)
        names = []
    for index, name in enumerate(names):
        row = {'pipeline': name}
        same = name in baseShaders and name in newShaders and baseShaders[name]['hash'] == newShaders[name]['hash']
        if name in baseShaders and name in newShaders and (not same or args.all):
            print('[%d/%d] base and new %s' % (index + 1, len(names), name), file=sys.stderr, flush=True)
            measured = measureSideBySide(baseShaders[name], newShaders[name], args.runs, args)
            row['base'] = describe(baseShaders, name, measured[0])
            row['new'] = describe(newShaders, name, measured[1])
            results[name] = row
            continue
        if name in baseShaders:
            print('[%d/%d] base %s' % (index + 1, len(names), name), file=sys.stderr, flush=True)
            row['base'] = describe(baseShaders, name, measureOne(baseShaders[name]['path'], args.runs, args.timeout, args.icd, args.payload))
        if name in newShaders:
            if same:
                row['new'] = dict(row['base'])
                row['new']['unchanged'] = True
            else:
                print('[%d/%d] new  %s' % (index + 1, len(names), name), file=sys.stderr, flush=True)
                row['new'] = describe(newShaders, name, measureOne(newShaders[name]['path'], args.runs, args.timeout, args.icd, args.payload))
        results[name] = row

    unsupportedNotes, unsupportedBreaches = compareUnsupported(results)
    notes += unsupportedNotes
    breaches += unsupportedBreaches
    for name, row in results.items():
        new = row.get('new')
        base = row.get('base')
        if new and new.get('error'):
            breaches.append('%s: %s' % (name, new['error']))
        if base and base.get('error') and not (new and new.get('unchanged')):
            notes.append('%s: the base did not compile (%s), so there is nothing to compare with.' % (name, base['error']))
        if new and new.get('median') is not None and args.budget_seconds > 0 and new['median'] > args.budget_seconds:
            breaches.append('%s: %.2f s cold, over the %.0f s budget' % (name, new['median'], args.budget_seconds))
        if new and base and not hasFailure(row):
            allowed = allowedIncrease(base['median'], args)
            if new['median'] - base['median'] > allowed:
                breaches.append('%s: %.2f s -> %.2f s, more than +%.2f s' % (name, base['median'], new['median'], allowed))
    # A failed compile has no time, or the timeout as its time.
    counted = [r for r in results.values() if not hasFailure(r)]
    if args.time_limit_minutes > 0:
        # Only a part of the base is measured, so the time of added pipelines has nothing to be a percentage of.
        counted = [r for r in counted if r.get('base')]
        notes.append('The total leaves out added pipelines and those with a failed compile.')
    elif len(counted) < len(results):
        notes.append('The total leaves out %d pipeline(s) that did not compile.' % (len(results) - len(counted)))
    baseTotal = sum(r['base']['median'] for r in counted if r.get('base'))
    newTotal = sum(r['new']['median'] for r in counted if r.get('new'))
    # In seconds too: a few small shaders sum up to hundredths of a second, where 10 % is measuring noise.
    allowedTotal = max(baseTotal * args.max_total_pct / 100.0, args.max_regress_seconds)
    if baseShaders and baseTotal > 0 and newTotal - baseTotal > allowedTotal:
        breaches.append('total: %.2f s -> %.2f s, more than +%.2f s' % (baseTotal, newTotal, allowedTotal))

    def worst(row):
        values = [row[k]['median'] for k in ('new', 'base') if row.get(k) and row[k].get('median') is not None]
        return values[0] if values else 0.0

    ordered = sorted(results.values(), key=worst, reverse=True)
    header = '%-48s %-5s %9s %9s %9s  %-18s %-18s %-18s' % (
        'pipeline', 'stage', 'base s', 'new s', 'change', 'base spv', 'new spv', 'new pre-opt')
    print(header)
    print('-' * len(header))
    for row in ordered:
        base = row.get('base') or {}
        new = row.get('new') or {}
        change = '-'
        if base and new and not hasFailure(row):
            change = '%+.2f' % (new['median'] - base['median'])
        if new.get('unchanged'):
            change = 'same'
        print('%-48s %-5s %9s %9s %9s  %-18s %-18s %-18s' % (
            row['pipeline'][:48], (new or base).get('stage', '?'), formatTime(base.get('median')),
            formatTime(new.get('median')), change, formatSize(base.get('spv')), formatSize(new.get('spv')),
            formatSize(new.get('preOpt'))))
    print('-' * len(header))
    print('%-48s %-5s %9s %9s' % ('total', '', formatTime(baseTotal if baseShaders else None), formatTime(newTotal)))
    devices = {r[k].get('device') for r in results.values() for k in ('base', 'new') if r.get(k) and r[k].get('device')}
    print('device: %s' % ', '.join(sorted(devices)))
    for note in notes:
        print(note)

    with open(args.json, 'w') as f:
        json.dump({'device': sorted(devices), 'runs': args.runs, 'icd': args.icd,
                   'totals': {'base': baseTotal if baseShaders else None, 'new': newTotal},
                   'budgets': {'seconds': args.budget_seconds, 'regressPct': args.max_regress_pct,
                               'regressSeconds': args.max_regress_seconds, 'totalPct': args.max_total_pct},
                   'notes': notes, 'breaches': breaches, 'pipelines': ordered}, f, indent=1)
    if breaches:
        print('\nBudget breaches:')
        for b in breaches:
            print('  ' + b)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
