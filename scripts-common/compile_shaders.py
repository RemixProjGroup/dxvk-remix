
import argparse
import multiprocessing
import os
import re
import signal
import string
import subprocess
import sys
import time
import threading
import ctypes
import depfile
import fnmatch
import hashlib
import json
import shutil
import struct
import tempfile

report_lock = threading.Lock()
task_lock = threading.Lock()
terminate = False

def sigint_handler(signal, frame):
    global terminate
    terminate = True

signal.signal(signal.SIGINT, sigint_handler)

parser = argparse.ArgumentParser(description='Compiles DXVK-RT shaders.')
parser.add_argument('-glslang', required=True, type=str, dest='glslang')
parser.add_argument('-slangc', required=True, type=str, dest='slangc')
parser.add_argument('-spirvval', required=True, type=str, dest='spirvval')
parser.add_argument('-input', required=False, type=str, dest='input', default='.')
parser.add_argument('-I', '-include', action='append', type=str, dest='includes', default=[])
parser.add_argument('-output', required=True, type=str, dest='output')
parser.add_argument('-force', action='store_true', dest='force')
parser.add_argument('-parallel', action='store_true', dest='parallel')
parser.add_argument('-binary', action='store_true', dest='binary')
parser.add_argument('-debug', action='store_true', dest='debug')
parser.add_argument('-spirvopt', required=False, type=str, dest='spirvopt', default=None)
parser.add_argument('-object', required=False, type=str, dest='object', default=None,
                    help='Write every Slang variant into this COFF object and generate headers that only declare them.')
parser.add_argument('-jobs', required=False, type=int, dest='jobs', default=int(os.environ.get('REMIX_SHADER_JOBS', '0')),
                    help='Worker threads with -parallel. 0 (the default) uses one per 2 GB of RAM, at most the CPU count. REMIX_SHADER_JOBS sets the default.')
args = parser.parse_args()

# Set to True to generate Slang repro file when compiling shaders
generateSlangRepro = False

# Quotes a path for the shell, so that paths with spaces stay one argument.
def q(path):
    return f'"{path}"'

includePaths = ' '.join([f'-I{q(path)}' for path in args.includes])
slangDll = os.path.join(os.path.dirname(args.slangc), 'slang.dll')
if not os.path.exists(slangDll):
    slangDll = os.path.join(os.path.dirname(__file__), '..', 'external', 'slang', 'slang.dll')

tools = [args.glslang, args.slangc, slangDll, __file__]
if args.spirvopt:
    tools.append(args.spirvopt)
newestTool = max([os.path.getmtime(x) for x in tools])

# Note: -Os (Optimize Size) used here as while one might typically expect optimizing for size to comprimise speed optimizations,
# the glslang optimizer actually just enables more optimizations when this option is specified, meaning it is probably good to enable
# always (assuming that data wouldn't help the actual driver compiler at least, and we've observed it to make a slight speedup overall):
# https://github.com/KhronosGroup/glslang/blob/master/SPIRV/SpvTools.cpp#L213
glslangFlags = '--quiet --target-env vulkan1.2 -Os'

# Note: Debug is used for Debug and DebugOptimized currently, so it does not disable optimizations persay
# (as otherwise -Od should be passed and be mutually exclusive with -Os), just means to generate debug info.
if args.debug:
    glslangFlags += ' -g'

# With -spirvopt, every Slang output gets an extra spirv-opt pass that also strips the debug names, then a spirv-val check.
# The bindings and spec constants stay as declared, since the C++ side refers to them by number.
# The passes are spirv-opt's -O recipe without combine-access-chains. That pass merges a descriptor array access into a
# new access chain without the NonUniform decoration, and AMD drivers then read one descriptor for the whole wave.
spirvOptPasses = [
  'wrap-opkill', 'eliminate-dead-branches', 'merge-return', 'inline-entry-points-exhaustive', 'eliminate-dead-functions',
  'eliminate-dead-code-aggressive', 'private-to-local', 'eliminate-local-single-block', 'eliminate-local-single-store',
  'eliminate-dead-code-aggressive', 'scalar-replacement=0', 'convert-local-access-chains', 'eliminate-local-single-block',
  'eliminate-local-single-store', 'eliminate-dead-code-aggressive', 'ssa-rewrite', 'eliminate-dead-code-aggressive', 'ccp',
  'eliminate-dead-code-aggressive', 'loop-unroll', 'eliminate-dead-branches', 'redundancy-elimination',
  'simplify-instructions', 'scalar-replacement=0', 'convert-local-access-chains', 'eliminate-local-single-block',
  'eliminate-local-single-store', 'eliminate-dead-code-aggressive', 'ssa-rewrite', 'eliminate-dead-code-aggressive',
  'vector-dce', 'eliminate-dead-inserts', 'eliminate-dead-branches', 'simplify-instructions', 'if-conversion',
  'copy-propagate-arrays', 'reduce-load-size', 'eliminate-dead-code-aggressive', 'merge-blocks', 'redundancy-elimination',
  'eliminate-dead-branches', 'merge-blocks', 'simplify-instructions']
spirvOptFlags = ' '.join([f'--{p}' for p in spirvOptPasses]) \
              + ' --strip-debug --strip-nonsemantic --preserve-bindings --preserve-spec-constants --target-env=vulkan1.2 --scalar-block-layout'
spirvValFlags = '--target-env vulkan1.2 --scalar-block-layout'

os.makedirs(args.output, exist_ok = True)


