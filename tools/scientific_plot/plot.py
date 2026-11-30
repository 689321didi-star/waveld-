"""Wave3D scientific plot protocol v1. Standalone, headless, raw-data renderer."""
from __future__ import annotations

import json
import math
import os
from pathlib import Path
import sys


def require(condition, message):
    if not condition:
        raise ValueError(message)


def finite_number(value, name):
    require(isinstance(value, (int, float)) and math.isfinite(value), f"Invalid {name}")
    return float(value)


def load_job(path):
    import numpy as np

    path = Path(path).resolve(strict=True)
    with path.open(encoding="utf-8") as stream:
        job = json.load(stream)
    require(job.get("schema") == "wave3d.scientific_plot" and job.get("version") == 1,
            "Unsupported scientific plot protocol")
    require(job["kind"] in ("wavefield", "gather", "wiggle", "trace"), "Unsupported plot kind")
    data = job["data"]
    require((data["dtype"], data["byte_order"], data["order"]) == ("float32", "little", "C"),
            "Expected little-endian C-order float32")
    shape = data["shape"]
    require(len(shape) == 2 and all(type(n) is int and n > 0 for n in shape), "Invalid data shape")
    binary = (path.parent / data["file"]).resolve(strict=True)
    require(binary.parent == path.parent, "Data must be inside the job directory")
    require(binary.stat().st_size == math.prod(shape) * 4, "Binary size does not match JSON shape")
    require(binary.stat().st_size <= 2 * 1024**3, "Plot snapshot exceeds the 2 GiB renderer limit")
    values = np.fromfile(binary, dtype="<f4").reshape(shape)
    require(np.isfinite(values).all(), "Input contains NaN/Inf")
    plot = job["plot"]
    require(plot["format"] in ("png", "pdf", "svg"), "Unsupported output format")
    require(type(plot["dpi"]) is int and 72 <= plot["dpi"] <= 1200, "DPI must be 72..1200")
    width = finite_number(plot["width_inches"], "figure width")
    height = finite_number(plot["height_inches"], "figure height")
    require(2 <= width <= 30 and 2 <= height <= 30, "Figure dimensions must be 2..30 inches")
    require(width * height * plot["dpi"]**2 <= 100_000_000, "Figure exceeds 100 megapixels")
    require(plot["normalization"] in ("none", "global", "per_trace"), "Unknown normalization")
    require(0 < finite_number(plot["clip_percentile"], "clip percentile") <= 100,
            "Clip percentile must be in (0,100]")
    require(0 < finite_number(plot["wiggle_scale"], "wiggle scale") <= 10, "Invalid wiggle scale")
    require(type(plot["max_traces"]) is int and 1 <= plot["max_traces"] <= 1000,
            "Maximum wiggle traces must be 1..1000")
    return path, job, values


def record_axes(job, values):
    import numpy as np

    record = job["record"]
    n, samples = values.shape
    dt = finite_number(record["dt_s"], "record sampling interval")
    first = finite_number(record["first_time_s"], "first sample time")
    require(dt > 0 and samples == record["samples"], "Inconsistent record clock")
    require(len(record["trace_ids"]) == len(record["receiver_indices"]) ==
            len(record["positions_local_m"]) == n, "Inconsistent receiver metadata")
    require(np.isfinite(np.asarray(record["positions_local_m"], dtype=float)).all(),
            "Invalid receiver positions")
    times = first + np.arange(samples, dtype=np.float64) * dt
    require(np.isfinite(times).all(), "Record times overflow")
    return times, np.arange(1, n + 1, dtype=float)


def display_values(values, plot):
    """Explicit display-only normalization. Never modifies the raw array."""
    import numpy as np

    data = values.astype(np.float64, copy=True)
    norm = plot["normalization"]
    if norm == "global":
        peak = np.max(np.abs(data))
        if peak:
            data /= peak
    elif norm == "per_trace":
        peaks = np.max(np.abs(data), axis=1, keepdims=True)
        np.divide(data, peaks, out=data, where=peaks > 0)
    limit = float(np.percentile(np.abs(data), plot["clip_percentile"]))
    # Zero input still needs a legal color scale, but is not given fake samples.
    return data, limit if limit > 0 else 1.0


