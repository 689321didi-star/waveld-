"""Plot saved TRI-M1 or TRI-M2 results without running a solver."""

import argparse
import csv
import json
from pathlib import Path
from xml.etree import ElementTree

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
from matplotlib.lines import Line2D


AXIS_NAMES = ("X east (m)", "Y north (m)", "Z down (m)")
COMPONENTS = ("vx_m_s", "vy_m_s", "vz_m_s")
METHOD_LABELS = ("Max velocity squared", "PP", "SS", "PS magnitude", "PS squared product")


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def read_vti(path, shape, spacing):
    """Read one physical point array in the experiment's appended VTI format."""
    data = path.read_bytes()
    marker = b'<AppendedData encoding="raw">_'
    header, tail = data.split(marker, maxsplit=1)
    meta = ElementTree.fromstring(header + b"</VTKFile>")
    image = meta.find("ImageData")
    field = image.find("Piece/PointData/DataArray")
    endian = {"LittleEndian": "<", "BigEndian": ">"}[meta.attrib["byte_order"]]
    value_type = {"Float64": "f8", "UInt32": "u4", "UInt8": "u1"}[field.attrib["type"]]
    extent = tuple(map(int, image.attrib["WholeExtent"].split()))
    if (extent != tuple(v for n in shape for v in (0, n - 1))
            or tuple(map(float, image.attrib["Spacing"].split())) != tuple(spacing)
            or tuple(map(float, image.attrib["Origin"].split())) != (0, 0, 0)):
        raise ValueError(f"Inconsistent physical grid in {path}")
    dtype = np.dtype(endian + value_type)
    count = int(np.prod(shape))
    size = count * dtype.itemsize
    if (meta.attrib["header_type"] != "UInt64" or field.attrib["offset"] != "0"
            or not tail[size + 8:].startswith(b"</AppendedData>")
            or int(np.frombuffer(tail, dtype=endian + "u8", count=1)[0]) != size):
        raise ValueError(f"Invalid appended payload in {path}")
    return np.frombuffer(tail, dtype=dtype, count=count, offset=8).reshape(shape[::-1])


def read_localization(path):
    with path.open(newline="", encoding="utf-8-sig") as stream:
        return {(r["method"], r["scope"]): r for r in csv.DictReader(stream)}


def number(row, name):
    return float(row[name]) if row.get(name) else np.nan


def position(row):
    return np.array([number(row, name) for name in ("x_m", "y_m", "z_m")])


def raster_extent(axes, spacing, shape):
    return tuple(
        bound
        for axis in axes
        for bound in (-spacing[axis] / 2, (shape[axis] - 0.5) * spacing[axis])
    )


def save(fig, path):
    fig.savefig(path, dpi=155, bbox_inches="tight")
    plt.close(fig)


def plot_geometry(path, stations, limits, truth):
    fig, ax = plt.subplots(figsize=(8, 7), subplot_kw={"projection": "3d"}, layout="constrained")
    ax.scatter(*stations.T, s=3, c="tab:blue", alpha=0.55, label=f"{len(stations)} receivers")
    if truth is not None:
        ax.scatter(*truth, marker="*", c="tab:red", s=150, depthshade=False, label="True source")
    ax.set(xlabel=AXIS_NAMES[0], ylabel=AXIS_NAMES[1], zlabel=AXIS_NAMES[2],
           xlim=(0, limits[0]), ylim=(0, limits[1]), zlim=(limits[2], 0),
           title="Receiver geometry in the physical model")
    ax.set_box_aspect(np.maximum(limits, 1.0))
    ax.view_init(elev=22, azim=-58)
    ax.legend(loc="upper left")
    save(fig, path)


def plot_traces(path, table):
    receivers = np.unique(table["receiver"])
    time = np.unique(table["time_s"])
    if table.size != len(receivers) * len(time):
        raise ValueError("Representative traces do not form a complete receiver-time grid")
    order = np.lexsort((table["time_s"], table["receiver"]))
    if (not np.array_equal(table["time_s"][order], np.tile(time, len(receivers)))
            or not np.array_equal(table["receiver"][order], np.repeat(receivers, len(time)))):
        raise ValueError("Duplicate or missing records on the representative line")
    selected = len(receivers) // 2
    fig, axes = plt.subplots(3, 2, figsize=(12, 9), layout="constrained")
    for i, component in enumerate(COMPONENTS):
        gather = table[component][order].reshape(len(receivers), len(time))
        scale = float(np.percentile(np.abs(gather), 99.5))
        if scale == 0:
            scale = float(np.max(np.abs(gather))) or 1.0
        step = time[1] - time[0] if len(time) > 1 else max(time[0], 1e-6)
        ax = axes[i, 0]
        raster = ax.imshow(gather.T, cmap="gray", vmin=-scale, vmax=scale, aspect="auto",
                           extent=(-0.5, len(receivers) - 0.5, time[-1] + step / 2, time[0] - step / 2))
        ticks = np.unique(np.linspace(0, len(receivers) - 1, min(6, len(receivers)), dtype=int))
        ax.set_xticks(ticks, [str(int(receivers[j])) for j in ticks])
        ax.set(ylabel="Record time (s)", title=f"{component[:2]} · representative line")
        fig.colorbar(raster, ax=ax, label="m/s", shrink=0.83)
        axes[i, 1].plot(time, gather[selected], color="0.18", linewidth=0.9)
        axes[i, 1].set(ylabel="m/s", title=f"{component[:2]} · receiver {int(receivers[selected])}")
        axes[i, 1].grid(alpha=0.22)
    axes[-1, 0].set_xlabel("Receiver ID")
    axes[-1, 1].set_xlabel("Record time (s)")
    save(fig, path)


