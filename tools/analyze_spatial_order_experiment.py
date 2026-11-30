"""Analyze the existing driver's saved order experiments in float64."""
import argparse
import csv
import json
from pathlib import Path
import statistics

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
from analyze_fp32_experiment import metric, phase, traces, read_json


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("results", type=Path)
    root = parser.parse_args().results
    timings, comparisons = [], []
    output = root / "analysis"
    output.mkdir(exist_ok=True)
    for order in (4, 8, 12):
        for variant in ("baseline", "fp32"):
            for repeat in (1, 2, 3):
                directory = root / f"repeat-{repeat}" / f"order-{order}" / variant
                run, profile = read_json(directory / "run/run.json"), read_json(directory / "profile/profile.json")
                p = read_json(directory / "run/parameters.json")
                timings.append(dict(order=order, variant=variant, repeat=repeat, allocated=str(p["allocated"]),
                                    stress_ms=profile["stress_ms"], velocity_ms=profile["velocity_ms"],
                                    solve_s=run["solve_s"]))
    for variant in ("baseline", "fp32"):
        reference_dir = root / "repeat-1/order-12" / variant / "run"
        p = read_json(reference_dir / "parameters.json")
        reference = traces(reference_dir, p)
        time = (np.arange(p["steps"]) + 1) * p["dt_s"]
        fig, axes = plt.subplots(3, 2, figsize=(12, 8), sharex=True)
        for order in (4, 8, 12):
            directory = root / "repeat-1" / f"order-{order}" / variant / "run"
            actual = traces(directory, read_json(directory / "parameters.json"))
            for component, (a, b) in enumerate(zip(reference, actual)):
                for scope, mask in (("full", time > 0), ("reflection_window", (time >= .16) & (time <= .32)), ("late", time >= .4)):
                    error = metric(a[:, mask], b[:, mask], float(np.max(np.abs(a))))
                    error = {key.replace("fp32", "candidate"): value for key, value in error.items()}
                    delay = phase(a[:, mask], b[:, mask], p["dt_s"])
                    comparisons.append({"order": order, "variant": variant, "component": ("vx", "vy", "vz")[component], "scope": scope,
                                        **error, **delay})
                receiver = int(np.argmax(np.max(np.abs(a), axis=1)))
                axes[component, 0].plot(time, b[receiver], label=f"order {order}")
                axes[component, 1].plot(time, b[receiver] - a[receiver], label=f"order {order} - 12")
                axes[component, 0].set_ylabel(f"{('Vx', 'Vy', 'Vz')[component]} (m/s), R={receiver}")
        for axis in axes.flat:
            axis.grid(alpha=.2); axis.legend()
        for axis in axes[-1]:
            axis.set_xlabel("Time (s)")
        fig.tight_layout(); fig.savefig(output / f"records-{variant}.png", dpi=150); plt.close(fig)
    for filename, rows in (("timings.csv", timings), ("errors.csv", comparisons)):
        keys = list(dict.fromkeys(key for row in rows for key in row))
        with (output / filename).open("w", newline="", encoding="utf-8") as f:
            writer = csv.DictWriter(f, fieldnames=keys); writer.writeheader(); writer.writerows(rows)
    summary = []
    for order in (4, 8, 12):
        for variant in ("baseline", "fp32"):
            rows = [row for row in timings if row["order"] == order and row["variant"] == variant]
            summary.append(dict(order=order, variant=variant, allocated=rows[0]["allocated"],
                                **{key: statistics.mean(row[key] for row in rows) for key in ("stress_ms", "velocity_ms", "solve_s")}))
    (output / "summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(json.dumps(summary, indent=2))


if __name__ == "__main__":
    main()
