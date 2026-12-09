#!/usr/bin/env python3
"""Generates the GGX split-sum energy table of the energy-conserving opaque BSDF (rtx.opaqueMaterial.energyConservingBsdf).

The table holds (A, B) over (n.v, perceptual roughness) for the opaque material's specular lobe: anisotropic GGX
evaluated isotropically, height-correlated Smith masking-shadowing, Schlick Fresnel with an explicit f90. The lobe's
directional albedo for a view angle is then

  E_spec(F0, f90) = F0 * A + f90 * B,    E = A + B (the albedo of a white lobe, F = 1).

One table serves the multiple-scattering factor (Turquin 2019: 1 + F0 * (1 - E) / E), the diffuse scale 1 - E_spec,
the lobe probabilities and the denoisers' specular albedo guide.

The grid includes both ends: entry (i, j) holds n.v = i / (N - 1) and perceptual roughness = j / (N - 1), and the
shader interpolates bilinearly. The n.v = 0 entries are integrated at n.v = 0.001. alpha = perceptual roughness squared, clamped to the
material minimum roughness as calcRoughness does. Each entry is integrated with GGX visible-normal sampling
(Heitz 2018): the estimator of the white lobe's albedo is G2 / G1(v), so the variance is low.

Usage:
  gen_bsdf_energy_table.py [--samples N] [--out <slangh>] [--json <json>]
Without --out it prints the table's maximum change against the checked-in header (a check that the data is current).
"""
import argparse
import json
import os
import sys

import numpy as np

SIZE = 32
MATERIAL_MINIMUM_ROUGHNESS = 0.0001  # materialMinimumRoughness in shared_constants.h, applied to alpha
HEADER = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "dxvk", "shaders", "rtx", "utility",
                      "bsdf_energy_table.slangh")


MIN_N_DOT_V = 0.001


def grid(n=SIZE):
    return np.arange(n) / (n - 1.0)


def smith_lambda(alpha, cos_theta):
    cos2 = np.clip(cos_theta * cos_theta, 1e-12, 1.0)
    tan2 = (1.0 - cos2) / cos2
    return 0.5 * (-1.0 + np.sqrt(1.0 + alpha * alpha * tan2))


def sample_vndf(v, alpha, u1, u2):
    """Heitz 2018, isotropic. v: (3,) view vector in tangent space with v.z > 0."""
    vh = np.array([alpha * v[0], alpha * v[1], v[2]])
    vh /= np.linalg.norm(vh)
    lensq = vh[0] ** 2 + vh[1] ** 2
    t1 = np.array([-vh[1], vh[0], 0.0]) / np.sqrt(lensq) if lensq > 0 else np.array([1.0, 0.0, 0.0])
    t2 = np.cross(vh, t1)
    r = np.sqrt(u1)
    phi = 2.0 * np.pi * u2
    p1 = r * np.cos(phi)
    p2 = r * np.sin(phi)
    s = 0.5 * (1.0 + vh[2])
    p2 = (1.0 - s) * np.sqrt(np.maximum(0.0, 1.0 - p1 * p1)) + s * p2
    p3 = np.sqrt(np.maximum(0.0, 1.0 - p1 * p1 - p2 * p2))
    nh = p1[:, None] * t1 + p2[:, None] * t2 + p3[:, None] * vh
    ne = np.stack([alpha * nh[:, 0], alpha * nh[:, 1], np.maximum(0.0, nh[:, 2])], 1)
    return ne / np.linalg.norm(ne, axis=1)[:, None]


def split_sum(mu, perceptual_roughness, samples, rng):
    """(A, B) of the height-correlated GGX lobe with Schlick Fresnel, by visible-normal sampling."""
    alpha = max(perceptual_roughness * perceptual_roughness, MATERIAL_MINIMUM_ROUGHNESS)
    v = np.array([np.sqrt(1.0 - mu * mu), 0.0, mu])
    # Stratified uniforms (a jittered grid) for a smoother table.
    k = int(np.sqrt(samples))
    gi, gj = np.meshgrid(np.arange(k), np.arange(k), indexing="ij")
    u1 = ((gi.ravel() + rng.random(k * k)) / k)
    u2 = ((gj.ravel() + rng.random(k * k)) / k)
    h = sample_vndf(v, alpha, u1, u2)
    vh = h @ v
    l = 2.0 * vh[:, None] * h - v
    nl = l[:, 2]
    lam_v = smith_lambda(alpha, mu)
    lam_l = smith_lambda(alpha, nl)
    g2_over_g1 = np.where(nl > 0.0, (1.0 + lam_v) / (1.0 + lam_v + lam_l), 0.0)
    w = (1.0 - np.clip(vh, 0.0, 1.0)) ** 5
    return float(np.mean(g2_over_g1 * (1.0 - w))), float(np.mean(g2_over_g1 * w))


