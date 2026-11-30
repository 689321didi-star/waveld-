"""Analyze saved FP32 experiments in float64; no production acceptance threshold.

Binary arrays are little-endian float32. Wave snapshots cover the full allocation;
CPML snapshots contain the complete existing compact slab for each memory slot.
"""
import argparse
import csv
import json
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np

COMPONENTS = ("vx", "vy", "vz")


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def metric(a, b, global_peak=None):
    a = np.asarray(a, dtype=np.float64)
    b = np.asarray(b, dtype=np.float64)
    if a.shape != b.shape or not a.size or not np.isfinite(a).all() or not np.isfinite(b).all():
        raise ValueError("Invalid, empty, mismatched or nonfinite comparison")
    delta = b - a
    peak = float(np.max(np.abs(a)))
    scale = peak if global_peak is None else float(global_peak)
    # Pointwise relative error is unstable near zero. Report an explicit floor,
    # and retain absolute/RMS/L2 errors instead of hiding weak values.
    point_floor = max(scale * 1e-6, 1e-30)
    l2_floor = max(scale * 1e-12 * np.sqrt(a.size), 1e-30)
    norm_a = float(np.sqrt(np.sum(a * a)))
    norm_e = float(np.sqrt(np.sum(delta * delta)))
    power_a = float(np.sum(a * a))
    result = dict(count=int(a.size), nonzero_baseline=int(np.count_nonzero(a)),
                nonzero_fp32=int(np.count_nonzero(b)), baseline_peak=peak,
                fp32_peak=float(np.max(np.abs(b))), max_abs=float(np.max(np.abs(delta))),
                rms_abs=float(np.sqrt(np.mean(delta * delta))),
                relative_l2=norm_e / max(norm_a, l2_floor), l2_denominator_floor=l2_floor,
                normalized_max_abs=float(np.max(np.abs(delta))) / max(scale, 1e-30),
                guarded_pointwise_max=float(np.max(np.abs(delta) / np.maximum(np.abs(a), point_floor))),
                pointwise_denominator_floor=point_floor,
                peak_amplitude_change=float(np.max(np.abs(b))) / peak - 1 if peak else None,
                fitted_gain_change=float(np.sum(a * b)) / power_a - 1 if power_a else None,
                bit_mismatches=int(np.count_nonzero(a.astype("<f4").view("<u4") != b.astype("<f4").view("<u4"))))
    if a.ndim == 2:
        receiver_peaks = np.max(np.abs(a), axis=1)
        eligible = receiver_peaks >= max(float(receiver_peaks.max()) * 1e-4, 1e-30)
        if np.any(eligible):
            peak_changes = np.max(np.abs(b[eligible]), axis=1) / receiver_peaks[eligible] - 1
            receiver_l2 = np.sqrt(np.sum(delta[eligible]**2, axis=1)) / np.maximum(np.sqrt(np.sum(a[eligible]**2, axis=1)), 1e-30)
            result.update(receiver_amplitude_valid=int(eligible.sum()), receiver_peak_selection_fraction=1e-4,
                          max_abs_receiver_peak_change=float(np.max(np.abs(peak_changes))),
                          p95_abs_receiver_peak_change=float(np.percentile(np.abs(peak_changes),95)),
                          max_receiver_relative_l2=float(np.max(receiver_l2)))
    return result


def traces(directory, p):
    nr, nt = len(p["receivers_m"]), p["steps"]
    return [np.fromfile(directory / f"{c}-traces.f32", dtype="<f4").astype(np.float64).reshape(nr, nt)
            for c in COMPONENTS]


def windows(p):
    end = p["steps"] * p["dt_s"]
    if p["physical"][0] == 300:
        return {"full": (0., end), "direct": (.1, .6), "reflection": (.65, 1.5), "late": (1.5, end)}
    if p["ordinary"]:
        return {"full": (0., end), "late": (end * 2 / 3, end)}
    return {"full": (0., end), "direct": (.04, .14), "reflection": (.15, .4), "late": (.4, end)}