def slice_geometry(job, shape):
    """Return physical pixel edges; the first stored row is the lowest index."""
    grid, section = job["grid"], job["slice"]
    axes = {"XY": (0, 1, 2), "XZ": (0, 2, 1), "YZ": (1, 2, 0)}
    require(section["plane"] in axes, "Unknown slice plane")
    horizontal, vertical, normal = axes[section["plane"]]
    size, spacing, origin = grid["shape_xyz"], grid["spacing_m"], grid["origin_m"]
    require(len(size) == len(spacing) == len(origin) == 3, "Invalid grid metadata")
    require(all(type(n) is int and n > 0 for n in size), "Invalid grid shape")
    require(all(finite_number(h, "grid spacing") > 0 for h in spacing), "Invalid grid spacing")
    for x in origin:
        finite_number(x, "coordinate origin")
    require(shape == (size[vertical], size[horizontal]), "Slice shape/plane mismatch")
    require(section["normal_axis"] == normal and type(section["layer"]) is int and
            0 <= section["layer"] < size[normal], "Invalid slice layer")
    extent = [origin[horizontal] - spacing[horizontal] / 2,
              origin[horizontal] + (size[horizontal] - .5) * spacing[horizontal],
              origin[vertical] - spacing[vertical] / 2,
              origin[vertical] + (size[vertical] - .5) * spacing[vertical]]
    return horizontal, vertical, extent


