#!/usr/bin/env python3
"""Runs each unit test that crashed again under cdb and prints where it crashed.

A test that crashes (an access violation, a fail-fast or a stack overflow) prints nothing about where it stopped, so
meson's log only shows the exit code. This script reads meson's testlog.json, starts every crashed test again under
the Windows console debugger with the same arguments, environment and working directory, and prints the exception,
the registers, the code around the faulting instruction and the call stack with source lines. The PDBs in the build
folder give the names.

Usage: python scripts/ci/show_crashed_tests.py <build dir> [<path of cdb.exe>]
Always exits 0: it only adds information to a run that has already failed.
"""

import json
import os
import subprocess
import sys

DEFAULT_CDB = r"C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\cdb.exe"

# NTSTATUS codes start at 0xC0000000. A normal failure exits with a small code (1, or -1 seen as 0xFFFFFFFF).
CRASH_MIN = 0xC0000000
CRASH_MAX = 0xCFFFFFFF


def crashed_tests(build_dir):
    path = os.path.join(build_dir, "meson-logs", "testlog.json")
    tests = []
    with open(path, encoding="utf-8") as log:
        for line in log:
            line = line.strip()
            if not line:
                continue
            entry = json.loads(line)
            code = entry.get("returncode")
            if isinstance(code, int) and CRASH_MIN <= (code & 0xFFFFFFFF) <= CRASH_MAX:
                tests.append(entry)
    return tests


def symbol_path(build_dir):
    """Returns the Microsoft symbol server and every build folder that holds a PDB.

    The tests load copies of the runtime's DLLs that were installed next to them without their PDBs, so the debugger
    finds those PDBs only through this path.
    """
    folders = []
    for root, dirs, files in os.walk(build_dir):
        dirs[:] = [d for d in dirs if d not in ("meson-private", "meson-logs")]
        if any(f.lower().endswith(".pdb") for f in files):
            folders.append(root)
    return ";".join(["srv*"] + folders)


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 0
    build_dir = os.path.abspath(sys.argv[1])
    cdb = sys.argv[2] if len(sys.argv) > 2 else DEFAULT_CDB
    if not os.path.isfile(cdb):
        print(f"cdb not found at {cdb}; no stacks.")
        return 0

    tests = crashed_tests(build_dir)
    if not tests:
        print("No test crashed.")
        return 0

    sympath = symbol_path(build_dir)
    for entry in tests:
        name = entry.get("name", "?")
        command = entry.get("command") or []
        env = dict(os.environ)
        env.update(entry.get("env") or {})
        print(f"::group::Where {name} crashed (exit code 0x{entry['returncode'] & 0xFFFFFFFF:08X})", flush=True)
        # Without -g, cdb stops at the initial breakpoint and runs the command list: g runs the test until it stops on
        # the exception, then the exception, the registers, the code around the faulting instruction and the stack
        # are printed.
        commands = "g; .lastevent; r; ub @rip L10; u @rip L4; kpn 40; q"
        cdb_args = [cdb, "-lines", "-y", sympath, "-c", commands] + command
        try:
            result = subprocess.run(cdb_args, cwd=build_dir, env=env, capture_output=True, text=True,
                                    errors="replace", timeout=300)
            output = result.stdout + result.stderr
        except subprocess.TimeoutExpired as error:
            output = f"cdb timed out.\n{error.stdout or ''}"
        print(output[-20000:], flush=True)
        print("::endgroup::", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
