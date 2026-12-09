"""Numeric check of the SHARC deposit limit (rtx.sharc.maxDepositRatio, minDepositCeiling).

Models one cache cell: each frame it receives `deposits` samples, each the radiance R with
probability p and 0 otherwise. A deposit is clamped to max(ratio * mean, ceiling), mean being the
cell's resolved value, which is an exponential average over `frames` frames (rtx.sharc.accumulationFrames).
Prints the value the cell settles at against the true mean p * R.
"""
import random
import sys


def settle(p, radiance, ratio, ceiling, frames=8, deposits=4, steps=4000, seed=1):
    rng = random.Random(seed)
    mean = 0.0
    tail = []
    for step in range(steps):
        limit = max(ratio * mean, ceiling) if ratio > 0 else float("inf")
        total = 0.0
        for _ in range(deposits):
            sample = radiance if rng.random() < p else 0.0
            total += min(sample, limit)
        mean += (total / deposits - mean) / frames
        if step >= steps // 2:
            tail.append(mean)
    return sum(tail) / len(tail)


def main():
    radiance = float(sys.argv[1]) if len(sys.argv) > 1 else 20.0
    print(f"bright sample R = {radiance}, true mean = p * R")
    print(f"{'p':>6} {'ratio':>6} {'ceiling':>8} {'settled':>9} {'true':>8} {'share':>6}")
    for p in (0.5, 0.1, 0.05, 0.02, 0.01):
        for ratio, ceiling in ((20.0, 2.0), (20.0, 8.0), (100.0, 2.0), (0.0, 0.0)):
            settled = settle(p, radiance, ratio, ceiling)
            true = p * radiance
            print(f"{p:>6} {ratio:>6} {ceiling:>8} {settled:>9.4f} {true:>8.4f} {settled / true:>6.2f}")


if __name__ == "__main__":
    main()
