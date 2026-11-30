"""Analyze signed PP/vector-PS experiments; no production acceptance gate."""
import argparse
import json
from pathlib import Path
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
from analyze_fp32_experiment import metric, phase

NAMES = ("pp", "ps-x", "ps-y", "ps-z", "illumination")


def load(directory):
    p = json.loads((directory / "parameters.json").read_text(encoding="utf-8-sig"))
    nx, ny, nz = p["physical"]
    arrays = [np.fromfile(directory / f"{name}.f64", dtype="<f8").reshape(nz, ny, nx) for name in NAMES]
    if not all(np.isfinite(a).all() for a in arrays):
        raise ValueError("Nonfinite image")
    return p, arrays


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("results", type=Path)
    args = parser.parse_args()
    root = args.results
    output = root / "analysis"
    output.mkdir(exist_ok=True)
    result, loaded = {}, {}
    for variant in ("baseline", "fp32"):
        directory = root / variant
        if not (directory / "parameters.json").exists():
            continue
        p, a = load(directory)
        loaded[variant] = (p, a)
        nx, ny, nz = p["physical"]
        z = np.arange(nz) * p["spacing_m"]
        x = np.arange(nx) * p["spacing_m"]
        # A priori aperture and depth exclusion, not a search around truth.
        profiles = [np.sqrt(np.mean(v[:, ny//4:ny-ny//4, nx//4:nx-nx//4]**2, axis=(1, 2))) for v in a[:4]]
        ps_profile = np.sqrt(sum(v*v for v in profiles[1:]))
        mask = (z >= 60) & (z <= z[-1]-40)
        pp_z = float(z[np.flatnonzero(mask)[np.argmax(profiles[0][mask])]])
        ps_z = float(z[np.flatnonzero(mask)[np.argmax(ps_profile[mask])]])
        result[variant] = {"parameters": p, "pp_profile_peak_z_m": pp_z, "ps_vector_rms_peak_z_m": ps_z,
                           "interface_z_m": p["interface_index"] * p["spacing_m"],
                           "pp_depth_error_m": pp_z - p["interface_index"] * p["spacing_m"],
                           "pp_quarter_wavelength_m": 3000 / (4 * 20),
                           "image_l2": {name: float(np.linalg.norm(v)) for name, v in zip(NAMES, a)}}
        if p["shots"] > 1:
            for name, total in zip(NAMES, a):
                expected = np.zeros_like(total)
                for shot in range(1, p["shots"] + 1):
                    expected += np.fromfile(directory / f"shot-{shot}" / f"{name}.f64", dtype="<f8").reshape(total.shape)
                if not np.array_equal(expected.view("<u8"), total.view("<u8")):
                    raise ValueError("Stack is not the exact ordered sum of shot images")
            result[variant]["ordered_stack_bitwise"] = True
        fig, axes = plt.subplots(2, 2, figsize=(11, 9), sharex=True, sharey=True)
        for row, (field, title) in enumerate(((a[0], "PP signed"), (a[2], "PS-y signed (one axial component)"))):
            for col in range(2):
                values = field if col == 0 else field / np.maximum(a[4], max(float(a[4].max())*1e-6, 1e-100))
                section = values[:, ny//2, :]
                scale = max(float(np.percentile(np.abs(section), 99)), 1e-100)
                image = axes[row, col].imshow(section, cmap="seismic", vmin=-scale, vmax=scale, extent=(x[0], x[-1], z[-1], z[0]), aspect="auto")
                axes[row, col].axhline(p["interface_index"]*p["spacing_m"], color="black", linestyle="--")
                axes[row, col].set_title(title + (" raw" if col == 0 else " / illumination (display)"))
                fig.colorbar(image, ax=axes[row, col], shrink=.7)
        for axis in axes[-1]:
            axis.set_xlabel("X (m)")
        for axis in axes[:, 0]:
            axis.set_ylabel("Z down (m)")
        fig.tight_layout(); fig.savefig(output / f"images-{variant}.png", dpi=150); plt.close(fig)
        fig, ax = plt.subplots(figsize=(8, 4))
        for values, label in ((profiles[0], "PP signed-image RMS"), (ps_profile, "PS-vector RMS (diagnostic)")):
            ax.plot(z, values/max(float(values.max()), 1e-100), label=label)
        ax.axvline(p["interface_index"]*p["spacing_m"], color="black", linestyle="--", label="true interface")
        ax.set(xlabel="Depth (m)", ylabel="Normalized RMS over fixed central aperture")
        ax.legend(); ax.grid(alpha=.2); fig.tight_layout(); fig.savefig(output / f"depth-{variant}.png", dpi=150); plt.close(fig)
    if "baseline" in loaded and "fp32" in loaded:
        pa, aa = loaded["baseline"]; pb, bb = loaded["fp32"]
        assert pa["physical"] == pb["physical"] and pa["steps"] == pb["steps"] and pa["dt_s"] == pb["dt_s"]
        comparisons = []
        ps_peak = max(float(np.max(np.abs(v))) for v in aa[1:4])
        for name, a, b in zip(NAMES, aa, bb):
            error = metric(a, b, ps_peak if name.startswith("ps-") else None)
            # metric()'s bit counter is defined for float32 storage; images
            # intentionally retain double accumulations, so count exact f64 bits.
            error["bit_mismatches"] = int(np.count_nonzero(a.view("<u8") != b.view("<u8")))
            comparisons.append({"image": name, **error})
        records = []
        fig, axes = plt.subplots(3, 2, figsize=(11, 8), sharex=True)
        for row, component in enumerate(("vx", "vy", "vz")):
            a = np.fromfile(root / "baseline/shot-1" / f"residual-{component}.f32", dtype="<f4").astype(float).reshape(pa["receivers"], pa["steps"])
            b = np.fromfile(root / "fp32/shot-1" / f"residual-{component}.f32", dtype="<f4").astype(float).reshape(pa["receivers"], pa["steps"])
            records.append({"component": component, **metric(a, b), **phase(a, b, pa["dt_s"])})
            receiver = int(np.argmax(np.max(np.abs(a), axis=1)))
            time = (np.arange(pa["steps"]) + 1) * pa["dt_s"]
            axes[row, 0].plot(time, a[receiver], label="mixed")
            axes[row, 0].plot(time, b[receiver], "--", label="FP32")
            axes[row, 0].set_ylabel(f"{component} m/s, R={receiver}")
            axes[row, 1].plot(time, b[receiver] - a[receiver], label="FP32 - mixed")
        for axis in axes.flat:
            axis.grid(alpha=.2); axis.legend()
        for axis in axes[-1]:
            axis.set_xlabel("Time (s)")
        fig.tight_layout(); fig.savefig(output / "residual-records-and-errors.png", dpi=150); plt.close(fig)
        result["image_comparisons"] = comparisons
        result["residual_record_comparisons"] = records
    (output / "report.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    for variant in loaded:
        print(variant, "PP peak", result[variant]["pp_profile_peak_z_m"], "PS vector RMS peak", result[variant]["ps_vector_rms_peak_z_m"], "interface", result[variant]["interface_z_m"])


if __name__ == "__main__":
    main()