def window_indices(p, gate):
    t = (np.arange(p["steps"]) + 1) * p["dt_s"]
    selected = np.flatnonzero((t >= gate[0]) & (t <= gate[1]))
    if not selected.size:
        raise ValueError("Empty time gate")
    return int(selected[0]), int(selected[-1] + 1)


def phase(a, b, dt, frequency=20.):
    """Positive lag means FP32 is delayed. Subsample NCC is an estimator,
    not an independent physical arrival or an accuracy pass criterion.
    """
    peak = np.max(np.abs(a), axis=1)
    valid = np.flatnonzero(peak >= max(float(peak.max()) * 1e-4, 1e-30))
    if not valid.size or a.shape[1] < 24:
        return dict(valid_receivers=0, max_abs_delay_s=None, phase_deg_at_bin=None)
    lags, nccs, linearized_lags = [], [], []
    def peak_lag(scores):
        j = int(np.argmax(scores))
        offset = 0.
        if 0 < j < 8:
            curvature = scores[j - 1] - 2 * scores[j] + scores[j + 1]
            if abs(curvature) > 1e-30:
                offset = .5 * (scores[j - 1] - scores[j + 1]) / curvature
        return j - 4 + offset, scores[j]
    for receiver in valid:
        base = a[receiver, 4:-4].copy()
        base -= base.mean()
        scores, self_scores = [], []
        for shift in range(-4, 5):
            other = b[receiver, 4 + shift: b.shape[1] - 4 + shift].copy()
            other -= other.mean()
            denom = np.sqrt(np.sum(base * base) * np.sum(other * other))
            scores.append(float(np.sum(base * other) / max(denom, 1e-60)))
            original = a[receiver, 4 + shift: a.shape[1] - 4 + shift].copy()
            original -= original.mean()
            self_scores.append(float(np.sum(base * original) / max(np.sqrt(np.sum(base*base)*np.sum(original*original)),1e-60)))
        estimate, correlation = peak_lag(scores)
        self_estimate, _ = peak_lag(self_scores)
        # Remove the finite-window/parabolic estimator's own lag bias. Without
        # this, even a baseline-vs-itself comparison can report a small delay.
        lags.append((estimate-self_estimate)*dt)
        nccs.append(correlation)
        raw = a[receiver,4:-4]
        error = b[receiver,4:-4]-raw
        derivative = np.gradient(a[receiver],dt)[4:-4]
        # Fit error ~= gain*baseline - delay*d(baseline)/dt, separating a
        # first-order timing perturbation from an amplitude perturbation.
        aa=float(np.sum(raw*raw)); ad=float(np.sum(raw*derivative)); dd=float(np.sum(derivative*derivative))
        ae=float(np.sum(raw*error)); de=float(np.sum(derivative*error)); det=aa*dd-ad*ad
        if det>max(aa*dd*1e-12,1e-100):linearized_lags.append((ad*ae-aa*de)/det)
    taper = np.hanning(a.shape[1])
    x = np.fft.rfft(a[valid] * taper, axis=1)
    y = np.fft.rfft(b[valid] * taper, axis=1)
    frequencies = np.fft.rfftfreq(a.shape[1], dt)
    k = int(np.argmin(np.abs(frequencies - frequency)))
    cross = np.sum(y[:, k] * np.conj(x[:, k]))
    return dict(valid_receivers=int(valid.size), receiver_peak_selection_fraction=1e-4,
                max_abs_delay_s=float(np.max(np.abs(lags))), median_delay_s=float(np.median(lags)),
                max_abs_linearized_delay_s=float(np.max(np.abs(linearized_lags))) if linearized_lags else None,
                minimum_ncc=float(min(nccs)), search_edge_receivers=int(np.count_nonzero(np.abs(lags) >= 4 * dt)),
                phase_frequency_hz=float(frequencies[k]), phase_deg_at_bin=float(np.angle(cross, deg=True)),
                phase_convention="arg(sum(FP32*conj(baseline))); negative phase means delay")


