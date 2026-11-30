"""Prepare and analyze the six agreed, matched Wave3D geology runs.

Usage: python tools/controlled_geology.py prepare|analyze RESULTS_DIRECTORY
The solver is invoked separately; preparation and analysis never run it again.
"""
import argparse
import csv
import hashlib
import json
import math
from pathlib import Path
import struct
import sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
CASES = ["01_uniform", "02_two_layer", "03_three_layer", "04_dipping", "05_fault", "06_salt_dome"]
LABELS = ["Uniform", "Two layers", "Three layers", "Dipping (12 deg)", "Fault (200 m throw)", "Salt dome"]
MATERIALS = {"A": (3000, 1500, 2200), "B": (3600, 2000, 2400),
             "C": (4200, 2400, 2550), "S": (4500, 2500, 2200)}
COMMON = '''Wave3DConfig 4
model ""
nx 202
ny 160
nz 200
pml 16
steps 3000
batch 8
spacing 10
dt_ms 0.5
free_top 1
automatic_dt 0
preset 0
interface_depth 0.5
radius 0.2
dip 0.25
moment 100000000000
frequency 12
delay 0.1
mechanism 0
strike 0
source_dip 45
rake 90
rx 200
ry 5
shots 1
shot_dx 10
material 3000 1500 2200
layer 3600 2000 2400
source 500 795 250
receiver_origin 10 400 20
receiver_spacing 10 200
coordinate_units metres
output_mode 0
output_stride 1
output_interval_s 0
output_target_samples 0
shot_rows 1
shot_dy 10
world_origin 0 0
cmp_bin 10 10
sequence_output 2
grid_min_axis 12 12 12
grid_max_axis 67108864 67108864 67108864
grid_min_points 1728
grid_max_points 67108864
custom_model 1
'''


def region(name, material, lower=(0, 0, 80), upper=(201, 159, 1000), shape=0, tilt=0):
    return dict(name=name, material=material, lower=lower, upper=upper, shape=shape, tilt=tilt)