def plot_sections(path, volumes, locations, shape, spacing, truth, through_truth):
    fig, axes = plt.subplots(5, 3, figsize=(13, 16), layout="constrained")
    limits = (np.asarray(shape) - 1) * spacing
    planes = ((0, 1), (0, 2), (1, 2))
    raster = None
    for m, image in enumerate(volumes):
        method = f"I{m + 1}"
        prediction = position(locations[(method, "masked")])
        valid_prediction = np.isfinite(prediction).all()
        for n, plane in enumerate(planes):
            ax = axes[m, n]
            ax.set_title(f"{method} {METHOD_LABELS[m]} · {'XYZ'[plane[0]]}{'XYZ'[plane[1]]}")
            if image is None or not np.isfinite(image).all():
                ax.text(0.5, 0.5, "Disabled" if image is None else "Invalid image",
                        transform=ax.transAxes, ha="center", va="center")
                ax.set_axis_off()
                continue
            target = truth if through_truth else prediction
            missing = target is None or not np.isfinite(target).all()
            if missing:
                target = limits / 2
            perpendicular = (set(range(3)) - set(plane)).pop()
            index = min(shape[perpendicular] - 1, int(np.floor(
                target[perpendicular] / spacing[perpendicular] + 0.5)))
            section = np.take(image, index, axis=2 - perpendicular)
            vmax = float(image.max())
            normalized = section / vmax if vmax > 0 else np.zeros_like(section)
            raster = ax.imshow(normalized, extent=raster_extent(plane, spacing, shape), origin="lower",
                               cmap="magma", interpolation="nearest", vmin=0, vmax=1)
            ax.set(xlabel=AXIS_NAMES[plane[0]], ylabel=AXIS_NAMES[plane[1]],
                   xlim=(0, limits[plane[0]]), ylim=(0, limits[plane[1]]))
            if perpendicular != 2:
                ax.invert_yaxis()
            if truth is not None:
                ax.scatter(truth[plane[0]], truth[plane[1]], marker="*", color="white", s=82)
            if valid_prediction:
                ax.scatter(prediction[plane[0]], prediction[plane[1]], marker="+", color="#27d9fb", s=65)
            title = f"{'XYZ'[perpendicular]}={spacing[perpendicular] * index:g} m"
            ax.text(0.03, 0.97, title + (" · centre plane" if missing else ""), va="top",
                    transform=ax.transAxes, color="white", fontsize=8,
                    bbox={"facecolor": "black", "alpha": 0.66, "pad": 3, "edgecolor": "none"})
    if raster is not None:
        fig.colorbar(raster, ax=axes, label="Normalized by each raw volume's maximum (display only)",
                     shrink=0.44, location="right")
    handles = []
    if truth is not None:
        handles.append(Line2D([], [], marker="*", linestyle="", color="black", label="True source (projected)"))
    if not through_truth or truth is not None:
        handles.append(Line2D([], [], marker="+", linestyle="", color="#1280ad", label="Masked peak (projected)"))
    if handles:
        fig.legend(handles=handles, loc="outside upper center", ncols=len(handles))
    save(fig, path)