def envelope_indices(values, maximum):
    """Min/max time decimation, retaining original sample indices and endpoints."""
    import numpy as np

    n = len(values)
    if n <= maximum:
        return np.arange(n)
    bins = max(1, (maximum - 2) // 2)
    edges = np.linspace(0, n, bins + 1, dtype=int)
    indices = [0, n - 1]
    for start, end in zip(edges[:-1], edges[1:]):
        block = values[start:end]
        indices.extend((start + int(np.argmin(block)), start + int(np.argmax(block))))
    return np.unique(indices)


def wiggle_trace(ax, times, values, offset, scale):
    """Positive amplitudes fill to the right of each physical trace baseline."""
    x = offset + scale * values
    ax.plot(x, times, color="black", linewidth=.55)
    ax.fill_betweenx(times, offset, x, where=values > 0, interpolate=True,
                     color="black", linewidth=0)


def draw(job, raw):
    import numpy as np
    import matplotlib.pyplot as plt
    from matplotlib.ticker import MaxNLocator

    p, kind = job["plot"], job["kind"]
    plt.rcParams.update({"font.family": "DejaVu Sans", "font.size": 10,
                         "axes.labelsize": 10, "axes.titlesize": 11,
                         "axes.linewidth": .7, "lines.linewidth": 1,
                         "xtick.direction": "out", "ytick.direction": "out",
                         "savefig.facecolor": "white", "pdf.fonttype": 42,
                         "svg.fonttype": "none"})
    fig, ax = plt.subplots(figsize=(p["width_inches"], p["height_inches"]),
                           layout="constrained")
    details = {"normalization": p["normalization"], "clip_percentile": p["clip_percentile"],
               "filter": "none", "display_gain": "none", "raw_shape": list(raw.shape)}
    component, unit = job["component"], job["amplitude_unit"]
    data, limit = display_values(raw, p)
    color_unit = unit if p["normalization"] == "none" else "normalized amplitude"
    if kind == "wavefield":
        require(p["normalization"] == "none", "Wavefields use physical amplitudes")
        horizontal, vertical, extent = slice_geometry(job, raw.shape)
        signed = bool(p["symmetric"])
        image = ax.imshow(data, origin="lower", extent=extent, aspect="equal",
                          cmap="RdBu_r" if signed else "viridis", interpolation="nearest",
                          vmin=-limit if signed else 0, vmax=limit, rasterized=True)
        if vertical == 2:
            ax.invert_yaxis()  # Model Z is positive downward; X/Y are not flipped.
        ax.set_xlabel("XYZ"[horizontal] + " (m)")
        ax.set_ylabel("XYZ"[vertical] + " (m)")
        t = finite_number(job["snapshot"]["field_time_s"], "wavefield time")
        ax.set_title(f"{component} · {job['slice']['plane']} · t = {t:.6g} s")
        fig.colorbar(image, ax=ax, label=unit, shrink=.9)
        details.update({"extent_edges_m": extent, "origin": "lower",
                        "depth_axis_down": vertical == 2, "field_time_s": t})
    else:
        times, order = record_axes(job, raw)
        r = job["record"]
        ax.set_title(f"Shot {r['shot_id']} · {component}" if kind != "trace" else
                     f"Receiver {r['trace_ids'][0]} · {component} · Δt = {r['dt_s']:.6g} s")
        if kind == "trace":
            require(len(raw) == 1, "Single receiver plot expects one trace")
            require(p["normalization"] == "none" and p["clip_percentile"] == 100,
                    "Single receiver plot preserves physical amplitude")
            ax.plot(times, raw[0], color="black")
            ax.set_xlabel("Time (s)")
            ax.set_ylabel(f"Amplitude ({unit})")
            ax.axhline(0, color="0.8", linewidth=.5, zorder=0)
            details.update({"peak_abs": float(np.max(np.abs(raw[0]))),
                            "peak_sample": int(np.argmax(np.abs(raw[0])))})
        else:
            dt = r["dt_s"]
            if kind == "gather":
                extent = [.5, len(raw) + .5, times[0] - dt / 2, times[-1] + dt / 2]
                ax.imshow(data.T, origin="lower", extent=extent, aspect="auto", cmap="gray",
                          interpolation="nearest", vmin=-limit, vmax=limit, rasterized=True)
                details["extent_edges"] = list(extent)
                rendered = np.arange(len(raw))
            else:
                step = max(1, math.ceil(len(raw) / p["max_traces"]))
                rendered = np.arange(0, len(raw), step)
                # Relative displacement is explicit; with normalization=none
                # wiggle_scale is measured in receiver slots per physical unit.
                for receiver in rendered:
                    indices = envelope_indices(data[receiver], p["max_wiggle_points"])
                    amplitudes = np.clip(data[receiver, indices], -limit, limit)
                    wiggle_trace(ax, times[indices], amplitudes, order[receiver],
                                 p["wiggle_scale"] * step)
                ax.set_xlim(.5 - step / 2, len(raw) + .5 + step / 2)
                ax.set_ylim(times[0] - dt / 2, times[-1] + dt / 2)
                details.update({"wiggle_scale": p["wiggle_scale"],
                                "effective_scale_slots_per_display_unit": p["wiggle_scale"] * step,
                                "trace_stride": step,
                                "wiggle_decimation": "original-time min/max envelope",
                                "max_wiggle_points": p["max_wiggle_points"],
                                "positive_fill": "right of baseline"})
            ax.invert_yaxis()
            tick_step = max(1, math.ceil(len(rendered) / 9))
            tick_indices = rendered[::tick_step]
            ax.set_xticks(order[tick_indices], [str(r["trace_ids"][i]) for i in tick_indices])
            ax.set_xlabel("Receiver ID (acquisition order)")
            ax.set_ylabel("Time (s)")
            details["rendered_receiver_indices"] = [r["receiver_indices"][i] for i in rendered]
            details["amplitude_mapping"] = f"symmetric ±{limit:.9g} {color_unit}"
        details.update({"first_time_s": float(times[0]), "last_time_s": float(times[-1]),
                        "dt_s": r["dt_s"], "trace_ids": r["trace_ids"]})
    ax.yaxis.set_major_locator(MaxNLocator(nbins=7))
    return fig, details


def run(path):
    # Import in the executable boundary so missing dependencies produce a useful
    # process exit/log rather than opening an interactive plotting window.
    try:
        import numpy  # noqa: F401
        import matplotlib
        matplotlib.use("Agg")
    except ImportError as error:
        raise RuntimeError("Missing Python plotting dependencies. Install requirements.txt "
                           "into the selected interpreter: " + str(error)) from error
    import matplotlib.pyplot as plt

    path, job, raw = load_job(path)
    target = path.parent / ("figure." + job["plot"]["format"])
    result = path.parent / "result.json"
    require(not target.exists() and not result.exists(), "Refusing to overwrite an existing result")
    temporary = path.parent / ("figure.partial." + job["plot"]["format"])
    fig, details = draw(job, raw)
    try:
        fig.savefig(temporary, format=job["plot"]["format"], dpi=job["plot"]["dpi"])
        require(temporary.stat().st_size > 0, "Empty plot output")
        # Job directories are unique. Use exclusive creation for completion metadata.
        # os.rename on Windows refuses an existing target.
        os.rename(temporary, target)
        with result.open("x", encoding="utf-8") as stream:
            json.dump({"status": "complete", "protocol_version": 1, "file": target.name,
                       "numpy": numpy.__version__, "matplotlib": matplotlib.__version__,
                       "processing": details}, stream, ensure_ascii=False, indent=2)
        print(f"Exported {target}", flush=True)
    finally:
        plt.close(fig)


if __name__ == "__main__":
    try:
        require(len(sys.argv) == 2, "Usage: python plot.py <task.json>")
        run(sys.argv[1])
    except Exception as error:
        print(f"Scientific plot export failed: {error}", file=sys.stderr, flush=True)
        sys.exit(1)
