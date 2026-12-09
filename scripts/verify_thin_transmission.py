#!/usr/bin/env python3
"""CPU check of the thin-opaque diffuse transmission lobe (documentation/FoliageSystem.md, "Thin-walled transmission").

Mirrors the shader formulas of opaque_surface_material_interaction.slangh and brdf.slangh in numpy and reports:

1. The Hanrahan single-scattering model (measurement distance above 0.05): its hemispherical transmission per unit of
   single-scattering albedo over optical depth tau, anisotropy g and n.v (F0 0.04), checked against the reference table
   below to 0.005.
2. The legacy Lambert model (distance at or below 0.05): what indirect rays (sampled lobes) and light sampling
   (evaluated BSDF) integrate to for the same material. The two disagree (sampling: half the diffuse reflection plus a
   Lambert transmission of the albedo, evaluation: the full reflection plus a Hanrahan term of the single-scattering
   albedo).
3. The thin-walled model of the energy-conserving BSDF (model A): the share rule, the sampled and evaluated estimators
   against the closed form, and the energy bound, with and without coat and fuzz factors on both faces.

Usage:
  verify_thin_transmission.py [--samples N]
Exits with 1 when a check fails.
"""
import argparse
import importlib.util
import os
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))

# Hemispherical transmission per unit of single-scattering albedo, F0 0.04: rows tau, columns
# (g, n.v) = (0, 1), (0, 0.3), (0.5, 1), (0.8, 1), (0.8, 0.3).
REFERENCE_COLUMNS = [(0.0, 1.0), (0.0, 0.3), (0.5, 1.0), (0.8, 1.0), (0.8, 0.3)]
REFERENCE = {
    0.1: [0.032, 0.080, 0.062, 0.077, 0.119],
    0.3: [0.072, 0.140, 0.145, 0.184, 0.194],
    0.7: [0.096, 0.122, 0.209, 0.279, 0.146],
    1.0: [0.093, 0.088, 0.210, 0.290, 0.094],
    2.0: [0.055, 0.024, 0.135, 0.202, 0.018],
    4.0: [0.011, 0.002, 0.030, 0.050, 0.001],
}
REFERENCE_TOLERANCE = 0.005
LAMBERT_MAX_DISTANCE = 0.05
MATERIAL_EPSILON = 1e-4