def definitions():
    b = region("Middle", "B")
    c = region("Lower", "C", lower=(0, 0, 140))
    return [[], [b], [b, c], [region("Dipping", "B", tilt=math.tan(math.radians(12)))],
            [b, c, region("FaultRightUpper", "A", (110, 0, 0), (201, 159, 100), 1),
             region("FaultRightMiddle", "B", (110, 0, 100), (201, 159, 160), 1),
             region("FaultRightLower", "C", (110, 0, 160), (201, 159, 1000), 1)],
            [b, c, region("Salt", "S", (95, 49.5, 60), (165, 109.5, 240), 2)]]


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def dump(path, value):
    path.write_text(json.dumps(value, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def prepare(output):
    output.mkdir(parents=True, exist_ok=False)
    directory = ROOT / "examples" / "controlled_geology"
    directory.mkdir(parents=True, exist_ok=True)
    for name, regions in zip(CASES, definitions()):
        text = COMMON + f"region_count {len(regions)}\n"
        for i, r in enumerate(regions):
            numbers = [r["shape"], 1, 0, *r["lower"], *r["upper"], r["tilt"], 0, 0,
                       *MATERIALS[r["material"]], *MATERIALS[r["material"]]]
            text += f'region_{i} "{r["name"]}" ' + " ".join(str(n) for n in numbers) + "\n"
        path = directory / (name + ".w3d")
        if path.exists() and path.read_text(encoding="utf-8") != text:
            raise ValueError(f"Refusing to replace different existing configuration: {path}")
        path.write_text(text, encoding="utf-8")
    sources = [*sorted((ROOT / "src").rglob("*.cu")), *sorted((ROOT / "src").rglob("*.cpp")),
               *sorted((ROOT / "include").rglob("*.hpp")), ROOT / "tests/workbench_integration.cpp",
               ROOT / "build-windows-cuda/Release/workbench_integration.exe",
               ROOT / "tools/read_w3dr.py", Path(__file__).resolve(),
               *sorted(directory.glob("*.w3d"))]
    dump(output / "manifest.json", {
        "protocol": "matched-geology-2026-10-30", "cases": CASES, "labels": LABELS,
        "materials_vp_vs_rho": MATERIALS, "regions": dict(zip(CASES, definitions())),
        "grid": [202, 160, 200], "spacing_m": 10, "physical_points": 6464000,
        "source_grid": [50, 79.5, 25], "receiver_x_indices": [1, 200],
        "receiver_y_indices": [40, 60, 80, 100, 120], "receiver_z_index": 2,
        "dt_s": 0.0005, "steps": 3000, "first_time_s": 0.0005,
        "hashes_before": {str(p.relative_to(ROOT)): digest(p) for p in sources}})
    (directory / "README.txt").write_text(
        "Matched six-geology experiments. Run all six with the CUDA workbench_integration --save-configs OUTPUT inputs...\n"
        "202 x 160 x 200 nodes; 10 m; dt=0.5 ms; 3000 steps; free top; CPML=16.\n"
        "Source grid (50,79.5,25); explosion 12 Hz, delay 0.1 s, moment 1e11 N m.\n"
        "1000 receivers: X indices 1..200, Y indices 40/60/80/100/120, Z index 2.\n"
        "Every raw time step and all Vx/Vy/Vz retained, no processing. Material order: Vp,Vs,rho.\n"
        "A=3000,1500,2200; B=3600,2000,2400; C=4200,2400,2550; S=4500,2500,2200.\n"
        "Two-layer interface 800 m; three-layer interfaces 800/1400 m.\n"
        "Dip: z=800+(x-1005)*tan(12 deg) m. Fault: X=1100 m, right side down 200 m.\n"
        "Salt ellipsoid center (1300,795,1500) m; semiaxes (350,300,900) m.\n"
        "Interfaces use voxel-node sampling and later regions override earlier regions.\n"
        "These runs compare geological responses; they are not independent analytical accuracy tests.\n",
        encoding="utf-8")
    print(output)


def analyze(output):
    import numpy as np
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from read_w3dr import read_w3dr

    manifest = json.loads((output / "manifest.json").read_text(encoding="utf-8"))
    original = manifest["hashes_before"]
    analyzer = str(Path(__file__).resolve().relative_to(ROOT))
    changed = [path for path, sha in original.items() if path != analyzer and digest(ROOT / path) != sha]
    if changed:
        raise ValueError(f"Source/tool/config changed during experiments: {changed}")
    dump(output / "analysis_provenance.json", {"analyzer_sha256": digest(Path(__file__).resolve()),
         "numpy_version": np.__version__, "matplotlib_version": matplotlib.__version__,
         "solver_tool_input_hashes_unchanged": True,
         "note": "The analysis script may be revised after preparation; the original pre-run hash remains in manifest.json."})
    rows, gathers, sections, overlays, baseline, meta0, config0 = [], [], [], [], None, None, None
    positions = np.array([(float(x), float(y), 20.) for y in (400, 600, 800, 1000, 1200)
                          for x in range(10, 2001, 10)])
    for name, label in zip(CASES, LABELS):
        folder = output / name
        common_config = [line for line in (folder / "configuration.w3d").read_text().splitlines()
                         if not line.startswith(("region_", "region_count"))]
        if config0 is None:
            config0 = common_config
        else:
            assert common_config == config0, "Non-geology configuration changed"
        r = read_w3dr(folder / "receiver_raw.w3dr")
        m = json.loads((folder / "metrics.json").read_text(encoding="utf-8"))
        assert m["completed_steps"] == 3000 and m["nine_allocated_fields_finite"] and m["field_nonzero"]
        assert r["source_complete"] and r["samples"] == 3000 and r["receivers"] == 1000
        assert r["dt"] == .0005 and r["first_time"] == .0005 and r["component_mask"] == 7
        assert all(r[key] for key in ("uniform_time", "component_known", "amplitude_unit_known", "coordinates_in_metres"))
        meta = r["metadata"]
        assert meta["amplitude_unit_code"] == 6 and meta["record_kind"] == 0
        assert meta["world_origin"] == (0, 0) and meta["cmp_bin"] == (10, 10)
        assert [meta["grid"][k] for k in ("nx", "ny", "nz", "halo")] == [202, 160, 200, 6]
        assert [meta["grid"][k] for k in ("x_lower", "x_upper", "y_lower", "y_upper", "z_lower", "z_upper")] == [16, 16, 16, 16, 0, 16]
        assert np.array_equal(meta["positions"], positions)
        assert (meta["source"]["x"], meta["source"]["y"], meta["source"]["z"]) == (500, 795, 250)
        assert meta["source"]["frequency"] == 12 and meta["source"]["delay"] == .1
        assert [meta["source"][key] for key in ("m_xx", "m_yy", "m_zz", "m_xy", "m_xz", "m_yz")] == [1e11, 1e11, 1e11, 0, 0, 0]
        if meta0 is None:
            meta0 = meta
        else:
            assert meta == meta0, "Input clocks/geometry/source metadata differ"
        values = [np.frombuffer(r["values"][c], dtype=np.float32).reshape(1000, 3000) for c in range(3)]
        assert all(np.isfinite(v).all() for v in values)
        if baseline is None:
            baseline = [v.copy() for v in values]
        with (folder / "receiver.geometry.csv").open(newline="", encoding="utf-8-sig") as f:
            geometry = list(csv.DictReader(line for line in f if not line.startswith("#")))
        assert len(geometry) == 1000
        for k, trace in enumerate(geometry):
            assert int(trace["receiver"]) == k + 1
            assert tuple(float(trace[key]) for key in ("x_local_m", "y_local_m", "z_local_m")) == tuple(positions[k])
        for c, component in enumerate(("Vx", "Vy", "Vz")):
            path = folder / f"receiver_{component}.sgy"
            assert path.stat().st_size == 3600 + 1000 * (240 + 3000 * 4)
            with path.open("rb") as f:
                f.seek(3200)
                binary = f.read(400)
                assert struct.unpack_from(">H", binary, 16)[0] == 500
                assert struct.unpack_from(">H", binary, 20)[0] == 3000
                assert struct.unpack_from(">H", binary, 24)[0] == 5
                for k in range(1000):
                    h = f.read(240)
                    assert struct.unpack_from(">H", h, 114)[0] == 3000
                    assert struct.unpack_from(">H", h, 116)[0] == 500
                    cs = struct.unpack_from(">h", h, 70)[0]
                    cf = 1 / abs(cs) if cs < 0 else max(1, cs)
                    zs = struct.unpack_from(">h", h, 68)[0]
                    zf = 1 / abs(zs) if zs < 0 else max(1, zs)
                    assert tuple(struct.unpack_from(">i", h, q)[0] * cf for q in (72, 76)) == (500, 795)
                    assert tuple(struct.unpack_from(">i", h, q)[0] * cf for q in (80, 84)) == tuple(positions[k, :2])
                    assert struct.unpack_from(">i", h, 40)[0] * zf == -20
                    assert struct.unpack_from(">i", h, 44)[0] * zf == -250
                    delay = struct.unpack_from(">h", h, 108)[0]
                    scale = struct.unpack_from(">h", h, 214)[0]
                    factor = 1 / abs(scale) if scale < 0 else max(1, scale)
                    assert abs(delay * factor / 1000 - .0005) < 1e-15
                    data = np.frombuffer(f.read(12000), dtype=">f4").astype("<f4")
                    assert np.array_equal(data.view("<u4"), values[c][k].view("<u4")), "SEG-Y changed raw float bits"
            v = values[c].astype(np.float64)
            b = baseline[c].astype(np.float64)
            sumsq = float(np.sum(v * v))
            assert math.isclose(sumsq, m["components"][c]["sum_squares"], rel_tol=1e-10)
            rows.append(dict(case=name, label=label, component=component,
                             steps=m["completed_steps"], receivers=1000, samples=3000,
                             prepare_s=m["prepare_s"], solve_s=m["solve_s"], export_s=m["export_s"],
                             owned_gpu_MiB=m["owned_gpu_bytes"] / (1 << 20),
                             peak_abs_m_s=float(np.max(np.abs(v))), rms_m_s=float(np.sqrt(sumsq / v.size)),
                             velocity_squared_integral=.0005 * sumsq,
                             relative_L2_to_uniform=float(np.linalg.norm(v - b) / np.linalg.norm(b)),
                             cosine_to_uniform=float(np.sum(v * b) / np.sqrt(sumsq * np.sum(b * b))),
                             early_0_20s_relative_L2=float(np.linalg.norm(v[:, :400] - b[:, :400]) / np.linalg.norm(b[:, :400])),
                             raw_crc_verified=True, segy_bitwise_equal=True))
        gathers.append(values[2][400:600].copy())
        overlays.append(values[2][[449, 499, 549]].copy())
        section = np.loadtxt(folder / "model_xz_vp.csv", delimiter=",")
        assert section.shape == (200, 202)
        x, z = np.meshgrid(np.arange(202) * 10., np.arange(200) * 10.)
        expected = np.full((200, 202), 3000.)
        if name == "02_two_layer":
            expected[z >= 800] = 3600
        elif name in ("03_three_layer", "05_fault", "06_salt_dome"):
            upper = 800 + (200 * (x >= 1100) if name == "05_fault" else 0)
            lower = 1400 + (200 * (x >= 1100) if name == "05_fault" else 0)
            expected[z >= upper] = 3600
            expected[z >= lower] = 4200
            if name == "06_salt_dome":
                expected[((x - 1300) / 350) ** 2 + ((800 - 795) / 300) ** 2 + ((z - 1500) / 900) ** 2 <= 1] = 4500
        elif name == "04_dipping":
            expected[z >= 800 + (x - 1005) * math.tan(math.radians(12))] = 3600
        assert np.array_equal(section, expected), "Actual generated model differs from the agreed geometry"
        sections.append(section)
        print(f"VERIFIED {name}: CRC, complete clock, geometry, 3 SEG-Y components bitwise equal", flush=True)

    dump(output / "summary.json", rows)
    with (output / "summary.csv").open("w", newline="", encoding="utf-8-sig") as f:
        writer = csv.DictWriter(f, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    figures = output / "figures"
    figures.mkdir(exist_ok=True)
    fig, axes = plt.subplots(2, 3, figsize=(15, 9), constrained_layout=True)
    for ax, label, section in zip(axes.flat, LABELS, sections):
        im = ax.imshow(section, extent=(-5, 2015, 1995, -5), cmap="viridis", vmin=3000, vmax=4500, interpolation="nearest")
        ax.scatter([500], [250], c="red", marker="*", s=85, edgecolors="white", linewidths=.6, label="Source projection")
        ax.plot(np.arange(10, 2001, 10), np.full(200, 20), color="white", linewidth=1, label="Y=800 m receiver row")
        ax.set(title=label, xlabel="X (m)", ylabel="Depth Z (m)")
    fig.colorbar(im, ax=axes, label="Vp (m/s)", shrink=.8)
    fig.suptitle("Actual generated models | X-Z at Y=800 m | source Y=795 m")
    fig.savefig(figures / "models.png", dpi=180)
    plt.close(fig)
    amplitude = max(float(np.max(np.abs(g))) for g in gathers)
    fig, axes = plt.subplots(2, 3, figsize=(15, 11), constrained_layout=True)
    for ax, label, g in zip(axes.flat, LABELS, gathers):
        im = ax.imshow(g.T, aspect="auto", extent=(5, 2005, 1.50025, .00025),
                       cmap="seismic", vmin=-amplitude, vmax=amplitude, interpolation="nearest")
        ax.set(title=label, xlabel="Receiver X (m)", ylabel="Time (s)")
    fig.colorbar(im, ax=axes, label="Raw Vz (m/s), common amplitude scale", shrink=.8)
    fig.suptitle("Native shot gathers | Y=800 m, Z=20 m | no AGC / no per-trace normalization")
    fig.savefig(figures / "vz_gathers.png", dpi=180)
    plt.close(fig)
    differences = [g - gathers[0] for g in gathers]
    delta = max(float(np.max(np.abs(d))) for d in differences)
    assert delta > 0, "All geological responses are unexpectedly identical"
    fig, axes = plt.subplots(2, 3, figsize=(15, 11), constrained_layout=True)
    for ax, label, d in zip(axes.flat, LABELS, differences):
        im = ax.imshow(d.T, aspect="auto", extent=(5, 2005, 1.50025, .00025),
                       cmap="seismic", vmin=-delta, vmax=delta, interpolation="nearest")
        ax.set(title=label, xlabel="Receiver X (m)", ylabel="Time (s)")
    fig.colorbar(im, ax=axes, label="Vz minus uniform (m/s), common scale", shrink=.8)
    fig.suptitle("Geological response differences | same native samples | no per-trace normalization")
    fig.savefig(figures / "vz_differences.png", dpi=180)
    plt.close(fig)
    time = .0005 * np.arange(1, 3001)
    fig, axes = plt.subplots(3, 1, figsize=(14, 9), sharex=True, constrained_layout=True)
    for k, ax in enumerate(axes):
        for label, traces in zip(LABELS, overlays):
            ax.plot(time, traces[k], linewidth=.8, label=label)
        ax.set(title=f"X={500 * (k + 1)} m, Y=800 m, Z=20 m", ylabel="Raw Vz (m/s)")
        ax.grid(alpha=.2)
    axes[0].legend(ncol=3, fontsize=9)
    axes[-1].set_xlabel("Time (s)")
    fig.savefig(figures / "vz_overlays.png", dpi=180)
    plt.close(fig)
    write_report(output, rows, amplitude)
    dump(output / "SHA256.json", {str(p.relative_to(output)): digest(p) for p in sorted(output.rglob("*"))
                                  if p.is_file() and p.name != "SHA256.json"})


def write_report(output, rows, amplitude):
    # Kept here so the report is generated from the verified outputs, not estimates.
    names = ["均匀介质", "简单两层", "简单三层", "倾斜界面", "断层", "盐丘"]
    vz = [r for r in rows if r["component"] == "Vz"]
    total_bytes = sum(p.stat().st_size for p in output.rglob("*") if p.is_file())
    lines = ["# 六组统一配置三维正演汇总", "", "六组均完成一次正式计算，每组 3000 步、1000 道、原始三分量各 3000 样本。",
             "原始 W3DR 校验和及完整时钟检查通过；每组三份、合计 18 份 SEG-Y 的所有样本与 W3DR 逐位一致。九个最终全分配波场数组均为有限值。共保留 5400 万个原始 float32 分量样本。", "",
             "## 共同配置", "", "- 网格：202×160×200，6,464,000 点；间距 10 m；节点跨度 2010×1590×1990 m。",
             "- 固定 dt=0.5 ms，3000 步；首个速度样本 0.0005 s，末样本 1.5 s；不外推、不重采样。",
             "- 顶面自由表面，其余五面 CPML 16 层，差分 halo=6。",
             "- 单炮爆炸源：网格 (50,79.5,25)，物理坐标 (500,795,250) m；12 Hz Ricker，延迟 0.100 s，标量矩 1e11 N·m。",
             "- 检波器：X 索引 1…200；Y 索引 40、60、80、100、120；Z 索引 2；X 优先排列，共 1000 道，全部落在整数网格点。此处网格索引从 0 开始，物理位置=索引×间距。",
             "- 保存每个原始时步的 Vx/Vy/Vz；运行使用生产 CUDA Controller，无界面渲染。", "",
             "## 介质定义", "", "| 材料 | Vp (m/s) | Vs (m/s) | 密度 (kg/m³) |", "|---|---:|---:|---:|",
             "| A | 3000 | 1500 | 2200 |", "| B | 3600 | 2000 | 2400 |", "| C | 4200 | 2400 | 2550 |", "| 盐体 S | 4500 | 2500 | 2200 |", "",
             "均匀介质全域 A；两层 A/B 界面深 800 m；三层 A/B/C 界面深 800/1400 m。",
             "倾斜界面深度 z=800+(x−1005)tan(12°) m。断层以三层为背景，x≥1100 m 一侧下落 200 m，界面变为 1000/1600 m；这里表示物性错断，不模拟断层破裂。",
             "盐丘为三层背景叠加椭球盐体，中心 (1300,795,1500) m，半轴 (350,300,900) m；上顶 600 m，根部延伸出底边。界面按节点离散，后定义区域覆盖前定义区域。", "",
             "## 实测结果", "", "下表为 Vz 原始记录；三分量完整指标见 [summary.csv](summary.csv)。GPU 数值是本次求解会话拥有的分配量，不是显卡利用率，也不含 UI 显示资源。", "",
             "| 模型 | 求解耗时 (s) | GPU 分配 (MiB) | 峰值速度 (m/s) | RMS (m/s) | 相对均匀介质 L2 差异 |", "|---|---:|---:|---:|---:|---:|"]
    for name, r in zip(names, vz):
        lines.append(f'| {name} | {r["solve_s"]:.2f} | {r["owned_gpu_MiB"]:.1f} | {r["peak_abs_m_s"]:.6g} | {r["rms_m_s"]:.6g} | {r["relative_L2_to_uniform"]:.4f} |')
    worst_early = max(r["early_0_20s_relative_L2"] for r in rows)
    lines += ["", f"六组纯求解时间合计 {sum(r['solve_s'] for r in vz):.2f} s。复杂模型相对均匀介质的 Vz 全记录 L2 差异范围为 {min(r['relative_L2_to_uniform'] for r in vz[1:]):.4f}–{max(r['relative_L2_to_uniform'] for r in vz[1:]):.4f}。",
              f"前 0.20 s 三分量的最大相对 L2 差异为 {worst_early:.6g}，保留为早期一致性观察值；本轮未对该指标设置精度验收阈值。"]
    lines += ["", "中央接收排的原始波形叠图中，早期强事件基本重合，主要差异出现在较晚的弱事件。统一色标的差分炮集进一步显示：两层模型具有连续的弯曲事件；三层模型在约 0.85–0.95 s 区间增加明显分支；倾斜界面的强差分事件更早出现且形态偏向较小 X；断层和盐丘在中晚时段具有更多分支与局部扰动。",
              "这些是对实际图件的形态观察，尚未逐事件拟合理论到时，也未据此给出反射系数或模式转换的定量精度结论。"]
    lines += ["", "计时分别保留准备、求解、最终有限值扫描与导出；准备时间不包括配置读入和模型生成。不同耗时受运行时 GPU 温度、功耗和后台负载影响，不用作严格性能基准。", "",
              "## 地震记录与图件", "", "每个模型目录包含 configuration.w3d、receiver_raw.w3dr、receiver_Vx.sgy、receiver_Vy.sgy、receiver_Vz.sgy、receiver.geometry.csv、model_xz_vp.csv、metrics.json。W3DR 保存精确原始时钟/几何，SEG-Y 使用 IEEE float32 与 500 μs 间隔。", ""]
    lines += [f'- [{name} 原始记录]({case}/receiver_raw.w3dr) · [实际配置]({case}/configuration.w3d)' for name, case in zip(names, CASES)]
    lines += ["", "![模型剖面](figures/models.png)", "", "![统一色标的 Vz 炮集](figures/vz_gathers.png)", "", "![相对均匀介质的 Vz 差分炮集](figures/vz_differences.png)", "", "![同位置原始 Vz 对照](figures/vz_overlays.png)", "",
              f"炮集图使用所有模型相同的 ±{amplitude:.8g} m/s 色标，没有逐道归一化或增益。模型剖面取 Y=800 m，震源 Y=795 m 以投影标注。",
              "波形叠图固定取 X=500/1000/1500 m、Y=800 m、Z=20 m 三个接收位置。", "",
              "## 结论与边界", "", "本轮确认六个模型在同一观测系统下完成计算、全量记录保存可回读、跨格式样本无损、最终场无 NaN/Inf。",
              "均匀模型与复杂模型的 L2、相关性、峰值及 RMS 差异描述介质响应变化，不能解释为数值误差；速度平方积分也不等于包含应力与密度的完整弹性能量。",
              "这六组没有独立解析解或收敛参考解，因此不能凭波形差异或正常完成就断言复杂介质的精度达标；尚需网格收敛、独立求解器或已知界面理论的专门对照。",
              "当前 10 m 网格在最慢 Vs=1500 m/s 下，12 Hz 对应 12.5 点/波长，30 Hz 对应 5 点/波长；高频尾部和台阶化界面仍有离散误差。", "",
              "## 可追溯文件", "", "manifest.json 记录本轮协议、生成参数、执行工具和代码的运行前 SHA-256；分析再次核对求解器、执行工具和输入未变化。分析脚本可在准备后完善，其实际版本与依赖记录在 analysis_provenance.json。SHA256.json 对本目录交付文件逐一编号校验。run.log 保留每组运行进度。",
              f"汇总生成时本目录文件合计约 {total_bytes / (1 << 20):.1f} MiB（不含稍后生成的本报告与哈希清单）。", ""]
    (output / "REPORT.md").write_text("\n".join(lines), encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=["prepare", "analyze"])
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    (prepare if args.action == "prepare" else analyze)(args.output.resolve())
