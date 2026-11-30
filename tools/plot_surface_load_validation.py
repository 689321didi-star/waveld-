"""Plot saved prescribed-traction validation records; no solver execution."""
import argparse
import json
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("results", type=Path)
    args = parser.parse_args()
    root = args.results
    baseline = root / "surface-load-session"
    fp32 = root / "surface-load-fp32"
    output = root / "surface-analysis"
    output.mkdir(exist_ok=True)
    metrics = []
    fig, axes = plt.subplots(2, 1, figsize=(9, 6), sharex=True)
    for label in ("20", "10", "5", "2.5"):
        data = np.genfromtxt(baseline / f"plane-{label}.csv", delimiter=",", names=True)
        time, velocity, exact = data["time_s"], data["vz_m_s"], data["plane_exact_vz_m_s"]
        axes[0].plot(time, velocity, label=f"h={label} m")
        axes[1].plot(time, velocity - exact, label=f"h={label} m")
        window = (time >= .055) & (time <= .18)
        metrics.append({"scope": "plane_analytic", "h_m": float(label),
                        "max_abs_error_m_s": float(np.max(np.abs(velocity[window] - exact[window]))),
                        "relative_l2": float(np.linalg.norm(velocity[window] - exact[window]) / np.linalg.norm(exact[window]))})
        if label == "2.5":
            axes[0].plot(time, exact, "k--", label="analytic plane P wave")
    axes[0].set_ylabel("Vz (m/s)")
    axes[1].set_ylabel("Vz error (m/s)")
    axes[1].set_xlabel("Time (s)")
    for axis in axes:
        axis.legend(); axis.grid(alpha=.2)
    fig.tight_layout(); fig.savefig(output / "plane-convergence.png", dpi=160); plt.close(fig)
    fig, axes = plt.subplots(2, 1, figsize=(9, 6), sharex=True)
    for label in ("20", "10", "5", "2.5"):
        data = np.genfromtxt(baseline / f"patch-{label}.csv", delimiter=",", names=True)
        for axis, component in zip(axes, ("vx_m_s", "vz_m_s")):
            axis.plot(data["time_s"], data[component], label=f"h={label} m")
            axis.set_ylabel(component); axis.grid(alpha=.2); axis.legend()
    axes[1].set_xlabel("Time (s)")
    fig.tight_layout(); fig.savefig(output / "patch-convergence.png", dpi=160); plt.close(fig)
    for label in ("20", "10", "5"):
        a = np.genfromtxt(baseline / f"plane-{label}.csv", delimiter=",", names=True)
        b = np.genfromtxt(fp32 / f"plane-{label}.csv", delimiter=",", names=True)
        assert np.array_equal(a["time_s"], b["time_s"])
        for component in ("vx_m_s", "vy_m_s", "vz_m_s"):
            reference, actual = a[component], b[component]
            denominator = max(np.linalg.norm(reference), 1e-12 * np.linalg.norm(a["vz_m_s"]))
            metrics.append({"scope": "fp32_vs_mixed_plane", "h_m": float(label), "component": component,
                            "max_abs_error_m_s": float(np.max(np.abs(actual - reference))),
                            "relative_l2_guarded": float(np.linalg.norm(actual - reference) / denominator),
                            "l2_denominator_m_s": float(denominator)})
    (output / "metrics.json").write_text(json.dumps(metrics, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