def load_energy_module():
    spec = importlib.util.spec_from_file_location("gen_bsdf_energy_table", os.path.join(HERE, "gen_bsdf_energy_table.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def inv_clamp_pow5(x):
    return np.clip(1.0 - x, 0.0, 1.0) ** 5


def translucent_schlick(f0, cosine):
    """evalTranslucentSchlickFresnel."""
    return f0 + (1.0 - f0) * inv_clamp_pow5(cosine)


def opaque_schlick(f0, cosine, f90=1.0):
    """evalOpaqueSchlickFresnel with an explicit f90."""
    return f0 + (f90 - f0) * inv_clamp_pow5(cosine)


def henyey_greenstein(g, cosine):
    """evalHenyeyGreensteinPhaseFunction (cosine = -v.l, 1 straight through)."""
    return (1.0 - g * g) / np.maximum((1.0 + g * g - 2.0 * g * cosine) ** 1.5, MATERIAL_EPSILON) / (4.0 * np.pi)


def hanrahan(f0, tau, g, mu_v, mu_l, cos_through):
    """evalHanrahanSingleScatteringDiffuseTransmission per unit of single-scattering albedo, without the cosine.

    The shader's exponent is attenuationCoefficient * distance^2 / mu with attenuationCoefficient = -ln(T) / distance,
    so the optical depth through the card is tau = -ln(T) * distance.
    """
    valid = (mu_v >= MATERIAL_EPSILON) & (mu_l >= MATERIAL_EPSILON)
    fo = translucent_schlick(f0, mu_v)
    fi = translucent_schlick(f0, mu_l)
    first = np.exp(-tau / np.maximum(mu_v, MATERIAL_EPSILON))
    second = np.exp(-tau / np.maximum(mu_l, MATERIAL_EPSILON))
    phase = henyey_greenstein(g, cos_through)
    diff = mu_v - mu_l
    regular = np.abs(first - second) / np.maximum(np.abs(diff), MATERIAL_EPSILON)
    singular = tau / np.maximum(mu_l * mu_l, MATERIAL_EPSILON) * second
    value = (1.0 - fo) * (1.0 - fi) * np.where(np.abs(diff) >= MATERIAL_EPSILON, regular, singular) * phase
    return np.where(valid, value, 0.0)


def far_hemisphere_grid(n):
    """Midpoint grid over the far hemisphere: (mu_l, phi, dOmega-weight * |n.l|)."""
    mu = (np.arange(n) + 0.5) / n
    phi = (np.arange(n) + 0.5) / n * 2.0 * np.pi
    mu_l, phi_l = np.meshgrid(mu, phi, indexing="ij")
    weight = mu_l * (1.0 / n) * (2.0 * np.pi / n)
    return mu_l, phi_l, weight


def hanrahan_hemispherical(f0, tau, g, mu_v, n=400):
    mu_l, phi_l, weight = far_hemisphere_grid(n)
    sin_v = np.sqrt(max(0.0, 1.0 - mu_v * mu_v))
    sin_l = np.sqrt(np.maximum(0.0, 1.0 - mu_l * mu_l))
    # v = (sin_v, 0, mu_v), l = (sin_l cos phi, sin_l sin phi, -mu_l): -v.l = mu_v mu_l - sin_v sin_l cos phi.
    cos_through = mu_v * mu_l - sin_v * sin_l * np.cos(phi_l)
    return float(np.sum(hanrahan(f0, tau, g, mu_v, mu_l, cos_through) * weight))


def check_hanrahan_table():
    print("1. Hanrahan model: hemispherical transmission per unit of single-scattering albedo (F0 0.04)")
    header = "  tau  " + "".join(f"  g {g:.1f} n.v {m:.1f}" for g, m in REFERENCE_COLUMNS)
    print(header)
    worst = 0.0
    for tau, row in REFERENCE.items():
        values = [hanrahan_hemispherical(0.04, tau, g, m) for g, m in REFERENCE_COLUMNS]
        worst = max(worst, max(abs(a - b) for a, b in zip(values, row)))
        print(f"  {tau:3.1f}  " + "".join(f"  {v:15.3f}" for v in values))
    ok = worst <= REFERENCE_TOLERANCE
    print(f"  largest difference to the reference table: {worst:.4f} (gate {REFERENCE_TOLERANCE}) -> {'PASS' if ok else 'FAIL'}")
    return ok


def check_legacy_lambert():
    """P2: the legacy model at distance <= 0.05, white furnace, luminance of grey values."""
    print("\n2. Legacy Lambert model (distance <= 0.05): sampled lobes against the evaluated BSDF")
    f0 = 0.04
    albedo = 0.8
    single_scattering_albedo = 1.0
    transmittance = 0.37
    print(f"  albedo {albedo}, single-scattering albedo {single_scattering_albedo}, transmittance colour {transmittance}, F0 {f0}")
    print("  n.v  distance  sampled R  sampled T  evaluated R  evaluated T")
    mismatch = []
    for mu_v in (1.0, 0.5):
        for distance in (0.01, 0.05):
            tau = -np.log(transmittance) * distance
            # Sampling: the diffuse reflection weight is halved (lambertTransmissionWeight) and the transmission is the
            # cosine lobe (1 - F(n.v)) * albedo / (2 pi), which integrates to (1 - F) * albedo / 2.
            sampled_t = (1.0 - opaque_schlick(f0, mu_v)) * albedo / 2.0
            sampled_r = 0.5 * albedo
            # Evaluation: full diffuse reflection, Hanrahan transmission of the single-scattering albedo.
            evaluated_t = single_scattering_albedo * hanrahan_hemispherical(f0, tau, 0.0, mu_v, n=200)
            evaluated_r = albedo
            mismatch.append((sampled_r / evaluated_r, sampled_t / max(evaluated_t, 1e-9)))
            print(f"  {mu_v:3.1f}  {distance:8.2f}  {sampled_r:9.3f}  {sampled_t:9.3f}  {evaluated_r:11.3f}  {evaluated_t:11.4f}")
    reflection_ratio = max(m[0] for m in mismatch)
    transmission_ratio = min(m[1] for m in mismatch)
    confirmed = reflection_ratio < 0.75 and transmission_ratio > 4.0
    print("  (diffuse reflection given as the albedo times the factor each path applies; the Hammon lobe's own")
    print("  directional albedo multiplies both alike)")
    print(f"  P2 {'confirmed' if confirmed else 'NOT confirmed'}: sampled reflection is {reflection_ratio:.2f} of the evaluated one,"
          f" sampled transmission at least {transmission_ratio:.0f} times the evaluated one.")
    return confirmed


class ModelA:
    """Mirror of the thin-walled lobe of the energy-conserving BSDF (opaque_surface_material_interaction.slangh)."""

    def __init__(self, energy, table):
        self.energy = energy
        self.table = table

    def specular_albedo(self, f0, f90, perceptual_roughness, mu):
        a, b = self.energy.lookup(self.table, mu, perceptual_roughness)
        return f0 * a + f90 * b

    @staticmethod
    def share(albedo, transmission):
        """opaqueSurfaceMaterialInteractionCalcThinWalledShare."""
        return float(np.clip(np.max(transmission) / max(np.max(albedo), 1e-4), 0.0, 1.0))


def coat_base_weight(mu, weight=1.0, f0=0.0533):
    """A stand-in for the coat's base weight: 1 - weight * Schlick(mu) with a white coat (IOR 1.6, F0 0.0533)."""
    return 1.0 - weight * opaque_schlick(f0, mu)


def fuzz_base_weight(mu, weight=1.0):
    """A stand-in for the fuzz's base weight 1 - weight * albedo(mu): a fuzz albedo rising toward grazing."""
    return 1.0 - weight * (0.05 + 0.25 * (1.0 - mu) ** 2)


def check_model_a(samples, rng):
    print("\n3. Thin-walled model of the energy-conserving BSDF (model A)")
    model = ModelA(load_energy_module(), None)
    model.table = model.energy.unpack_table_from_header(model.energy.HEADER)
    ok = True

    # 3a: white furnace, closed form. Reflected plus transmitted must be 1 for a white base at every share.
    print("  a) white base, F0 0.04, roughness 0.5: E_spec + (1 - E_spec) * ((1 - s) * albedo + t)")
    worst = 0.0
    for mu_v in (1.0, 0.7, 0.4, 0.2):
        e = model.specular_albedo(0.04, 1.0, 0.5, mu_v)
        for c in (0.25, 0.5, 0.75, 1.0):
            albedo = np.ones(3)
            t = c * albedo
            s = model.share(albedo, t)
            total = e + (1.0 - e) * ((1.0 - s) * albedo + t)
            worst = max(worst, float(np.max(np.abs(total - 1.0))))
    print(f"     largest |total - 1|: {worst:.2e} -> {'PASS' if worst < 1e-6 else 'FAIL'}")
    ok &= worst < 1e-6

    # 3b: the energy bound for random albedos and transmission colours (with and without the albedo texture rule).
    worst = 0.0
    for _ in range(20000):
        albedo = rng.random(3)
        t = rng.random(3) if rng.random() < 0.5 else rng.random() * albedo
        s = model.share(albedo, t)
        worst = max(worst, float(np.max((1.0 - s) * albedo + t)))
    print(f"  b) random albedo and t (20000): largest (1 - s) * albedo + t per channel = {worst:.4f} -> {'PASS' if worst <= 1.0 + 1e-6 else 'FAIL'}")
    ok &= worst <= 1.0 + 1e-6

    # 3c: sampled lobes against the evaluated BSDF, Monte Carlo over both hemispheres, Lambert reflection as the
    # diffuse lobe (EON's directional albedo is 1 for white, which the GPU furnace checks). The specular lobe is its
    # albedo E_spec and appears in neither estimator.
    print("  c) Monte Carlo, sampled (throughput / lobe probability) against evaluated (f |cos| over the sphere)")
    print("     (with layers: stand-in white coat and fuzz factors on both faces; their own reflection is not added,")
    print("     so those rows show what the base and the transmission keep, at most 1)")
    print("     layers  n.v   share  sampled  evaluated  closed form")
    for layers in (False, True):
        for mu_v in (1.0, 0.4):
            for c in (0.25, 1.0):
                e = model.specular_albedo(0.04, 1.0, 0.5, mu_v)
                albedo = 1.0
                t = c * albedo
                s = model.share(np.full(3, albedo), np.full(3, t))
                view_layer = coat_base_weight(mu_v) * fuzz_base_weight(mu_v) if layers else 1.0

                reflection_albedo = (1.0 - e) * albedo * (1.0 - s) * view_layer
                transmission_albedo = (1.0 - e) * t * view_layer
                p_t = max(transmission_albedo / max(reflection_albedo + transmission_albedo, 1e-9), 0.25)
                p_r = 1.0 - p_t

                u1 = rng.random(samples)
                u2 = rng.random(samples)
                mu_l = np.sqrt(u1)
                pdf = mu_l / np.pi
                light_layer = coat_base_weight(mu_l) * fuzz_base_weight(mu_l) if layers else np.ones(samples)
                transmit = u2 < p_t

                # Sampled: the transmission sample's throughput carries the light-side layers, the reflection sample's
                # does not (the reflection keeps the albedo-scaling approximation of the base).
                f_r = (1.0 - e) * albedo * (1.0 - s) / np.pi * view_layer
                f_t = (1.0 - e) * t / np.pi * view_layer * light_layer
                sampled = np.where(transmit, f_t * mu_l / pdf / p_t, f_r * mu_l / pdf / max(p_r, 1e-9))

                # Evaluated: f |cos| over uniform directions on the sphere, independent of the lobe sampling.
                cos_sphere = 1.0 - 2.0 * rng.random(samples)
                mu_s = np.abs(cos_sphere)
                light_layer_s = coat_base_weight(mu_s) * fuzz_base_weight(mu_s) if layers else np.ones(samples)
                f_s = np.where(cos_sphere < 0.0, (1.0 - e) * t / np.pi * view_layer * light_layer_s,
                               (1.0 - e) * albedo * (1.0 - s) / np.pi * view_layer)
                evaluated = f_s * mu_s * 4.0 * np.pi

                # The light side's cosine-weighted average of the layer factor (2 * integral of mu * w(mu) dmu).
                mu_grid = (np.arange(4096) + 0.5) / 4096
                light_average = float(np.mean(2.0 * mu_grid * coat_base_weight(mu_grid) * fuzz_base_weight(mu_grid))) if layers else 1.0
                closed = reflection_albedo + (1.0 - e) * t * view_layer * light_average
                print(f"     {'yes' if layers else 'no ':6}  {mu_v:3.1f}  {s:5.2f}  {e + np.mean(sampled):7.4f}  {e + np.mean(evaluated):9.4f}"
                      f"  {e + closed:11.4f}")
                agree = abs(np.mean(sampled) - np.mean(evaluated)) < 0.01 and abs(np.mean(sampled) - closed) < 0.02
                bounded = e + np.mean(sampled) <= 1.02
                ok &= agree and bounded
    print(f"     sampled = evaluated, within 1.02 -> {'PASS' if ok else 'FAIL'}")
    return ok


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--samples", type=int, default=400000, help="Monte Carlo samples per cell of check 3c")
    args = parser.parse_args()
    rng = np.random.default_rng(1)

    ok = check_hanrahan_table()
    check_legacy_lambert()
    ok &= check_model_a(args.samples, rng)
    print("\nall checks passed" if ok else "\nA CHECK FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