def generate(samples=65536, seed=1):
    rng = np.random.default_rng(seed)
    table = np.zeros((SIZE, SIZE, 2))
    for j, pr in enumerate(grid()):
        for i, mu in enumerate(np.maximum(grid(), MIN_N_DOT_V)):
            table[j, i] = split_sum(mu, pr, samples, rng)
    return table  # [roughness][n.v][A, B]


def lookup(table, mu, perceptual_roughness):
    """Mirror of bsdfEnergyTableLookup (bilinear, clamped to the grid)."""
    def coord(x):
        c = np.clip(x * (SIZE - 1.0), 0.0, SIZE - 1.0)
        i0 = int(np.floor(c))
        i1 = min(i0 + 1, SIZE - 1)
        return i0, i1, c - i0
    i0, i1, fx = coord(mu)
    j0, j1, fy = coord(perceptual_roughness)
    top = table[j0, i0] * (1 - fx) + table[j0, i1] * fx
    bottom = table[j1, i0] * (1 - fx) + table[j1, i1] * fx
    return top * (1 - fy) + bottom * fy


def pack_half2(a, b):
    ha = np.array(a, dtype=np.float16).view(np.uint16)
    hb = np.array(b, dtype=np.float16).view(np.uint16)
    return int(ha) | (int(hb) << 16)


def unpack_table_from_header(path):
    words = []
    with open(path) as f:
        inside = False
        for line in f:
            if "bsdfGgxSplitSumTable" in line and "{" in line:
                inside = True
                continue
            if inside:
                if "}" in line:
                    break
                words += [int(w, 16) for w in line.replace(",", " ").split()]
    arr = np.array(words, dtype=np.uint32)
    a = (arr & 0xFFFF).astype(np.uint16).view(np.float16).astype(np.float64)
    b = (arr >> 16).astype(np.uint16).view(np.float16).astype(np.float64)
    return np.stack([a, b], 1).reshape(SIZE, SIZE, 2)


def write_header(table, path, samples):
    lines = [
        "// Generated by scripts/gen_bsdf_energy_table.py; do not edit by hand.",
        "// GGX split-sum table (A, B) of the opaque specular lobe (height-correlated Smith GGX, Schlick Fresnel),",
        "// %dx%d entries over (n.v, perceptual roughness), at i / %d on both axes, %d visible-normal samples each." % (
            SIZE, SIZE, SIZE - 1, samples),
        "// Directional albedo of the lobe: E_spec = F0 * A + f90 * B. Each word packs A (low half) and B (high half) as",
        "// float16; the index is roughnessIndex * %d + nDotVIndex." % SIZE,
        "#pragma once",
        "",
        "#define BSDF_ENERGY_TABLE_SIZE %d" % SIZE,
        "",
        "static const uint bsdfGgxSplitSumTable[%d] = {" % (SIZE * SIZE),
    ]
    for j in range(SIZE):
        words = ["0x%08x" % pack_half2(table[j, i, 0], table[j, i, 1]) for i in range(SIZE)]
        for k in range(0, SIZE, 8):
            lines.append("  " + ", ".join(words[k:k + 8]) + ",")
    lines += ["};", ""]
    with open(path, "w", newline="\n") as f:
        f.write("\n".join(lines))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--samples", type=int, default=65536)
    ap.add_argument("--out", help="write the Slang header here")
    ap.add_argument("--json", help="also write the float table as JSON")
    args = ap.parse_args()
    table = generate(args.samples)
    if args.out:
        write_header(table, args.out, args.samples)
    if args.json:
        with open(args.json, "w") as f:
            json.dump({"size": SIZE, "axes": "[perceptualRoughness][nDotV][A,B], at i/(size-1)",
                       "table": table.tolist()}, f)
    if not args.out:
        old = unpack_table_from_header(HEADER)
        diff = float(np.max(np.abs(old - table)))
        print("max |checked-in - regenerated| = %.4f" % diff)
        return 0 if diff < 0.01 else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
