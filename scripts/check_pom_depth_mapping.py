#!/usr/bin/env python3
"""Offline check: how each displacement mode maps a material's depth to world depth.

It rebuilds, in plain Python, the frame and the UV offsets the shaders use, then measures the world depth the
march actually reaches: the UV offset at full depth, divided by the UV a straight view ray travels per world unit
of depth below the surface.

  RaymarchPOM / QuadtreePOM (opaque_surface_material_interaction.slangh, pomCalculateTexcoord):
      uvOffset = v.xy / v.z * H
  SCCR layer 1 (pom_sccr.slangh, sccrViewRayScaled):
      uvOffset = v.xy / v.z * H * depthScale,
      depthScale = clamp(R / L, 1 / M, M) with world-unit depth on, 1 with it off (surface_interaction_sccr.slangh,
      sccrDepthScale; M = cb.pomSccrMaxDepthScale, 1 when off)
  SCCR shell (sccr_shell_march.slangh): D = H * R, one depth per material.

v is the view direction in the parallax frame (rawTangent, rawBitangent, normal), where rawTangent = dP/du / L and
rawBitangent = dP/dv / L, L = max(|dP/du|, |dP/dv|) (math.slangh genTangSpace). H = (|displaceIn| + displaceOut)
after rtx.displacement.displacementFactor / In / Out. R = rtx.displacement.referenceWorldUnitsPerUv.

Expected: every stock mode and SCCR with world-unit depth off give D = H * L, whatever the view angle, UV rotation
or UV anisotropy; SCCR with world-unit depth on gives H * L * clamp(R / L, 1/4, 4).

Run: python3 scripts/check_pom_depth_mapping.py   (exit status 1 on a mismatch)
"""

import math
import sys


def sub(a, b):
    return [a[i] - b[i] for i in range(3)]


def add(a, b):
    return [a[i] + b[i] for i in range(3)]


def scale(a, s):
    return [x * s for x in a]


def dot(a, b):
    return sum(a[i] * b[i] for i in range(3))


def cross(a, b):
    return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]


def length(a):
    return math.sqrt(dot(a, a))


def normalize(a):
    return scale(a, 1.0 / length(a))


def solve3(cols, v):
    """Coefficients c with c0 cols[0] + c1 cols[1] + c2 cols[2] = v (Cramer's rule)."""
    det = dot(cols[0], cross(cols[1], cols[2]))
    c0 = dot(v, cross(cols[1], cols[2])) / det
    c1 = dot(cols[0], cross(v, cols[2])) / det
    c2 = dot(cols[0], cross(cols[1], v)) / det
    return [c0, c1, c2]


def gen_tang_space(positions, uvs):
    """dP/du, dP/dv and the scale L genTangSpace divides them by."""
    dp1, dp2 = sub(positions[1], positions[0]), sub(positions[2], positions[0])
    duv1 = [uvs[1][0] - uvs[0][0], uvs[1][1] - uvs[0][1]]
    duv2 = [uvs[2][0] - uvs[0][0], uvs[2][1] - uvs[0][1]]
    det = duv1[0] * duv2[1] - duv2[0] * duv1[1]
    dpdu = scale(sub(scale(dp1, duv2[1]), scale(dp2, duv1[1])), 1.0 / det)
    dpdv = scale(sub(scale(dp2, duv1[0]), scale(dp1, duv2[0])), 1.0 / det)
    big = max(length(dpdu), length(dpdv))
    return dpdu, dpdv, big


def sccr_depth_scale(uv_to_world, reference, max_scale, world_unit_depth):
    if not world_unit_depth or reference <= 0.0 or uv_to_world <= 0.0:
        return 1.0
    return min(max(reference / uv_to_world, 1.0 / max_scale), max_scale)