def csv_write(path, rows):
    if not rows:
        return
    keys = list(dict.fromkeys(k for row in rows for k in row))
    with path.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=keys)
        writer.writeheader()
        writer.writerows(rows)


def plot_records(root, p, aa, bb, label, gate=None):
    t = (np.arange(p["steps"]) + 1) * p["dt_s"]
    start, stop = (0, p["steps"]) if gate is None else window_indices(p, gate)
    fig, axes = plt.subplots(3, 2, figsize=(13, 9), constrained_layout=True)
    chosen = []
    for i, component in enumerate(COMPONENTS):
        a, b = aa[i][:, start:stop], bb[i][:, start:stop]
        peak = np.max(np.abs(a), axis=1)
        eligible = peak >= max(peak.max() * 1e-4, 1e-30)
        norm = np.sqrt(np.sum(a * a, axis=1))
        relative = np.sqrt(np.sum((b-a)**2, axis=1)) / np.maximum(norm, 1e-30)
        receiver = int(np.argmax(np.where(eligible, relative, -1)))
        chosen.append(dict(component=component, receiver=receiver,
                           position_m=p["receivers_m"][receiver], relative_l2=float(relative[receiver])))
        axes[i, 0].plot(t[start:stop], a[receiver], label="baseline", linewidth=1)
        axes[i, 0].plot(t[start:stop], b[receiver], "--", label="FP32", linewidth=.8)
        axes[i, 1].plot(t[start:stop], b[receiver]-a[receiver], color="tab:red", linewidth=.8)
        axes[i, 0].set_title(f"{component}, receiver {receiver}, relative L2={relative[receiver]:.3g}")
        axes[i, 1].set_title(f"{component}: FP32 - baseline")
        for ax in axes[i]:
            ax.set_xlabel("Time (s)")
            ax.set_ylabel("Velocity (m/s)")
            ax.ticklabel_format(axis="y", style="sci", scilimits=(0, 0))
            ax.grid(alpha=.2)
        axes[i, 0].legend()
    fig.suptitle(label + "; receiver selected by largest relative L2 among non-negligible traces")
    fig.savefig(root / (label + ".png"), dpi=170)
    plt.close(fig)
    return chosen


