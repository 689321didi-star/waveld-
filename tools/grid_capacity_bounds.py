"""Integer point-budget bounds, not a GPU-capacity or numerical-accuracy test."""
import argparse
import json
import math


def bounds(pml=12, free_top=True, halo=6, limit=64 * 1024 * 1024):
    bx = by = 2 * (halo + pml)
    bz = 2 * halo + (pml if free_top else 2 * pml)

    def allocated(x, y, z):
        return (x + bx) * (y + by) * (z + bz)

    def equal_xz(y=None):
        n = 12
        while allocated(n + 1, n + 1 if y is None else y, n + 1) <= limit:
            n += 1
        return [n, n if y is None else y, n]

    best = (0, 0, 0, 0)
    for x in range(12, limit // ((12 + by) * (12 + bz)) - bx + 1):
        k = limit // (x + bx)
        # Continuous upper bound for y*z with (y+by)*(z+bz) <= k.
        # The small cushion makes floating-point pruning conservative.
        if x * (math.sqrt(k) - math.sqrt(by * bz)) ** 2 + 1e-5 < best[0]:
            continue
        for y in range(12, k // (12 + bz) - by + 1):
            z = k // (y + by) - bz
            if x * y * z > best[0]:
                best = (x * y * z, x, y, z)
    result = dict(pml=pml, free_top=free_top, halo=halo, allocated_limit=limit)
    for name, shape in (("largest_cube", equal_xz()), ("y50_equal_xz", equal_xz(50)), ("largest_physical", best[1:])):
        result[name] = dict(shape=shape, physical=math.prod(shape), allocated=allocated(*shape))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pml", type=int, default=12)
    parser.add_argument("--all-cpml", action="store_true")
    args = parser.parse_args()
    if not 1 <= args.pml <= 64:
        parser.error("pml must be 1..64")
    print(json.dumps(bounds(args.pml, not args.all_cpml), ensure_ascii=False, indent=2))