def world_depth(positions, uvs, view_world, uv_offset_fn):
    """World depth below the mesh plane that the mode's full-depth UV offset corresponds to."""
    dpdu, dpdv, big = gen_tang_space(positions, uvs)
    normal = normalize(cross(dpdu, dpdv))
    raw_t, raw_b = scale(dpdu, 1.0 / big), scale(dpdv, 1.0 / big)
    # worldToTexture = inverse(transpose(mat3(rawTangent, rawBitangent, normal))): coefficients in that frame.
    v = normalize(solve3([raw_t, raw_b, normal], view_world))
    uv_offset = uv_offset_fn(v, big)
    # Ground truth: the view ray (towards the camera is view_world, so the ray goes along -view_world) descends one world
    # unit of depth per 1 / |dot(view, n)| along the ray, moving laterally; express the lateral move in UV.
    d = scale(view_world, -1.0 / abs(dot(view_world, normal)))  # one unit of depth below the plane
    lateral = sub(d, scale(normal, dot(d, normal)))
    duv = solve3([dpdu, dpdv, normal], lateral)[:2]
    uv_per_depth = math.hypot(duv[0], duv[1])
    return math.hypot(uv_offset[0], uv_offset[1]) / uv_per_depth, big


def main():
    reference = 256.0
    max_scale = 4.0
    height = 0.05  # a typical host displacement factor (displace in 0.05, out 0)
    failures = 0

    cases = []
    for world_per_repeat in (32.0, 64.0, 128.0, 256.0, 512.0, 1024.0, 4096.0):
        for aniso in (1.0, 0.5, 2.0):
            for rotation in (0.0, 0.7):
                for tilt in (0.0, 0.4):
                    cases.append((world_per_repeat, aniso, rotation, tilt))
    views = [normalize(v) for v in ([0.3, 0.2, 1.0], [2.0, -1.0, 0.7], [-0.1, 3.0, 0.4])]

    print(f"H = {height}, referenceWorldUnitsPerUv = {reference}, maxWorldUnitDepthScale = {max_scale}")
    print(f"{'L':>8} {'stock D':>10} {'H*L':>10} {'SCCR off':>10} {'SCCR on':>10} {'on/stock':>9}")
    seen = set()
    for world_per_repeat, aniso, rotation, tilt in cases:
        # A triangle in a tilted plane, with UVs at world_per_repeat (u) and world_per_repeat * aniso (v) per repeat,
        # rotated in UV.
        ax = [math.cos(tilt), 0.0, math.sin(tilt)]
        ay = [0.0, 1.0, 0.0]
        nrm = cross(ax, ay)
        positions = [[0.0, 0.0, 0.0], add(scale(ax, 100.0), scale(ay, 10.0)), add(scale(ax, 30.0), scale(ay, 90.0))]
        uvs = []
        for p in positions:
            x, y = dot(p, ax), dot(p, ay)
            u, v = x / world_per_repeat, y / (world_per_repeat * aniso)
            uvs.append([u * math.cos(rotation) - v * math.sin(rotation), u * math.sin(rotation) + v * math.cos(rotation)])
        for view in views:
            # Keep the view above the plane.
            if dot(view, nrm) < 0.0:
                view = scale(view, -1.0)

            def stock(v, big):
                return [v[0] / v[2] * height, v[1] / v[2] * height]

            def sccr(on):
                def fn(v, big):
                    s = sccr_depth_scale(big, reference, max_scale, on)
                    return [-v[0] / v[2] * height * s, -v[1] / v[2] * height * s]
                return fn

            d_stock, big = world_depth(positions, uvs, view, stock)
            d_off, _ = world_depth(positions, uvs, view, sccr(False))
            d_on, _ = world_depth(positions, uvs, view, sccr(True))
            expected = height * big
            expected_on = expected * min(max(reference / big, 1.0 / max_scale), max_scale)
            for name, got, want in (("stock", d_stock, expected), ("SCCR off", d_off, expected),
                                    ("SCCR on", d_on, expected_on)):
                if abs(got - want) > 1e-6 * max(1.0, want):
                    failures += 1
                    print(f"MISMATCH {name}: L={big:.2f} aniso={aniso} rot={rotation} tilt={tilt}: {got} != {want}")
            key = round(big, 3)
            if key not in seen:
                seen.add(key)
                print(f"{big:8.1f} {d_stock:10.3f} {expected:10.3f} {d_off:10.3f} {d_on:10.3f} {d_on / d_stock:9.3f}")

    print("SCCR shell: D = H * R =", height * reference, "for every triangle (one depth per material).")
    if failures:
        print(f"{failures} mismatches")
        return 1
    print("OK: stock modes and SCCR with world-unit depth off give D = H * L; world-unit depth on gives "
          "H * L * clamp(R / L, 1/4, 4).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