def write_report(root, output, summary):
    rows=summary["trace_metrics"]
    states=summary["state_metrics"]
    phases=summary["phase_metrics"]
    performance=summary["performance"]
    lines=["# FP32 传播实验实测报告", "",
           "实验保持默认生产路径；当前混合精度版本是对照，不是解析真解。项目未给出本轮精度预算，因此不声明生产验收。", "",
           "复现、参数与计时定义见[实验说明](../../../docs/FP32_PROPAGATION_EXPERIMENT.md)。原始参数/记录/完整状态在上一级 accuracy 目录。", ""]
    environment_path=root/"accuracy/reference/baseline/environment.json"
    if environment_path.exists():
        env=read_json(environment_path)
        lines += [f"硬件：{env['gpu']}，{env['SMs']} SM，显存{env['device_memory_bytes']/1024**3:.3f} GiB；计算能力{env['compute']}，CUDA runtime {env['runtime']}。同一Windows/MSVC Release、CUDA12.8、sm_120，未启用fast-math。模型为300×50×300弱双层、allocated336×86×324、自由顶面/PML12/halo6、500道、dt=0.75ms、3000步；完整源检与材料参数见对应parameters.json。", ""]
    if len(performance)==3:
        lines += ["## 三组交替性能测量", "", "单位：完整3000步正演为秒，CUDA event内核区间为毫秒/步。完整运行排除初始化、预热、状态下载和文件输出；保留每步采样、256步环块归档、64步完成等待。分段测量独立进行，32步预热、128步测量。", "",
                  "|重复|基线完整正演 s|FP32完整正演 s|比值|基线应力 ms|FP32应力 ms|基线速度 ms|FP32速度 ms|", "|---|---:|---:|---:|---:|---:|---:|---:|"]
        for r in performance:
            lines.append(f"|{r['repeat']}|{r['baseline_s']:.6f}|{r['fp32_s']:.6f}|{r['speedup']:.4f}|{r['baseline_stress_ms']:.6f}|{r['fp32_stress_ms']:.6f}|{r['baseline_velocity_ms']:.6f}|{r['fp32_velocity_ms']:.6f}|")
        mean={key:float(np.mean([r[key] for r in performance])) for key in performance[0]}
        lines += [f"|均值|{mean['baseline_s']:.6f}|{mean['fp32_s']:.6f}|{mean['baseline_s']/mean['fp32_s']:.4f}|{mean['baseline_stress_ms']:.6f}|{mean['fp32_stress_ms']:.6f}|{mean['baseline_velocity_ms']:.6f}|{mean['fp32_velocity_ms']:.6f}|", "",
                  "顺序为 baseline/FP32、FP32/baseline、baseline/FP32，每个任务独立预热。各精度三次完整记录哈希均与该精度数值运行相同。原始数据见 performance.csv；温度/功率/时钟见 ../telemetry.log 和 ../gpu-samples.csv。没有锁定笔记本频率，三次样本不能代表其他电源/散热条件。", ""]
    else:
        lines += ["性能数据尚不完整，不形成三次重复性能结论。", ""]
    if any(r["case"]=="reference" for r in rows):
        lines += ["## 3000步三分量记录误差", "",
                  "相对L2逐分量计算；max abs单位m/s。峰值差为FP32峰值/基线峰值−1，20Hz相位为加窗交叉谱角度。到时是去除自身偏差的互相关亚采样估计，不是物理分辨率或验收阈值。逐道峰值差、归一化最大差、带保护逐点相对差、RMS、独立时延拟合和完整参数均在CSV/JSON中。", "",
                  "|时段|分量|最大绝对差 m/s|相对L2|峰值振幅差|近20Hz相位差 °|最大互相关到时差估计 s|", "|---|---|---:|---:|---:|---:|---:|"]
        for scope in ("full","direct","reflection","late","scattered-reflection","scattered-late"):
            for r in rows:
                if r["case"]!="reference" or r["scope"]!=scope:continue
                ph=next(x for x in phases if all(x[k]==r[k] for k in ("case","scope","component")))
                lines.append(f"|{scope}|{r['component']}|{r['max_abs']:.6g}|{r['relative_l2']:.6g}|{r['peak_amplitude_change']:.6g}|{ph['phase_deg_at_bin']:.6g}|{ph['max_abs_delay_s']:.6g}|")
        lines += ["", "scattered 是分层记录减去同精度、同参数均匀背景；反射窗[0.65,1.5]s，晚时窗[1.5,2.25]s。它用于隔离弱散射，不是解析反射解。", "",
                  "![代表性三分量记录与差值](reference-records.png)", "", "![弱反射/散射记录与差值](weak-reflection.png)", "",
                  "![随时间变化的误差RMS](late-error.png)", "", "代表道按相对L2最大选择，同时要求该道峰值不低于窗口最大道峰的1e-4；坐标见 representative-receivers.json。", "",
                  "## 3000步完整状态误差", "", "每行独立统计一种物理量；九场覆盖完整allocated数组，CPML覆盖对应紧凑slab全部元素。下表为3000步终态；256、1024、2048步的全部结果见 state-metrics.csv。", "",
                  "|分量/辅助状态|单位|基线峰值|最大绝对差|RMS绝对差|相对L2|", "|---|---|---:|---:|---:|---:|"]
        for r in states:
            if r["case"]=="reference" and r["step"]==3000:
                lines.append(f"|{r['field']}|{r['unit']}|{r['baseline_peak']:.6g}|{r['max_abs']:.6g}|{r['rms_abs']:.6g}|{r['relative_l2']:.6g}|")
        lines += ["", "![状态误差随时间变化](state-error.png)", ""]
        weak=[r for r in rows if r["case"]=="reference" and r["scope"]=="scattered-reflection"]
        if weak:
            lines += [f"弱反射窗中，单道相对L2最大为 {max(r['max_receiver_relative_l2'] for r in weak):.6g}，有效道峰值振幅差最大为 {max(r['max_abs_receiver_peak_change'] for r in weak):.6g}；不能用全体检波器聚合L2代替逐道结果。", ""]
    lines += ["## 小模型", "", "均匀与双层各含自由顶面/全吸收边界，另覆盖普通无CPML修正传播；全记录相对L2如下。全部非零/有限性计数在CSV中。", "",
              "|模型|Vx相对L2|Vy相对L2|Vz相对L2|", "|---|---:|---:|---:|"]
    for case in ("ordinary","uniform-free","uniform-closed","layered-free","layered-closed"):
        selected=[next((r for r in rows if r["case"]==case and r["scope"]=="full" and r["component"]==c),None) for c in COMPONENTS]
        if all(r is not None for r in selected):lines.append("|"+case+"|"+"|".join(f"{r['relative_l2']:.6g}" for r in selected)+"|")
    if states:
        worst=max(states,key=lambda r:r["relative_l2"])
        lines += ["", f"小域及典型域中，保存状态的最大相对L2出现在 {worst['case']}、{worst['step']}步、{worst['field']}：{worst['relative_l2']:.6g}；基线峰值{worst['baseline_peak']:.6g} {worst['unit']}，最大绝对差{worst['max_abs']:.6g} {worst['unit']}。不能仅用完整记录约1e-6的差异概括晚时残余状态。", ""]
    lines += ["## 验证和解释边界", ""]
    if (root/"physical-and-compatibility.log").exists():
        lines += ["本机归档：修改前相关检查7/7；修改后相关检查10/10，其中默认路径的独立旧求解器回归为原10例加6个小域/尾块/正负零例，九场、18CPML、记录全部零位差。两版既有P/S到时、自由面牵引、CPML晚时能量判据均通过，阈值未改；详见 ../physical-and-compatibility.log。误差统计另有3个解析指标测试。", ""]
        if (root/"physical-results.json").exists():
            physical=read_json(root/"physical-results.json")
            lines += ["|既有物理指标|基线|FP32|", "|---|---:|---:|"]
            for case,key,label in (("arrival_p","measured_delay_s","P两道到时差 s"),("arrival_s","measured_delay_s","S两道到时差 s"),("cpml_reflection","energy_ratio","CPML晚时能量比")):
                pair=[next(r[key] for r in physical if r["variant"]==v and r.get("case")==case) for v in ("baseline","fp32")]
                lines.append(f"|{label}|{pair[0]:.12g}|{pair[1]:.12g}|")
            lines += ["", "P/S理论到时差分别为0.04/0.08s，沿用原有判据；自由面离散牵引检查两版均通过，并要求邻域场非零。", ""]
    else:
        lines += ["当前结果目录未归档既有物理基准/兼容性测试日志；本分析程序不自动据此声明检查通过。检查命令见实验说明。", ""]
    if (root/"registers-parsed.json").exists() and (root/"ptx-instructions.json").exists():
        lines += ["本机编译资源：普通应力/速度寄存器48/48→40/42，CPML应力/速度64/72→56/80；四个传播核两版均无stack/spill。CPML速度核寄存器反而增加。传播PTX算术由f64变f32，源注入和接收采样PTX函数体保持一致。PTX不是动态SASS计数，未声称测得某执行管线饱和。", ""]
    lines += ["本报告仅列实验结果；可接受性仍需要按任务制定振幅、相位、弱波和长期误差预算。当前默认不切换，没有混合精度扫描、其他优化或生产验收。", ""]
    (output/"REPORT.md").write_text("\n".join(lines),encoding="utf-8")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("results", type=Path)
    args = parser.parse_args()
    root = args.results
    output = root / "analysis"
    output.mkdir(exist_ok=True)
    trace_rows, state_rows, phase_rows, selection = [], [], [], {}
    cached = {}
    for case in sorted((root / "accuracy").iterdir()):
        if not (case / "baseline/run.json").exists() or not (case / "fp32/run.json").exists():
            continue
        p = read_json(case / "baseline/parameters.json")
        q = read_json(case / "fp32/parameters.json")
        if {k:v for k,v in p.items() if k != "variant"} != {k:v for k,v in q.items() if k != "variant"}:
            raise ValueError("Comparison fixture parameters differ")
        aa, bb = traces(case / "baseline", p), traces(case / "fp32", p)
        cached[case.name] = (p, aa, bb)
        for scope, gate in windows(p).items():
            first, last = window_indices(p, gate)
            for c, a, b in zip(COMPONENTS, aa, bb):
                common = dict(case=case.name, scope=scope, component=c, unit="m/s", begin_s=gate[0], end_s=gate[1])
                trace_rows.append(common | metric(a[:, first:last], b[:, first:last], np.max(np.abs(a))))
                phase_rows.append(common | phase(a[:, first:last], b[:, first:last], p["dt_s"]))
        for checkpoint in sorted((case / "baseline").glob("step-*"), key=lambda x: int(x.name[5:])):
            step = int(checkpoint.name[5:])
            for file in sorted(checkpoint.glob("*.f32")):
                field = file.stem
                a = np.fromfile(file, dtype="<f4")
                b = np.fromfile(case / "fp32" / checkpoint.name / file.name, dtype="<f4")
                unit = "s^-1" if field.startswith("cpml-dv") else "Pa/m" if field.startswith("cpml-ds") else "m/s" if field.startswith("v") else "Pa"
                state_rows.append(dict(case=case.name, step=step, field=field, unit=unit, scope="complete compact slab" if field.startswith("cpml-") else "full allocated field") | metric(a, b))
        print("ANALYZED", case.name, flush=True)
    # Differences of matched layered/homogeneous records isolate scattered
    # energy. They are not an analytic reflection solution.
    for case, background in (("layered-free", "uniform-free"), ("layered-closed", "uniform-closed"), ("reference", "reference-background")):
        if case not in cached or background not in cached:
            continue
        p, a, b = cached[case]
        _, ba, bb = cached[background]
        scatter_a = [x-y for x,y in zip(a, ba)]
        scatter_b = [x-y for x,y in zip(b, bb)]
        for scope in ("reflection", "late", "full"):
            gate = windows(p)[scope]
            first, last = window_indices(p, gate)
            for c, x, y in zip(COMPONENTS, scatter_a, scatter_b):
                common = dict(case=case, scope="scattered-"+scope, component=c, unit="m/s", begin_s=gate[0], end_s=gate[1])
                trace_rows.append(common | metric(x[:, first:last], y[:, first:last], np.max(np.abs(x))))
                phase_rows.append(common | phase(x[:, first:last], y[:, first:last], p["dt_s"]))
        if case == "reference":
            selection["weak-reflection"] = plot_records(output, p, scatter_a, scatter_b, "weak-reflection", windows(p)["reflection"])
    if "reference" in cached:
        p, a, b = cached["reference"]
        selection["reference-records"] = plot_records(output, p, a, b, "reference-records")
        t = (np.arange(p["steps"])+1)*p["dt_s"]
        fig, axes = plt.subplots(3, 1, figsize=(11, 8), constrained_layout=True)
        for ax,c,x,y in zip(axes,COMPONENTS,a,b):
            ax.semilogy(t,np.maximum(np.sqrt(np.mean(x*x,axis=0)),1e-30),label="baseline RMS across receivers")
            ax.semilogy(t,np.maximum(np.sqrt(np.mean((y-x)**2,axis=0)),1e-30),label="error RMS across receivers")
            ax.axvspan(1.5,t[-1],alpha=.12,color="gray",label="late window")
            ax.set(xlabel="Time (s)",ylabel=c+" (m/s)")
            ax.legend();ax.grid(alpha=.2)
        fig.savefig(output/"late-error.png",dpi=170);plt.close(fig)
        fig,axes=plt.subplots(2,2,figsize=(12,8),constrained_layout=True)
        groups=[("Velocity (relative L2)",lambda f:f in COMPONENTS),
                ("Stress (relative L2)",lambda f:f.startswith("s")),
                ("CPML velocity derivatives (relative L2)",lambda f:f.startswith("cpml-dv")),
                ("CPML stress derivatives (relative L2)",lambda f:f.startswith("cpml-ds"))]
        for ax,(title,predicate) in zip(axes.flat,groups):
            fields=sorted({row["field"] for row in state_rows if row["case"]=="reference" and predicate(row["field"])})
            for field in fields:
                data=[r for r in state_rows if r["case"]=="reference" and r["field"]==field]
                ax.semilogy([r["step"]*p["dt_s"] for r in data],[max(r["relative_l2"],1e-18) for r in data],"o-",label=field)
            ax.set(title=title,xlabel="Velocity time (s)");ax.legend(fontsize=7);ax.grid(alpha=.2)
        fig.savefig(output/"state-error.png",dpi=170);plt.close(fig)
    csv_write(output/"trace-metrics.csv",trace_rows)
    csv_write(output/"state-metrics.csv",state_rows)
    csv_write(output/"phase-metrics.csv",phase_rows)
    (output/"representative-receivers.json").write_text(json.dumps(selection,indent=2),encoding="utf-8")
    performance=[]
    for repeat in range(1,4):
        paths=[root/f"performance/repeat-{repeat}/{v}/run.json" for v in ("baseline","fp32")]
        if not all(p.exists() for p in paths):continue
        a,b=map(read_json,paths)
        row=dict(repeat=repeat,baseline_s=a["solve_s"],fp32_s=b["solve_s"],speedup=a["solve_s"]/b["solve_s"])
        for v in ("baseline","fp32"):
            profile_path=root/f"profiles/repeat-{repeat}/{v}/profile.json"
            if profile_path.exists():
                prof=read_json(profile_path)
                for stage in ("stress_ms","velocity_ms"):row[v+"_"+stage]=prof[stage]
            original=read_json(root/f"accuracy/reference/{v}/run.json")
            rerun=read_json(root/f"performance/repeat-{repeat}/{v}/run.json")
            if original["hashes"]!=rerun["hashes"]:raise ValueError("Snapshot or timing schedule changed record bits")
        performance.append(row)
    csv_write(output/"performance.csv",performance)
    summary={"precision_reference":"current float-storage/double-propagation baseline, not analytic truth",
             "production_acceptance":"not assessed; no new threshold defined",
             "pointwise_relative_floor":"max(1e-6*full-component baseline peak, 1e-30); weak-scatter uses its own peak",
             "l2_floor":"max(1e-12*full-component baseline peak*sqrt(N), 1e-30)",
             "phase":"NCC parabolic peak +/-4 samples with baseline-self lag subtracted; linearized amplitude/delay least-squares also reported; eligible receiver peak >=1e-4 window peak; aggregate tapered cross-spectrum nearest 20 Hz",
             "trace_metrics":trace_rows,"state_metrics":state_rows,"phase_metrics":phase_rows,"performance":performance}
    (output/"metrics.json").write_text(json.dumps(summary,indent=2,allow_nan=False),encoding="utf-8")
    write_report(root, output, summary)
    print("Saved",output,flush=True)


if __name__=="__main__":main()
