"""Builds and installs NUMOS's compute shaders for the runtime (submodules/numos).

  build:   numos_shaders.py build <numos dir> <slangc> <spirv out dir> <stamp file> [--depfile <depfile out>]
  install: numos_shaders.py install <numos dir> <spirv dir> <destination dir>

build compiles every NUMOS pass with Remix's slangc through NUMOS's own tools/build_shaders.py, then
checks the result against the pass table compiled into the library (src/generated/passes.inc): the
runtime refuses any SPIR-V whose hash differs from the table, so a mismatch fails the build here
instead of leaving a black sky at run time.

With --depfile, build also writes a Makefile-style depfile for the stamp file. It lists every file
under NUMOS's shaders/ (the passes and everything they can include), the NUMOS tools, the committed
pass table, this script and slangc, plus the shader directories themselves so that an added or
removed file also re-runs the build. Ninja then re-runs the build after any NUMOS shader edit, not
only after one that also changes the committed pass table.

install copies the SPIR-V to <destination>/numos/spirv and the night sky data to
<destination>/numos/nightsky, where the runtime loads them from beside d3d9.dll. It also copies
NUMOS's license and notices to <destination>/numos, which its licenses require with the binaries,
and fails if one of them is missing.
"""
import argparse
import pathlib
import shutil
import subprocess
import sys


def depfile_path(path):
    """One path for a depfile: forward slashes, and spaces, '#' and '$' escaped as Ninja reads them."""
    return (pathlib.Path(path).absolute().as_posix()
            .replace('$', '$$').replace(' ', '\\ ').replace('#', '\\#'))


def write_depfile(depfile, stamp, numos, programs):
    """Writes <stamp>: <inputs> for every file the NUMOS shader build reads."""
    shaders = numos / 'shaders'
    inputs = [p for p in sorted(shaders.rglob('*')) if '__pycache__' not in p.parts]
    inputs.insert(0, shaders)
    inputs += sorted((numos / 'tools').glob('*.py'))
    inputs += [numos / 'src' / 'generated' / 'passes.inc', pathlib.Path(__file__)]
    inputs += [p for p in programs if p]
    # The target is the stamp exactly as the build system named it, so Ninja matches it to the output.
    lines = [pathlib.PurePath(stamp).as_posix().replace(' ', '\\ ') + ': \\']
    lines += ['  ' + depfile_path(p) + ' \\' for p in inputs if p.exists()]
    lines[-1] = lines[-1][:-2]
    pathlib.Path(depfile).write_text('\n'.join(lines) + '\n', encoding='utf-8')


def build(numos, slangc, out, stamp, depfile=None):
    tools = numos / 'tools'
    subprocess.run([sys.executable, str(tools / 'build_shaders.py'), '--slangc', str(slangc), '--out', str(out),
                    '--jobs', '4'], check=True)
    subprocess.run([sys.executable, str(tools / 'gen_pass_table.py'), '--spirv', str(out),
                    '--out', str(numos / 'src' / 'generated' / 'passes.inc'), '--check'], check=True)
    pathlib.Path(stamp).write_text('\n'.join(sorted(p.name for p in out.glob('*.spv'))) + '\n')
    if depfile:
        write_depfile(depfile, stamp, numos, [slangc])


def install(numos, spirv, dest):
    for src, sub, pattern in ((spirv, 'spirv', '*.spv'), (numos / 'assets' / 'nightsky', 'nightsky', '*')):
        dst = dest / 'numos' / sub
        dst.mkdir(parents=True, exist_ok=True)
        for f in src.glob(pattern):
            if f.is_file():
                shutil.copy2(f, dst / f.name)
    for name in ('LICENSE', 'NOTICE', 'THIRD_PARTY_NOTICES.md'):
        shutil.copy2(numos / name, dest / 'numos' / name)
    shutil.copytree(numos / 'licenses', dest / 'numos' / 'licenses', dirs_exist_ok=True)


def main():
    mode, numos = sys.argv[1], pathlib.Path(sys.argv[2])
    if mode == 'build':
        ap = argparse.ArgumentParser(prog='numos_shaders.py build')
        ap.add_argument('slangc', type=pathlib.Path)
        ap.add_argument('out', type=pathlib.Path)
        ap.add_argument('stamp')
        ap.add_argument('--depfile', type=pathlib.Path)
        a = ap.parse_args(sys.argv[3:])
        build(numos, a.slangc, a.out, a.stamp, a.depfile)
    elif mode == 'install':
        install(numos, pathlib.Path(sys.argv[3]), pathlib.Path(sys.argv[4]))
    else:
        sys.exit(f'unknown mode {mode}')


if __name__ == '__main__':
    main()