def plot_metrics(path, locations, performance):
    methods = [f"I{i}" for i in range(1, 6)]
    rows = [locations[(method, "masked")] for method in methods]
    fig, axes = plt.subplots(2, 3, figsize=(14, 8), layout="constrained")
    x = np.arange(len(rows))
    errors = [number(row, "error_m") for row in rows]
    axes[0, 0].bar(x, errors, color="tab:blue")
    if np.isfinite(errors).any():
        axes[0, 0].axhline(10, linestyle="--", color="0.4", label="10 m study target")
        axes[0, 0].legend()
    else:
        axes[0, 0].text(0.5, 0.5, "No evaluated source errors", ha="center", va="center",
                        transform=axes[0, 0].transAxes)
    axes[0, 0].set(title="Euclidean error", ylabel="m")
    for ax, fields, title in ((axes[0, 1], ("dx_m", "dy_m", "dz_m"), "Signed coordinate error"),
                              (axes[0, 2], ("fwhm_x_m", "fwhm_y_m", "fwhm_z_m"), "Peak FWHM")):
        for i, field in enumerate(fields):
            ax.bar(x + (i - 1) * 0.23, [number(row, field) for row in rows], width=0.22, label="XYZ"[i])
        ax.set(title=title, ylabel="m")
        ax.legend()
    axes[1, 0].bar(x, [number(row, "peak_to_sidelobe") for row in rows], color="tab:purple")
    axes[1, 0].set(title="Peak-to-sidelobe ratio")
    for ax in (*axes[0], axes[1, 0]):
        ax.set_xticks(x, methods)
        ax.grid(alpha=0.2, axis="y")
    timings = {
        "Reverse\npropagation": "reverse_propagation_s", "Receiver\ninjection": "receiver_injection_s",
        "Divergence\nand curl": "mode_attributes_s", "Online\naccumulation": "imaging_accumulation_s",
    }
    axes[1, 1].bar(list(timings), [performance.get(key, np.nan) for key in timings.values()], color="tab:green")
    axes[1, 1].set(title="Shared GPU stages", ylabel="s")
    axes[1, 1].tick_params(axis="x", labelsize=9)
    memory = ("peak_gpu_bytes_estimate", "imaging_device_bytes")
    axes[1, 2].bar(["Peak estimate", "Imaging arrays"],
                   [performance.get(key, np.nan) / 1024**2 for key in memory], color="tab:orange")
    axes[1, 2].set(title="GPU memory", ylabel="MiB")
    save(fig, path)


def plot_model_sections(path, folder, prefix, shape, spacing):
    planes = (("xy", (0, 1)), ("xz", (0, 2)), ("yz", (1, 2)))
    properties = (("vp_m_s", "Vp (m/s)"), ("vs_m_s", "Vs (m/s)"), ("density_kg_m3", "Density (kg/m³)"))
    sections = [np.genfromtxt(folder / f"{prefix}_{name}.csv", delimiter=",",
                              names=True, ndmin=1) for name, _ in planes]
    fig, axes = plt.subplots(3, 3, figsize=(12, 11), layout="constrained")
    for row, (field, label) in enumerate(properties):
        low = min(float(s[field].min()) for s in sections)
        high = max(float(s[field].max()) for s in sections)
        if low == high:
            low -= 0.5
            high += 0.5
        for column, ((name, (a, b)), section) in enumerate(zip(planes, sections)):
            ax = axes[row, column]
            image = section[field].reshape(shape[b], shape[a])
            colors = ax.imshow(image, origin="lower", extent=raster_extent((a, b), spacing, shape),
                               cmap="viridis", interpolation="nearest", vmin=low, vmax=high)
            if b == 2:
                ax.invert_yaxis()
            ax.set(title=f"{name.upper()} · {label}", xlabel=AXIS_NAMES[a], ylabel=AXIS_NAMES[b])
        fig.colorbar(colors, ax=axes[row], label=label, shrink=0.82)
    fig.suptitle(f"{prefix.capitalize()} material model")
    save(fig, path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path, help="One saved TRI experiment directory")
    root = parser.parse_args().run
    imaging = root / "imaging"
    evaluation = root / "evaluation"
    dest = root / "figures"
    dest.mkdir(exist_ok=True)
    layout = read_json(imaging / "layout.json")
    shape = tuple(layout["physical_shape_xyz"])
    spacing = np.array(layout["spacing_end_m"])
    limits = (np.asarray(shape) - 1) * spacing
    truth_file = evaluation / "truth.json"
    truth = np.array(read_json(truth_file)["source_end_m"]) if truth_file.is_file() else None
    locations = read_localization(evaluation / "localization.csv")
    geometry = np.genfromtxt(root / "forward/geometry.csv", delimiter=",", names=True, encoding="utf-8-sig",
                             ndmin=1)
    stations = np.column_stack([geometry[name] for name in ("x_m", "y_m", "z_m")])
    traces = np.genfromtxt(root / "forward/representative_traces.csv", delimiter=",", names=True,
                           encoding="utf-8-sig", ndmin=1)
    performance = read_json(evaluation / "performance.json")
    plot_geometry(dest / "receiver_geometry.png", stations, limits, truth)
    plot_traces(dest / "receiver_records.png", traces)
    if layout.get("image_volumes_written", True):
        volumes = [read_vti(imaging / f"{m['name']}.vti", shape, spacing) if m["enabled"] else None
                   for m in layout["methods"]]
        if truth is not None:
            plot_sections(dest / "images_truth_slices.png", volumes, locations, shape, spacing, truth, True)
        plot_sections(dest / "images_peak_slices.png", volumes, locations, shape, spacing, truth, False)
    plot_metrics(dest / "localization_performance.png", locations, performance)
    model_slices = root / "model_slices"
    for prefix in ("forward", "reverse"):
        if (model_slices / f"{prefix}_xy.csv").is_file():
            plot_model_sections(dest / f"{prefix}_model_slices.png", model_slices, prefix, shape, spacing)
    print(f"TRI figures written to {dest}")


if __name__ == "__main__":
    main()
