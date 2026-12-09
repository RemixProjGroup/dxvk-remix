#!/usr/bin/env python3
"""Generates the GGX split-sum energy table of the energy-conserving opaque BSDF (rtx.opaqueMaterial.energyConservingBsdf).

The table holds (A, B) over (n.v, perceptual roughness) for the opaque material's specular lobe: anisotropic GGX
evaluated isotropically, height-correlated Smith masking-shadowing, Schlick Fresnel with an explicit f90. The lobe's
directional albedo for a view angle is then

  E_spec(F0, f90) = F0 * A + f90 * B,    E = A + B (the albedo of a white lobe, F = 1).

A second table holds C, the lobe's integral of the F82-tint term mu (1 - mu)^6 (mu = v.h) of OpenPBR's metal Fresnel
[Hoffman 2023, "Generalization of Adobe's Fresnel Model"], F82(mu) = Schlick(mu) - b mu (1 - mu)^6. A metal tinted
that way has E_spec = F0 * A + f90 * B - b * C. --verify-f82 checks that against a brute-force integral.

One table serves the multiple-scattering factor (Turquin 2019: 1 + F0 * (1 - E) / E), the diffuse scale 1 - E_spec,
the lobe probabilities and the denoisers' specular albedo guide.

The grid includes both ends: entry (i, j) holds n.v = i / (N - 1) and perceptual roughness = j / (N - 1), and the
shader interpolates bilinearly. The n.v = 0 entries are integrated at n.v = 0.001. alpha = perceptual roughness squared, clamped to the
material minimum roughness as calcRoughness does. Each entry is integrated with GGX visible-normal sampling
(Heitz 2018): the estimator of the white lobe's albedo is G2 / G1(v), so the variance is low.

Usage:
  gen_bsdf_energy_table.py [--samples N] [--out <slangh>] [--json <json>] [--verify-f82 <json>]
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
    tint = np.clip(vh, 0.0, 1.0) * (1.0 - np.clip(vh, 0.0, 1.0)) ** 6
    return float(np.mean(g2_over_g1 * (1.0 - w))), float(np.mean(g2_over_g1 * w)), float(np.mean(g2_over_g1 * tint))


def generate(samples=65536, seed=1):
    rng = np.random.default_rng(seed)
    table = np.zeros((SIZE, SIZE, 3))
    for j, pr in enumerate(grid()):
        for i, mu in enumerate(np.maximum(grid(), MIN_N_DOT_V)):
            table[j, i] = split_sum(mu, pr, samples, rng)
    return table  # [roughness][n.v][A, B, C]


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
    lines += [
        "};",
        "",
        "// The F82-tint integral C of the same lobe (E_spec = F0 * A + f90 * B - b * C for a tint coefficient b), float16,",
        "// two n.v entries per word: index (roughnessIndex * %d + nDotVIndex) / 2, the even entry in the low half." % SIZE,
        "static const uint bsdfGgxF82TintTable[%d] = {" % (SIZE * SIZE // 2),
    ]
    for j in range(SIZE):
        words = ["0x%08x" % pack_half2(table[j, i, 2], table[j, i + 1, 2]) for i in range(0, SIZE, 2)]
        for k in range(0, SIZE // 2, 8):
            lines.append("  " + ", ".join(words[k:k + 8]) + ",")
    lines += ["};", ""]
    with open(path, "w", newline="\n") as f:
        f.write("\n".join(lines))


F82_MU_BAR = 1.0 / 7.0


def schlick(f0, f90, mu):
    return f0 + (f90 - f0) * (1.0 - mu) ** 5


def f82_coefficient(f0, f90, tint):
    """b of F82(mu) = Schlick(mu) - b mu (1 - mu)^6 (OpenPBR's metal specular_color as tint, mu_bar = 1/7)."""
    mb = F82_MU_BAR
    return schlick(f0, f90, mb) * (1.0 - tint) / (mb * (1.0 - mb) ** 6)


def f82_max_coefficient(f0, f90):
    """Mirror of bsdfF82MaxCoefficient: the largest b that keeps the F82-tint Fresnel at or above 0 (fitted, below the
    exact bound)."""
    if not f90 > 0.0:
        return 0.0
    r = min(max(f0 / f90, 0.0), 1.0)
    return f90 * (3.7349 + 8.643 * np.sqrt(r) + 5.2196 * r)


def f82_exact_max_coefficient(f0, f90):
    """The exact bound: the minimum over mu of Schlick(mu) / (mu (1 - mu)^6)."""
    mu = np.linspace(1e-5, 1.0 - 1e-5, 200001)
    return float(np.min(schlick(f0, f90, mu) / (mu * (1.0 - mu) ** 6)))


def f82_texel_coefficient(f0, f90, tint, metalness, dielectric_f0=0.04):
    """Mirror of bsdfF82TexelCoefficient: b of a partly metal texel from its mixed F0, capped."""
    mb = F82_MU_BAR
    s_mixed = schlick(f0, f90, mb)
    s_dielectric = schlick(dielectric_f0, f90, mb)
    lower = metalness * s_mixed
    upper = max(metalness * f90, lower)
    metal_share = min(max(s_mixed - (1.0 - metalness) * s_dielectric, lower), upper)
    return min(metal_share * (1.0 - tint) / (mb * (1.0 - mb) ** 6), f82_max_coefficient(f0, f90))


def brute_force_lobe(mu, perceptual_roughness, fresnel_of_vh, samples, rng):
    """Directional albedo of the single-scattering lobe for any Fresnel function of v.h, integrated directly."""
    alpha = max(perceptual_roughness * perceptual_roughness, MATERIAL_MINIMUM_ROUGHNESS)
    v = np.array([np.sqrt(1.0 - mu * mu), 0.0, mu])
    k = int(np.sqrt(samples))
    gi, gj = np.meshgrid(np.arange(k), np.arange(k), indexing="ij")
    u1 = ((gi.ravel() + rng.random(k * k)) / k)
    u2 = ((gj.ravel() + rng.random(k * k)) / k)
    h = sample_vndf(v, alpha, u1, u2)
    vh = np.clip(h @ v, 0.0, 1.0)
    l = 2.0 * vh[:, None] * h - v
    nl = l[:, 2]
    lam_v = smith_lambda(alpha, mu)
    lam_l = smith_lambda(alpha, nl)
    g2_over_g1 = np.where(nl > 0.0, (1.0 + lam_v) / (1.0 + lam_v + lam_l), 0.0)
    return float(np.mean(g2_over_g1 * fresnel_of_vh(vh)))


def brute_force_albedo(mu, perceptual_roughness, f0, f90, tint, samples, rng):
    """Directional albedo of the single-scattering lobe with the F82-tint Fresnel, integrated directly."""
    alpha = max(perceptual_roughness * perceptual_roughness, MATERIAL_MINIMUM_ROUGHNESS)
    v = np.array([np.sqrt(1.0 - mu * mu), 0.0, mu])
    k = int(np.sqrt(samples))
    gi, gj = np.meshgrid(np.arange(k), np.arange(k), indexing="ij")
    u1 = ((gi.ravel() + rng.random(k * k)) / k)
    u2 = ((gj.ravel() + rng.random(k * k)) / k)
    h = sample_vndf(v, alpha, u1, u2)
    vh = np.clip(h @ v, 0.0, 1.0)
    l = 2.0 * vh[:, None] * h - v
    nl = l[:, 2]
    lam_v = smith_lambda(alpha, mu)
    lam_l = smith_lambda(alpha, nl)
    g2_over_g1 = np.where(nl > 0.0, (1.0 + lam_v) / (1.0 + lam_v + lam_l), 0.0)
    fresnel = schlick(f0, f90, vh) - f82_coefficient(f0, f90, tint) * vh * (1.0 - vh) ** 6
    return float(np.mean(g2_over_g1 * fresnel))


def verify_f82(table, out, samples=262144):
    """Errors of F0 A + f90 B - b C (table, bilinear) and of F0 A + f90 B (no third channel) against the integral."""
    rng = np.random.default_rng(7)
    rows = []
    worst_table = worst_two = 0.0
    worst_abs_table = worst_abs_two = 0.0
    for f0 in (0.5, 0.8, 0.95):
        for tint in (0.0, 0.5, 0.8, 1.0):  # tint 1 is plain Schlick: the table's own interpolation error
            for pr in (0.05, 0.25, 0.5, 0.75, 1.0):
                for mu in (0.05, 0.15, 0.3, 0.5, 0.7, 1.0):
                    ref = brute_force_albedo(mu, pr, f0, 1.0, tint, samples, rng)
                    a, b_, c = lookup(table, mu, pr)
                    with_c = f0 * a + b_ - f82_coefficient(f0, 1.0, tint) * c
                    without_c = f0 * a + b_
                    # Relative errors only where the albedo is not near 0 (tint 0 drives F82 to 0 or below near mu 1/7).
                    e_c = (with_c - ref) / ref if ref > 0.05 else 0.0
                    e_2 = (without_c - ref) / ref if ref > 0.05 else 0.0
                    worst_table = max(worst_table, abs(e_c))
                    worst_two = max(worst_two, abs(e_2))
                    worst_abs_table = max(worst_abs_table, abs(with_c - ref))
                    worst_abs_two = max(worst_abs_two, abs(without_c - ref))
                    rows.append({"f0": f0, "tint": tint, "perceptualRoughness": pr, "nDotV": mu, "reference": ref,
                                 "table": with_c, "twoChannel": without_c, "relErrTable": e_c, "relErrTwoChannel": e_2})
    # The average-Fresnel correction: 2 * integral of mu * F82(mu) over [0, 1] against F0 + (f90 - F0) / 21 - b / 126.
    xs = (np.arange(200000) + 0.5) / 200000
    avg_rows = []
    for f0 in (0.5, 0.8, 0.95):
        for tint in (0.0, 0.5, 0.8):
            b = f82_coefficient(f0, 1.0, tint)
            exact = float(np.mean(2.0 * xs * (schlick(f0, 1.0, xs) - b * xs * (1.0 - xs) ** 6)))
            closed = f0 + (1.0 - f0) / 21.0 - b / 126.0
            avg_rows.append({"f0": f0, "tint": tint, "exact": exact, "closedForm": closed, "schlickOnly": f0 + (1.0 - f0) / 21.0})
    capped_rows, worst_capped = verify_capped(table, rng)
    mixed_rows, worst_mixed_new, worst_mixed_old = verify_mixed(table, rng)
    metal_rows = verify_metalness_solve(rng)
    with open(out, "w") as f:
        json.dump({"directional": rows, "average": avg_rows, "capped": capped_rows, "mixed": mixed_rows,
                   "metalnessSolve": metal_rows}, f, indent=1)
    print("F82 directional albedo (albedo > 0.05), max relative error: with the third channel %.4f, without %.4f"
          % (worst_table, worst_two))
    print("F82 directional albedo, max absolute error: with the third channel %.4f, without %.4f"
          % (worst_abs_table, worst_abs_two))
    print("F82 average Fresnel, max |closed form - exact| = %.2e" % max(abs(r["exact"] - r["closedForm"]) for r in avg_rows))
    return worst_table


def verify_capped(table, rng, samples=262144):
    """Low-F0 metals with dark tints, with the capped b of the shader: the table's F0 A + f90 B - b C against the lobe
    with the clamped Fresnel the shader evaluates. Also checks that the fitted cap stays below the exact bound."""
    rows = []
    worst = 0.0
    cap_margin = min(f82_exact_max_coefficient(f0, f90) - f82_max_coefficient(f0, f90)
                     for f0 in np.linspace(0.0, 1.0, 51) for f90 in (0.1, 0.5, 1.0))
    for f0 in (0.04, 0.1, 0.2, 0.3):
        for tint in (0.0, 0.25, 0.5):
            b = f82_texel_coefficient(f0, 1.0, tint, 1.0)
            for pr in (0.05, 0.25, 0.5, 1.0):
                for mu in (0.05, 0.15, 0.3, 0.7, 1.0):
                    ref = brute_force_lobe(
                        mu, pr, lambda vh: np.maximum(schlick(f0, 1.0, vh) - b * vh * (1.0 - vh) ** 6, 0.0), samples, rng)
                    a, b_, c = lookup(table, mu, pr)
                    est = f0 * a + b_ - b * c
                    worst = max(worst, abs(est - ref))
                    rows.append({"f0": f0, "tint": tint, "b": b, "perceptualRoughness": pr, "nDotV": mu,
                                 "reference": ref, "table": est})
    print("F82 capped b, F0 0.04-0.3, tint 0-0.5: max |table - clamped lobe| %.4f; fitted cap below the exact bound "
          "by at least %.4f" % (worst, cap_margin))
    return rows, worst


def verify_mixed(table, rng, samples=262144):
    """Partly metal texels (base colour 0.9 over a dielectric F0 of 0.04): OpenPBR's mix of a tinted metal lobe and a
    dielectric lobe against the table with the texel b (bsdfF82TexelCoefficient) and with the old b (from the mixed F0)."""
    rows = []
    worst_new = worst_old = 0.0
    base, d = 0.9, 0.04
    mb = F82_MU_BAR
    for m in (0.25, 0.5, 0.75):
        f0 = d * (1.0 - m) + base * m
        for tint in (0.0, 0.5):
            b_metal = f82_coefficient(base, 1.0, tint)
            b_new = f82_texel_coefficient(f0, 1.0, tint, m)
            b_old = m * f82_coefficient(f0, 1.0, tint)
            for pr in (0.25, 0.5):
                for mu in (0.15, 0.5, 1.0):
                    ref = brute_force_lobe(
                        mu, pr,
                        lambda vh: m * np.maximum(schlick(base, 1.0, vh) - b_metal * vh * (1.0 - vh) ** 6, 0.0)
                        + (1.0 - m) * schlick(d, 1.0, vh), samples, rng)
                    a, b_, c = lookup(table, mu, pr)
                    new = f0 * a + b_ - b_new * c
                    old = f0 * a + b_ - b_old * c
                    worst_new = max(worst_new, abs(new - ref))
                    worst_old = max(worst_old, abs(old - ref))
                    rows.append({"metalness": m, "tint": tint, "perceptualRoughness": pr, "nDotV": mu, "reference": ref,
                                 "texelB": new, "mixedF0B": old})
    print("F82 partly metal texels: max |table - OpenPBR two-lobe| with the texel b %.4f, with b from the mixed F0 %.4f"
          % (worst_new, worst_old))
    return rows, worst_new, worst_old


def solve_metalness(a, f, d):
    """Metalness from the stored albedo a = base (1 - m), F0 f = mix(d, base, m) and the dielectric F0 d (luminances).

    With x = 1 - m: d x^2 - (f + a) x + a = 0. The roots multiply to a / d; the larger root is taken when it is <= 1,
    else the smaller one. Mirror of the shader's solve."""
    disc = max((f + a) ** 2 - 4.0 * d * a, 0.0)
    q = np.sqrt(disc)
    hi = (f + a + q) / (2.0 * d)
    lo = (f + a - q) / (2.0 * d)
    x = hi if hi <= 1.0 else lo
    return 1.0 - min(max(x, 0.0), 1.0)


def verify_metalness_solve(rng, count=20000):
    """Recovered metalness against the true one, for random base colours, metalness and dielectric F0, and with F0 scaled
    by 0.8 (specular occlusion), where the solve is known to break."""
    rows = []
    for name, f_scale in (("exact", 1.0), ("f0 x 0.8", 0.8)):
        base = rng.uniform(0.0, 1.0, count)
        m = rng.uniform(0.0, 1.0, count)
        d = rng.uniform(0.02, 0.08, count)
        a = base * (1.0 - m)
        f = (d * (1.0 - m) + base * m) * f_scale
        got = np.array([solve_metalness(a[k], f[k], d[k]) for k in range(count)])
        err = np.abs(got - m)
        bright = base > d  # a base darker than the dielectric F0 is ambiguous by construction
        rows.append({"case": name, "maxErr": float(err[bright].max()), "p99Err": float(np.percentile(err[bright], 99)),
                     "meanErr": float(err[bright].mean()), "maxErrDarkBase": float(err[~bright].max()) if (~bright).any() else 0.0})
        print("metalness solve (%s): base > dielectric F0: max %.2e, p99 %.2e, mean %.2e; darker base: max %.3f"
              % (name, rows[-1]["maxErr"], rows[-1]["p99Err"], rows[-1]["meanErr"], rows[-1]["maxErrDarkBase"]))
    return rows


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--samples", type=int, default=65536)
    ap.add_argument("--out", help="write the Slang header here")
    ap.add_argument("--json", help="also write the float table as JSON")
    ap.add_argument("--verify-f82", help="check the F82 channel against a brute-force integral, results as JSON here")
    args = ap.parse_args()
    table = generate(args.samples)
    if args.verify_f82:
        verify_f82(table, args.verify_f82)
    if args.out:
        write_header(table, args.out, args.samples)
    if args.json:
        with open(args.json, "w") as f:
            json.dump({"size": SIZE, "axes": "[perceptualRoughness][nDotV][A,B,C], at i/(size-1)",
                       "table": table.tolist()}, f)
    if not args.out:
        old = unpack_table_from_header(HEADER)
        diff = float(np.max(np.abs(old - table[:, :, :2])))
        print("max |checked-in - regenerated| = %.4f" % diff)
        return 0 if diff < 0.01 else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