def totalRamGB():
    try:
        if os.name == 'nt':
            class MemoryStatus(ctypes.Structure):
                _fields_ = [('length', ctypes.c_ulong), ('memoryLoad', ctypes.c_ulong), ('totalPhys', ctypes.c_ulonglong),
                            ('availPhys', ctypes.c_ulonglong), ('totalPageFile', ctypes.c_ulonglong), ('availPageFile', ctypes.c_ulonglong),
                            ('totalVirtual', ctypes.c_ulonglong), ('availVirtual', ctypes.c_ulonglong), ('availExtendedVirtual', ctypes.c_ulonglong)]
            status = MemoryStatus()
            status.length = ctypes.sizeof(MemoryStatus)
            ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status))
            return status.totalPhys / 2**30
        return os.sysconf('SC_PAGE_SIZE') * os.sysconf('SC_PHYS_PAGES') / 2**30
    except Exception:
        return 0

# One slangc takes about 0.5 GB on Windows (14.8 GB peak for 32 threads, 2026-12-04) and about 0.7 GB under Wine:
# one thread per 2 GB of RAM, at most the CPU count.
def defaultShaderJobs():
    cpus = multiprocessing.cpu_count()
    ram = totalRamGB()
    return max(1, min(cpus, int(ram // 2))) if ram else cpus

def printFromThread(what):
    report_lock.acquire()
    print(what)
    report_lock.release()


class Task:
    outputs = []
    inputs = []
    commands = []
    customName = None
    # Set on Slang tasks: the compile commands and the depfile target, for the shader cache.
    cacheCommands = None
    cacheTarget = None
    headerCommand = None
    fromCache = False

    def needsBuild(self):
        if args.force:
            return True

        mostRecentInput = None
        for input in self.inputs:
            if os.path.exists(input):
                inputTime = os.path.getmtime(input)
                if mostRecentInput is None:
                    mostRecentInput = inputTime
                else:
                    mostRecentInput = max(mostRecentInput, inputTime)
            else:
                return True

        oldestOutput = None
        for output in self.outputs:
            if os.path.exists(output):
                outputTime = os.path.getmtime(output)
                if oldestOutput is None:
                    oldestOutput = outputTime
                else:
                    oldestOutput = min(oldestOutput, outputTime)
            else:
                return True

        if mostRecentInput is None or oldestOutput is None:
            return True

        # Force rebuilds when a compiler or this script changes
        mostRecentInput = max(mostRecentInput, newestTool)

        return mostRecentInput > oldestOutput

    def build(self):
        allCommandOutputs = ''
        commandName = ''
        if not self.fromCache:
            taskTimes[self.getName()] = 0.0

        for command in self.commands:
            #print(command)
            timeStart = time.time()

            # The output goes to temporary files, not pipes. Under Wine, the first tool started also starts Wine's
            # services, which inherit its stdout and stderr and keep a pipe open after the tool exits, so reading
            # pipes to the end never returns.
            with tempfile.TemporaryFile() as outFile, tempfile.TemporaryFile() as errFile:
                process = subprocess.Popen(command, shell = True, stdout = outFile, stderr = errFile)
                process.wait()
                outFile.seek(0)
                errFile.seek(0)
                out = outFile.read()
                err = errFile.read()

            duration = time.time() - timeStart

            commandName = os.path.basename(command.split('" ')[0].strip('"')) if command.startswith('"') else os.path.basename(command.split(' ')[0])
            printFromThread(f'[{duration:5.2f}s] {commandName}: {self.getName()}')
            if not self.fromCache:
                taskTimes[self.getName()] = taskTimes.get(self.getName(), 0.0) + duration

            combinedOutput = (out + err).decode("utf-8").strip()
            if len(combinedOutput):
                if len(allCommandOutputs):
                    allCommandOutputs += '\n'
                allCommandOutputs += combinedOutput

            if process.returncode != 0:
                # Convert the process exit code from uint32 to int32
                exitCode = ctypes.c_long(process.returncode).value
                return (exitCode, allCommandOutputs, commandName)

        return (0, allCommandOutputs, commandName)


    def getName(self):
        if self.customName is not None:
            return self.customName
        if len(self.inputs):
            return os.path.basename(self.inputs[0])
        if len(self.outputs):
            return os.path.basename(self.outputs[0])
        return "<UnknownTask>"

def runTasks(tasks):
    global terminate
    while True:
        if terminate:
            break

        task = None

        task_lock.acquire()
        tasksLeft = len(tasks)
        if tasksLeft > 0:
            task = tasks[0]
            del tasks[0]
        task_lock.release()

        if task is None:
            break
            
        # Workaround for occasional crashes of slangc.exe on the build farm
        # Not necessary anymore
        maxAttempts = 1
        for attempt in range(maxAttempts):
            try:
                exitCode, output, lastCommand = task.build()
            except:
                terminate = True
                raise

            if len(output):
                printFromThread(f'\n{lastCommand} output for {task.getName()}:\n{output}')

            elif exitCode != 0:
                printFromThread(f'\n{lastCommand} exited with code {exitCode} and no output for {task.getName()}, possibly crashed (attempt {attempt+1}/{maxAttempts}).')

                if (exitCode == 1) and (attempt < maxAttempts - 1):
                    continue
            break

        if exitCode != 0:
            terminate = True
        elif shaderCache is not None and task.cacheCommands is not None and not task.fromCache:
            try:
                shaderCache.store(task)
            except Exception as e:
                printFromThread(f'shader cache: could not store {task.getName()}: {e}')

def getShaderName(inputFile):
    return os.path.splitext(os.path.basename(inputFile))[0]


# slangc runs under Wine on Linux builds and writes its depfile inputs as Wine paths (Z:\home\...). Without
# this mapping os.path.exists() fails for every input, so needsBuild() rebuilds every shader on every build.
# Z: is Wine's default mapping of the Unix root. Paths on other drives are left alone; they fail the
# existence check and rebuild the task, as before.
_winePathRe = re.compile(r'^[Zz]:[\\/]')

def hostDepPath(path):
    if os.name != 'nt' and _winePathRe.match(path):
        return '/' + path[3:].replace('\\', '/')
    return path

# The shader cache keeps compiled Slang variants in a directory shared by all build dirs and worktrees, so a clean
# build, a new worktree or a branch switch reuses every variant whose sources and tools are unchanged. It works like
# ccache's direct mode. A manifest, keyed by the compile commands with the source and output dirs replaced by
# placeholders plus the tool contents, lists the dependency sets seen for that variant, each with its files' content
# hashes and the resulting .spv. A variant is restored when every dependency in one of those sets has the same content
# in this tree. REMIX_SHADER_CACHE=0 turns the cache off and REMIX_SHADER_CACHE_DIR moves it.
# REMIX_SHADER_CACHE_MAX_GB caps the stored .spv files (default 8); the least recently used ones are removed first.
class ShaderCache:
    maxManifestEntries = 8
    cacheVersion = 1

    def __init__(self, root):
        self.root = root
        self.objectDir = os.path.join(root, 'objects')
        self.manifestDir = os.path.join(root, 'manifests')
        os.makedirs(self.objectDir, exist_ok = True)
        os.makedirs(self.manifestDir, exist_ok = True)
        self.lock = threading.Lock()
        self.fileHashes = {}
        self.srcRoot = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
        self.outRoot = os.path.normpath(os.path.abspath(args.output))
        self.hits = 0
        self.stores = 0

        # This script is not part of the key: what it contributes to a variant is in the commands. Bump
        # cacheVersion when a change to it alters the .spv for unchanged commands.
        toolFiles = [args.glslang, args.slangc, args.spirvval, slangDll]
        if args.spirvopt:
            toolFiles.append(args.spirvopt)
        # On Linux the tools are wrapper scripts that run these through Wine.
        externalDir = os.path.join(self.srcRoot, 'external')
        for extra in ['slang/slangc.exe', 'slang/slang-glslang.dll', 'spirv_tools/spirv-opt.exe', 'spirv_tools/spirv-val.exe']:
            path = os.path.join(externalDir, extra)
            if os.path.exists(path):
                toolFiles.append(path)
        toolHash = hashlib.sha256()
        toolHash.update(f'v{self.cacheVersion}'.encode())
        for path in toolFiles:
            toolHash.update(os.path.basename(path).encode())
            toolHash.update(self.hashFile(path).encode())
        toolHash.update(os.environ.get('SLANG_RUN_SPIRV_VALIDATION', '').encode())
        self.toolHash = toolHash.hexdigest()

    def hashFile(self, path):
        cached = self.fileHashes.get(path)
        if cached is not None:
            return cached
        h = hashlib.sha256()
        with open(path, 'rb') as f:
            for block in iter(lambda: f.read(1 << 20), b''):
                h.update(block)
        digest = h.hexdigest()
        self.fileHashes[path] = digest
        return digest

    def normalize(self, text):
        for root, tag in [(self.outRoot, '<OUT>'), (self.srcRoot, '<SRC>')]:
            text = text.replace(root, tag)
            if os.sep != '/':
                text = text.replace(root.replace(os.sep, '/'), tag)
        return text

    def manifestPath(self, task):
        key = hashlib.sha256()
        key.update(self.toolHash.encode())
        for command in task.cacheCommands:
            key.update(b'\0')
            key.update(self.normalize(command).encode())
        return os.path.join(self.manifestDir, key.hexdigest() + '.json')

    def storedPath(self, path):
        full = os.path.normpath(os.path.abspath(path))
        if os.path.normcase(full).startswith(os.path.normcase(self.srcRoot + os.sep)):
            return '<SRC>/' + os.path.relpath(full, self.srcRoot).replace(os.sep, '/')
        return full

    def localPath(self, stored):
        if stored.startswith('<SRC>/'):
            return os.path.join(self.srcRoot, *stored[6:].split('/'))
        return stored

    @staticmethod
    def escapeDep(path):
        return path.replace('\\', '\\\\').replace(':', '\\:').replace(' ', '\\ ').replace('$', '$$')

    @staticmethod
    def writeAtomic(path, data):
        tmp = f'{path}.{os.getpid()}.{threading.get_ident()}.tmp'
        with open(tmp, 'wb') as f:
            f.write(data)
        os.replace(tmp, path)

    # Restores the task's .spv and depfile from the cache.
    # Returns False when no stored dependency set matches this tree.
    def restore(self, task):
        try:
            with open(self.manifestPath(task), 'r') as f:
                entries = json.load(f)
        except (OSError, ValueError):
            return False

        for entry in entries:
            deps = [(self.localPath(stored), digest) for stored, digest in entry['deps']]
            try:
                if any(self.hashFile(path) != digest for path, digest in deps):
                    continue
            except OSError:
                continue
            obj = os.path.join(self.objectDir, entry['spv'] + '.spv')
            try:
                with open(obj, 'rb') as f:
                    spv = f.read()
            except OSError:
                continue
            destFile, depFile = task.outputs[0], task.outputs[1]
            self.writeAtomic(destFile, spv)
            line = self.escapeDep(task.cacheTarget) + ':' + ''.join(' ' + self.escapeDep(path) for path, _ in deps) + '\n'
            self.writeAtomic(depFile, line.encode())
            os.utime(obj)
            self.hits += 1
            return True
        return False

    def store(self, task):
        destFile, depFile = task.outputs[0], task.outputs[1]
        with open(depFile, 'r') as f:
            deps = [hostDepPath(p) for p in depfile.parse(f.readlines(), task.cacheTarget)]
        if len(deps) == 0:
            return
        # Hash the dependencies afresh: a file edited during the build must not be stored under its old content.
        entryDeps = []
        for path in dict.fromkeys(deps):
            h = hashlib.sha256()
            with open(path, 'rb') as f:
                h.update(f.read())
            entryDeps.append([self.storedPath(path), h.hexdigest()])
        with open(destFile, 'rb') as f:
            spv = f.read()
        spvKey = hashlib.sha256(spv).hexdigest()
        obj = os.path.join(self.objectDir, spvKey + '.spv')
        if not os.path.exists(obj):
            self.writeAtomic(obj, spv)
        else:
            os.utime(obj)

        manifest = self.manifestPath(task)
        with self.lock:
            try:
                with open(manifest, 'r') as f:
                    entries = json.load(f)
            except (OSError, ValueError):
                entries = []
            entries = [e for e in entries if e['deps'] != entryDeps]
            entries.insert(0, {'deps': entryDeps, 'spv': spvKey})
            self.writeAtomic(manifest, json.dumps(entries[:self.maxManifestEntries]).encode())
            self.stores += 1

    def prune(self):
        maxBytes = float(os.environ.get('REMIX_SHADER_CACHE_MAX_GB', '8')) * (1 << 30)
        objects = []
        total = 0
        for name in os.listdir(self.objectDir):
            path = os.path.join(self.objectDir, name)
            try:
                st = os.stat(path)
            except OSError:
                continue
            objects.append((st.st_mtime, st.st_size, path))
            total += st.st_size
        objects.sort()
        for _, size, path in objects:
            if total <= maxBytes:
                break
            try:
                os.remove(path)
                total -= size
            except OSError:
                pass

def openShaderCache():
    if os.environ.get('REMIX_SHADER_CACHE', '1') == '0':
        return None
    root = os.environ.get('REMIX_SHADER_CACHE_DIR')
    if not root:
        if os.name == 'nt':
            base = os.environ.get('LOCALAPPDATA', os.path.expanduser('~'))
        else:
            base = os.environ.get('XDG_CACHE_HOME', os.path.join(os.path.expanduser('~'), '.cache'))
        root = os.path.join(base, 'remix-shader-cache')
    try:
        return ShaderCache(root)
    except OSError as e:
        print(f'shader cache: disabled, {e}')
        return None

shaderCache = openShaderCache()

# Task durations from the last run, so the slowest variants start first instead of finishing last.
taskTimesFile = os.path.join(args.output, '_shader_times.json')
try:
    with open(taskTimesFile, 'r') as f:
        lastTaskTimes = json.load(f)
except (OSError, ValueError):
    lastTaskTimes = {}
taskTimes = {}

def createBasicTask(inputFile, destFile, targetName, depFile):
    task = Task()
    try:
        lines = open(depFile, 'r').readlines()
        task.inputs = [hostDepPath(p) for p in depfile.parse(lines, targetName)]
    except:
        task.inputs = []
    task.outputs = [destFile, depFile]
    return task

def createGlslangTask(inputFile):
    shaderName = getShaderName(inputFile)
    destExtension = '.spv' if args.binary else '.h'
    destFile = os.path.join(args.output, shaderName + destExtension)
    depFile = os.path.join(args.output, shaderName + ".d")
    task = createBasicTask(inputFile, destFile, destFile, depFile)
    variableName = '' if args.binary else f'--vn {shaderName}'

    command = f'{q(args.glslang)} {glslangFlags} {includePaths} -V {variableName} -o {q(destFile)} ' \
            + f'--depfile {q(depFile)} {q(inputFile)}'
    task.commands = [command]
    return task

def createSlangTask(inputFile, variantSpec):
    # With -spirvopt, spirv-val checks the final module, so slangc's own validation of the intermediate one is skipped.
    if not args.spirvopt:
        os.environ['SLANG_RUN_SPIRV_VALIDATION'] = '1'

    inputName, inputType = os.path.splitext(getShaderName(inputFile))
    variantName, variantType = os.path.splitext(variantSpec[0])

    variantDefines = ' '.join([f'-D{x}' for x in variantSpec[1:]])
    destFile = os.path.join(args.output, variantName + ".spv")
    headerFile = os.path.join(args.output, variantName + ".h")
    depFile = os.path.join(args.output, variantName + ".d")

    # With -spirvopt, slangc writes an intermediate file and spirv-opt writes the final .spv from it.
    slangOutputFile = os.path.join(args.output, variantName + ".slangc.bin") if args.spirvopt else destFile

    # Create task to resolve dep file for the compiler output (.spv)
    task = createBasicTask(inputFile, destFile, slangOutputFile, depFile)
    if args.object and not args.binary:
        slangVariants.append((variantName, destFile, headerFile))

    if variantName != inputName:
        task.customName = f'{os.path.basename(inputFile)} ({variantName})'

    command1 = f'{q(args.slangc)} -entry main -target spirv -zero-initialize -emit-spirv-directly -verbose-paths {includePaths} ' \
            + f'-depfile {q(depFile)} {q(inputFile)} -D__SLANG__ {variantDefines} ' \
            + f'-matrix-layout-column-major ' \
            + f'-Wno-30081 '

    # Add SER capability only for variants that use Shader Execution Reordering
    if 'RT_SHADER_EXECUTION_REORDERING' in variantSpec:
        command1 += f'-capability spvShaderInvocationReorderNV '

    # Force scalar block layout in shaders - buffers are required to be aligned as such by Neural Radiance Cache
    command1 += f'-fvk-use-scalar-layout '

    if generateSlangRepro:
      reproFile = os.path.join(args.output, variantName + ".slangRepro")
      command1 += f'-dump-repro {q(reproFile)} '

    command1 += f'-o {q(slangOutputFile)}'

    compileCommands = [command1]
    task.cacheTarget = slangOutputFile
    if args.spirvopt:
        compileCommands.append(f'{q(args.spirvopt)} {spirvOptFlags} {q(slangOutputFile)} -o {q(destFile)}')
        compileCommands.append(f'{q(args.spirvval)} {spirvValFlags} {q(destFile)}')

    # -binary switch just writes the SPV binary. With -object the headers are written for all variants at the end.
    if args.binary or args.object:
        task.commands = compileCommands
    else:
        # NOTE: rebuild shader if its generated header is missing
        task.outputs.append(headerFile)

        # Command to convert SPV into c array header
        script_dir = os.path.dirname(os.path.realpath(__file__))
        shader_xxd = os.path.join(script_dir, 'shader_xxd.py')
        command2 = f'{q(sys.executable)} {q(shader_xxd)} -i {q(destFile)} -o {q(headerFile)}'

        task.commands = compileCommands + [command2]
        task.headerCommand = command2

    task.cacheCommands = compileCommands
    return task

# Read the shader variant specifications from the source code.
# The specifications must follow this pattern:
#    //!variant <name1> <defines...>
#    //!>       <defines-continued...>
# The defines can be all specified on the first line or split into multiple lines.
# Defines with values are supported, just use the NAME=VALUE syntax.
# After all variants are declared, a closing statement must be used:
#    //!end-variants
#
# The function returns a list of variantSpec items, where each item is [name, define1, define2...]
# An empty result means there was an error parsing the specifications.
#
# For example, if a shader my_shader.slang has these two variants:
#    //!variant my_shader_a.comp MY_CONST=0
#    //!variant my_shader_b.rgen MY_CONST=1
#    //!end-variants
# Then two outputs will be produced after the script finishes:
#    my_shader_a.comp -> my_shader_a.h with `const uint32_t my_shader_a[]`
#    my_shader_b.rgen -> my_shader_b.h with `const uint32_t my_shader_b[]`
#
# Matrix declarations are also supported for passes with cross-product variants.
# Use a matrix when a shader has independent feature dimensions and spelling out
# every `//!variant` line would be noisy or easy to desynchronize from C++.
#
# The matrix starts with `//!variant-matrix <base-name>`. The base name is the
# prefix used for generated shader names and for the companion
# `<base-name>_variants.h` header.
#
# `//!> common <defines...>` appends defines to every generated variant. Common
# lines are useful for shader-wide mode defines that should not affect naming.
#
# `//!> axis <axis-name> <suffix> <defines...>` declares one selectable value on
# an axis. Every axis value is combined with every value from the other axes.
# The axis name is used only for generated constants and X-macro parameters.
# The suffix contributes to the generated shader name, and may also override the
# shader stage by including a shader extension such as `.comp`, `.rgen`, or
# `.rchit`.
#
# A suffix of `-` means "no name suffix and no shader stage override". This is
# typically used for the default value of an axis, for example a feature-off
# value that should keep the shorter base shader name.
#
# `//!> order <axis-name...>` fixes the order used for generated names, X-macro
# parameters, and the emitted axis constants. If omitted, axes are emitted in
# declaration order.
#
# Matrix variants can still use `//!>` continuation lines. A continuation line
# extends the previous `common` or `axis` declaration with more defines.
#
# `//!twin <suffix> <define> <variant-names...>` gives each named variant (its name without the stage
# extension; fnmatch patterns such as `*` select several) a twin named `<name>_<suffix>` with the variant's defines.
# The variant itself gets <define> on top, so it keeps its name and the twin carries the code that <define>
# compiles out. A name starting with `!` removes the variants it matches from those selected before it (for variants
# the define does not change, whose twin would be a copy). All names go on the twin line, which takes no `//!>`
# continuation. Every twin is listed in
# `shader_twins.h` in the output directory as SHADER_TWIN(<suffix>, <name>, <twin name>), with the twins' header
# includes, so the C++ side can swap a variant for its twin by name (ShaderManager::setTwinsEnabled). Several twin lines apply
# in order: a later line also matches the twins of the earlier ones, unless a `!` pattern leaves them out.
#
# Each generated variant receives all common defines plus the defines from one
# value on each axis. If no axis suffix gives a shader extension, the input
# file extension is used as the shader stage.
#    //!variant-matrix my_shader
#    //!> common COMMON_DEFINE
#    //!> axis mode rayquery.comp USE_RAYQUERY
#    //!> axis mode raygen.rgen RAY_PIPELINE
#    //!> axis feature -
#    //!> axis feature debug ENABLE_DEBUG=1
#    //!> order mode feature
#    //!end-variants
# This expands to:
#    my_shader_rayquery.comp COMMON_DEFINE USE_RAYQUERY
#    my_shader_rayquery_debug.comp COMMON_DEFINE USE_RAYQUERY ENABLE_DEBUG=1
#    my_shader_raygen.rgen COMMON_DEFINE RAY_PIPELINE
#    my_shader_raygen_debug.rgen COMMON_DEFINE RAY_PIPELINE ENABLE_DEBUG=1
# It also emits my_shader_variants.h with axis constants and filtered X-macros
# for C++ selection code.
shaderTypeSuffixes = {
    ".comp", ".vert", ".geom", ".frag", ".rgen", ".rchit", ".rahit", ".rmiss", ".rint"
}

def getVariantMatrixToken(value):
    token = re.sub("[^a-zA-Z0-9]+", "_", value).strip("_")
    if len(token) == 0:
        token = "none"
    return token.upper()

def getVariantMatrixSuffixNameAndType(inputFile, lineno, suffix):
    if suffix == "-":
        return "", ""

    suffixName, suffixType = os.path.splitext(suffix)
    if suffixType != "" and suffixType not in shaderTypeSuffixes:
        print(f'{inputFile}:{lineno}: invalid shader type "{suffixType}" in variant matrix suffix "{suffix}"')
        return None, None

    return suffixName, suffixType

def writeVariantMatrixHeader(inputFile, matrix, axisOrder, variants):
    if args.binary:
        return

    baseToken = getVariantMatrixToken(matrix["base"])
    destFile = os.path.join(args.output, matrix["base"] + "_variants.h")
    lines = [
        "#pragma once",
        "",
        f"// Generated by compile_shaders.py from {os.path.basename(inputFile)}.",
        "",
    ]

    for axisName in axisOrder:
        axisToken = getVariantMatrixToken(axisName)
        for value in matrix["axes"][axisName]:
            valueToken = getVariantMatrixToken(value["label"])
            lines.append(f"#define RTX_SHADER_VARIANT_MATRIX_{baseToken}_{axisToken}_{valueToken} {value['index']}")
        lines.append("")

    for variant in variants:
        lines.append(f"#include <rtx_shaders/{variant['name']}.h>")
    lines.append("")

    variantTypes = sorted(set([variant["type"] for variant in variants]))

    for axisName in axisOrder:
        axisToken = getVariantMatrixToken(axisName)
        axisIndex = axisOrder.index(axisName)

        for value in matrix["axes"][axisName]:
            valueToken = getVariantMatrixToken(value["label"])
            for variantType in variantTypes:
                variantTypeToken = getVariantMatrixToken(variantType)
                matchingVariants = [
                    variant for variant in variants
                    if variant["axisValues"][axisIndex] == value["index"] and variant["type"] == variantType
                ]

                if len(matchingVariants) == 0:
                    continue

                macroName = f"RTX_SHADER_VARIANT_MATRIX_{baseToken}_{axisToken}_{valueToken}_{variantTypeToken}"
                lines.append(f"#define {macroName}(X) \\")

                for i, variant in enumerate(matchingVariants):
                    axisValues = ", ".join([str(axisValue) for axisValue in variant["axisValues"]])
                    line = f"  X({axisValues}, {variant['name']})"
                    if i != len(matchingVariants) - 1:
                        line += " \\"
                    lines.append(line)

                lines.append("")

    contents = "\n".join(lines)
    if os.path.exists(destFile):
        with open(destFile, "r") as file:
            if file.read() == contents:
                return

    with open(destFile, "w") as file:
        file.write(contents)

def expandVariantMatrix(inputFile, lineno, inputType, matrix):
    axes = matrix["axes"]
    axisOrder = matrix["order"] if matrix["order"] is not None else list(axes.keys())

    if len(axisOrder) == 0:
        print(f'{inputFile}:{lineno}: variant matrix has no axes')
        return []

    if len(axisOrder) != len(set(axisOrder)):
        print(f'{inputFile}:{lineno}: variant matrix order contains a duplicate axis')
        return []

    for axisName in axisOrder:
        if axisName not in axes:
            print(f'{inputFile}:{lineno}: variant matrix order references unknown axis "{axisName}"')
            return []

    for axisName in axes:
        if axisName not in axisOrder:
            print(f'{inputFile}:{lineno}: variant matrix axis "{axisName}" is not present in the order')
            return []

    combinations = [([], None, list(matrix["common"]), [])]

    for axisName in axisOrder:
        nextCombinations = []
        for value in axes[axisName]:
            suffixName, suffixType = getVariantMatrixSuffixNameAndType(inputFile, lineno, value["suffix"])

            if suffixName is None:
                return []

            for nameParts, variantType, variantDefines, axisValues in combinations:
                if suffixType != "" and variantType is not None and suffixType != variantType:
                    print(f'{inputFile}:{lineno}: variant matrix generated conflicting shader types "{variantType}" and "{suffixType}"')
                    return []

                nextNameParts = list(nameParts)
                if suffixName != "":
                    nextNameParts.append(suffixName)

                nextVariantType = suffixType if suffixType != "" else variantType
                nextCombinations.append((nextNameParts, nextVariantType, variantDefines + value["defines"], axisValues + [value["index"]]))

        combinations = nextCombinations

    result = []
    variants = []
    for nameParts, variantType, defines, axisValues in combinations:
        if variantType is None:
            if len(inputType) == 0:
                print(f'{inputFile}:{lineno}: shader type not specified in matrix axis or in the file name')
                return []
            variantType = inputType

        variantName = matrix["base"]
        if len(nameParts) != 0:
            variantName += "_" + "_".join(nameParts)

        variants.append({
            "name": variantName,
            "type": variantType,
            "axisValues": axisValues,
        })
        result.append([variantName + variantType] + defines)

    writeVariantMatrixHeader(inputFile, matrix, axisOrder, variants)

    return result

# (base name, twin name, suffix) of every twin, for shader_twins.h.
shaderTwins = []

# Adds the twins of //!twin lines to a parsed variant list (see the format notes above).
def applyTwins(inputFile, result, twinSpecs):
    for suffix, define, names, lineno in twinSpecs:
        known = [os.path.splitext(variant[0])[0] for variant in result]
        selected = []
        for pattern in names:
            if pattern.startswith('!'):
                selected = [name for name in selected if not fnmatch.fnmatchcase(name, pattern[1:])]
                continue
            matches = [name for name in known if fnmatch.fnmatchcase(name, pattern) and name not in selected]
            if len(matches) == 0:
                print(f'{inputFile}:{lineno}: twin pattern "{pattern}" matches no variant')
                return False
            selected += matches
        for name in selected:
            variant = result[known.index(name)]
            variantName, variantType = os.path.splitext(variant[0])
            twinName = f'{variantName}_{suffix}'
            result.append([twinName + variantType] + variant[1:])
            variant.append(define)
            shaderTwins.append((variantName, twinName, suffix))
    return True

def parseShaderVariants(inputFile):
    result = []
    lineno = 0
    inputWithType = getShaderName(inputFile)
    inputName, inputType = os.path.splitext(inputWithType)
    endvariantsFound = False
    matrix = None
    twinSpecs = []
    with open(inputFile, "r") as file:
        for line in file:
            lineno += 1
            if line.startswith("//!variant-matrix"):
                if len(result) != 0 or matrix is not None:
                    print(f'{inputFile}:{lineno}: variant matrix must be the first variant declaration')
                    return []

                parts = line.split()
                if len(parts) != 2:
                    print(f'{inputFile}:{lineno}: invalid shader variant matrix specification')
                    return []

                matrix = {
                    "base": parts[1],
                    "common": [],
                    "axes": {},
                    "order": None,
                }

            elif line.startswith("//!variant"):
                if matrix is not None:
                    print(f'{inputFile}:{lineno}: explicit variants cannot be mixed with a variant matrix')
                    return []

                parts = line.split()
                if len(parts) < 2:
                    print(f'{inputFile}:{lineno}: invalid shader variant specification')
                    return []

                # Parse the variant name and see if it has a shader type override
                variantName, variantType = os.path.splitext(parts[1])
                if len(variantType) != 0:
                    variantWithType = parts[1]
                else:
                    if len(inputType) == 0:
                        print(f'{inputFile}:{lineno}: shader type not specified here or in the file name')
                        return []
                    variantWithType = variantName + inputType

                # Concatenate the variant name back with the defines
                result.append([variantWithType] + parts[2:])

            elif line.startswith("//!twin"):
                parts = line.split()
                if len(parts) < 4:
                    print(f'{inputFile}:{lineno}: invalid twin specification')
                    return []
                twinSpecs.append((parts[1], parts[2], parts[3:], lineno))

            elif line.startswith("//!>"):
                parts = line.split()
                if matrix is not None:
                    if len(parts) < 2:
                        continue

                    command = parts[1]
                    if command == "common":
                        matrix["common"] += parts[2:]
                    elif command == "axis":
                        if len(parts) < 4:
                            print(f'{inputFile}:{lineno}: invalid variant matrix axis declaration')
                            return []

                        axisName = parts[2]
                        suffix = parts[3]
                        if axisName not in matrix["axes"]:
                            matrix["axes"][axisName] = []

                        suffixName, _ = getVariantMatrixSuffixNameAndType(inputFile, lineno, suffix)
                        if suffixName is None:
                            return []

                        label = "none" if suffix == "-" else suffixName
                        matrix["axes"][axisName].append({
                            "suffix": suffix,
                            "defines": parts[4:],
                            "label": label,
                            "index": len(matrix["axes"][axisName]),
                        })
                    elif command == "order":
                        matrix["order"] = parts[2:]
                    else:
                        print(f'{inputFile}:{lineno}: unknown variant matrix command "{command}"')
                        return []

                    continue

                if len(result) == 0:
                    print(f'{inputFile}:{lineno}: variant continuation must follow a declaration')
                    return []

                if len(parts) > 1:
                    # Append the declarations found on this line to the previous variant
                    result[-1] += parts[1:]

            elif line.startswith("//!end-variants"):
                endvariantsFound = True
                if matrix is not None:
                    result = expandVariantMatrix(inputFile, lineno, inputType, matrix)
                if not applyTwins(inputFile, result, twinSpecs):
                    return []
                break

            elif (line.startswith("//!") or line.startswith("//>")) and len(result) != 0:
                print(f'{inputFile}:{lineno}: warning: this looks like a variant declaration but is not one')

    if matrix is not None:
        if not endvariantsFound:
            print(f'{inputFile}:{lineno}: no !end-variants found in the file')
        return result
    elif len(result) == 0:
        result = [[inputWithType]]
    elif not endvariantsFound:
        # If there are any !variant declarations, there must be an !endvariants statement somewhere
        print(f'{inputFile}:{lineno}: no !end-variants found in the file')
        return []
    return result

# With -object, the SPIR-V of every Slang variant goes into one COFF object (x64), and each variant's header declares
# its array instead of holding it as a hex initializer. The C++ compiler then never parses the shader data, which was
# hundreds of MB per pass .cpp, and a shader edit changes a header only when its size changes. The header keeps the
# array's name as a reference, so sizeof() and the names the shader macros take from it stay as they were.
# Both files are rewritten only when their contents change, which with ninja's restat keeps no-op builds no-ops.
slangVariants = []

def writeIfChanged(path, data):
    try:
        with open(path, 'rb') as f:
            if f.read() == data:
                return False
    except OSError:
        pass
    tmp = path + '.tmp'
    with open(tmp, 'wb') as f:
        f.write(data)
    os.replace(tmp, path)
    return True

def symbolName(variantName):
    return 'remix_spv_' + variantName

def buildCoffObject(blobs):
    # blobs: list of (symbol, data). Identical data shares one copy.
    alignment = 16
    section = bytearray()
    offsets = {}
    symbols = []
    for symbol, data in blobs:
        offset = offsets.get(data)
        if offset is None:
            section += b'\0' * ((-len(section)) % alignment)
            offset = len(section)
            offsets[data] = offset
            section += data
        symbols.append((symbol, offset))

    headerSize = 20
    sectionHeaderSize = 40
    rawOffset = headerSize + sectionHeaderSize
    symbolTableOffset = rawOffset + len(section)

    strings = bytearray()
    symbolTable = bytearray()
    for symbol, offset in symbols:
        name = symbol.encode()
        if len(name) <= 8:
            nameField = name.ljust(8, b'\0')
        else:
            nameField = struct.pack('<II', 0, 4 + len(strings))
            strings += name + b'\0'
        # Value, section number 1, type 0, storage class IMAGE_SYM_CLASS_EXTERNAL, no aux records.
        symbolTable += nameField + struct.pack('<IhHBB', offset, 1, 0, 2, 0)

    IMAGE_FILE_MACHINE_AMD64 = 0x8664
    # IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_ALIGN_16BYTES | IMAGE_SCN_MEM_READ
    characteristics = 0x00000040 | 0x00500000 | 0x40000000
    out = bytearray()
    out += struct.pack('<HHIIIHH', IMAGE_FILE_MACHINE_AMD64, 1, 0, symbolTableOffset, len(symbols), 0, 0)
    out += struct.pack('<8sIIIIIIHHI', b'.rdata', 0, 0, len(section), rawOffset, 0, 0, 0, 0, characteristics)
    out += section
    out += symbolTable
    out += struct.pack('<I', 4 + len(strings)) + strings
    return bytes(out)

def writeShaderObject():
    blobs = []
    headersWritten = 0
    for variantName, spvFile, headerFile in slangVariants:
        with open(spvFile, 'rb') as f:
            data = f.read()
        length = len(data)
        data += b'\0' * ((-length) % 4)
        words = len(data) // 4
        symbol = symbolName(variantName)
        blobs.append((symbol, data))
        header = (f'#pragma once\n\n'
                  f'// Generated by compile_shaders.py. The SPIR-V is in the shader object.\n'
                  f'extern "C" const uint32_t {symbol}[{words}];\n'
                  f'static const uint32_t (&{variantName})[{words}] = {symbol};\n'
                  f'const size_t {variantName}_sizeInBytes = {length};\n')
        if writeIfChanged(headerFile, header.encode()):
            headersWritten += 1
    objectChanged = writeIfChanged(args.object, buildCoffObject(blobs))
    print(f'shader object: {len(blobs)} variants, {"rewritten" if objectChanged else "unchanged"}, {headersWritten} headers rewritten')

tasks = []

for root, dirs, files in os.walk(args.input):
    for name in files:
        task = None
        inputFile = os.path.join(root, name)
        if name.endswith(".comp") \
        or name.endswith(".vert") \
        or name.endswith(".geom") \
        or name.endswith(".frag") \
        or name.endswith(".rgen") \
        or name.endswith(".rchit") \
        or name.endswith(".rahit") \
        or name.endswith(".rmiss") \
        or name.endswith(".rint"):
            task = createGlslangTask(inputFile)
            if task.needsBuild():
                tasks.append(task)

        elif name.endswith(".slang"):
            variants = parseShaderVariants(inputFile)

            if len(variants) == 0:
                # Couldn't parse the variant specifications, exit with an error code
                sys.exit(2)

            # Create tasks for each variant
            for variantSpec in variants:
                task = createSlangTask(inputFile, variantSpec)
                if task.needsBuild():
                    if shaderCache is not None and not args.force and shaderCache.restore(task):
                        task.fromCache = True
                        task.commands = [task.headerCommand] if task.headerCommand else []
                    tasks.append(task)

def expectedTime(task):
    if task.fromCache:
        return 0.0
    # Variants never timed go first, since a new heavy variant is the worst one to start last.
    return lastTaskTimes.get(task.getName(), 1e6)

tasks.sort(key = expectedTime, reverse = True)
tasks = [t for t in tasks if len(t.commands)]

if len(tasks):
    threads = []
    threadCount = (args.jobs or defaultShaderJobs()) if args.parallel else 1
    for i in range(threadCount):
        thread = threading.Thread(target = runTasks, args = (tasks,))
        thread.start()
        threads.append(thread)
        
    for thread in threads:
        thread.join()

if shaderCache is not None:
    print(f'shader cache: {shaderCache.hits} restored, {shaderCache.stores} stored ({shaderCache.root})')
    shaderCache.prune()

if len(taskTimes):
    lastTaskTimes.update(taskTimes)
    try:
        with open(taskTimesFile, 'w') as f:
            json.dump(lastTaskTimes, f, indent = 0, sort_keys = True)
    except OSError:
        pass

if terminate:
    sys.exit(1)

# The twin list, rewritten only when it changes so the C++ that includes it does not rebuild.
# With SHADER_TWIN_INCLUDES defined it includes the twins' headers, otherwise it expands SHADER_TWIN once per twin.
twinLines = ['// Generated by compile_shaders.py from the //!twin lines of the shader sources.', '#ifdef SHADER_TWIN_INCLUDES']
for baseName, twinName, suffix in sorted(shaderTwins):
    twinLines.append(f'#include <rtx_shaders/{twinName}.h>')
twinLines.append('#else')
for baseName, twinName, suffix in sorted(shaderTwins):
    twinLines.append(f'SHADER_TWIN({suffix}, {baseName}, {twinName})')
twinLines.append('#endif')
twinText = '\n'.join(twinLines) + '\n'
twinHeader = os.path.join(args.output, 'shader_twins.h')
if not os.path.exists(twinHeader) or open(twinHeader).read() != twinText:
    with open(twinHeader, 'w') as twinFile:
        twinFile.write(twinText)

# The twins are ordinary entries of slangVariants (applyTwins adds them to the variant list), so the object holds a
# symbol for each and each twin header declares it like any other variant: shader_twins.h's includes and sizeof(twin)
# in kShaderTwins work unchanged.
if args.object and not args.binary:
    writeShaderObject()

with open(os.path.join(os.path.dirname(args.output), '_built_shaders.txt'), 'w') as marker:
    marker.write('Shaders built successfully.\n')
