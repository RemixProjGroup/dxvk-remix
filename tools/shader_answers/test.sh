#!/usr/bin/env bash
# Builds shader_answers and checks its answers for a shader it must understand, one it cannot, and damaged files.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
work="$(mktemp -d)"; trap 'rm -r "$work"' EXIT
bash "$here/build.sh" "$work/shader_answers" > /dev/null
python3 - "$work" <<'PY'
import json, struct, subprocess, sys
work = sys.argv[1]
def ask(data):
    open(f"{work}/s.bin", "wb").write(data)
    r = subprocess.run([f"{work}/shader_answers", f"{work}/s.bin"], capture_output=True, text=True)
    return r.returncode, r.stdout, r.stderr
def shader(*tokens, head=0xFFFF0200, end=0xFFFF):
    code = struct.pack(f"<{len(tokens) + 2}I", head, *tokens, end)
    return struct.pack("<I", len(code)) + code
# ps_2_0: dcl t0.xy, dcl v0, dcl_2d s0, texld r0, t0, s0, mul r0, r0, v0, mov oC0, r0
dcl = (0x0200001F, 0x80000000, 0xB0030000, 0x0200001F, 0x80000000, 0x900F0000, 0x0200001F, 0x90000000, 0xA00F0800)
tinted = shader(*dcl, 0x03000042, 0x800F0000, 0xB0E40000, 0xA0E40800, 0x03000005, 0x800F0000, 0x80E40000, 0x90E40000, 0x02000001, 0x800F0800, 0x80E40000)
# The same with dp3 r0, r0, v0: no product of texture and tint.
grey = shader(*dcl, 0x03000042, 0x800F0000, 0xB0E40000, 0xA0E40800, 0x03000008, 0x800F0000, 0x80E40000, 0x90E40000, 0x02000001, 0x800F0800, 0x80E40000)
# The first one with dsx r0, r0 between, which depends on the pixels beside it.
slope = shader(*dcl, 0x03000042, 0x800F0000, 0xB0E40000, 0xA0E40800, 0x0200005B, 0x800F0000, 0x80E40000, 0x03000005, 0x800F0000, 0x80E40000, 0x90E40000,
               0x02000001, 0x800F0800, 0x80E40000)
# Two paints with a weight each: texld r0, t0, s0, texld r1, t0, s1, mul r0, r0, v0.x, mad r0, r1, v0.y, r0, mov oC0, r0
mixed = shader(*dcl, 0x0200001F, 0x90000000, 0xA00F0801, 0x03000042, 0x800F0000, 0xB0E40000, 0xA0E40800, 0x03000042, 0x800F0001, 0xB0E40000, 0xA0E40801,
               0x03000005, 0x800F0000, 0x80E40000, 0x90000000, 0x04000004, 0x800F0000, 0x80E40001, 0x90550000, 0x80E40000, 0x02000001, 0x800F0800, 0x80E40000)
bad = []
code, out, err = ask(tinted + grey + shader(head=0xFFFE0200) + slope + mixed)
rows = [json.loads(x) for x in out.splitlines()]
if code != 0 or len(rows) != 5:
    bad.append(f"five shaders: exit {code}, {len(rows)} answers {err}")
else:
    base = rows[0]["base"]
    if not base or base["sampler"] != 0 or not base["vertex_color"]:
        bad.append(f"texture times vertex colour: {rows[0]}")
    # What some(3) in shader_answers.cpp gives, for texel 0 and input 0.
    if not rows[0]["runs"] or max(abs(a - b * b) for a, b in zip(rows[0]["runs"], (0.33, 0.555, 0.705, 0.753))) > 1e-4:
        bad.append(f"running it: {rows[0]['runs']}")
    if not rows[0]["supported"] or rows[3]["supported"] or rows[3]["runs"]:
        bad.append(f"what it can follow: {rows[0]} {rows[3]}")
    if rows[0]["vertex_use"] != {"evaluated": True, "color": 1, "alpha": 1}:
        bad.append(f"the vertex colour it uses: {rows[0]['vertex_use']}")
    if rows[1]["vertex_use"]["color"] or rows[1]["vertex_use"]["alpha"]:
        bad.append(f"no input tints a dot product: {rows[1]['vertex_use']}")
    if rows[1]["base"]:
        bad.append(f"a dot product is no tint: {rows[1]}")
    if (rows[0]["paints"], rows[0]["vertex_weighted"]) != (1, 0) or (rows[4]["paints"], rows[4]["vertex_weighted"]) != (3, 3):
        bad.append(f"two paints with a weight each: {rows[0]} {rows[4]}")
    if rows[2].get("skipped") != "not a pixel shader":
        bad.append(f"a vertex shader: {rows[2]}")
for name, data in {"empty": b"", "cut short": tinted[:-8], "nonsense": b"hello, this is no shader file"}.items():
    code, out, err = ask(data)
    if code != 2 or "shader_answers:" not in err:
        bad.append(f"{name} file: exit {code} {err}")
code, out, err = ask(shader(*dcl, end=0x02000001))
if code != 0 or "no end token" not in out:
    bad.append(f"no end token: exit {code} {out} {err}")
print("\n".join("FAIL  " + x for x in bad) or "shader_answers: all checks passed")
sys.exit(bool(bad))
PY
