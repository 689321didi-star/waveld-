"""Reproducible preparation of the original SEG/EAGE Overthrust Vp model.

extract: verify original CD1 archive and extract named regular files safely.
overview: inspect byte order/ranges and plot original sections/crop candidates.
build --origin X Y Z: direct 200x200x100 crop, derived Vs/rho, raw and S3DM.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import sys
import tarfile

sys.dont_write_bytecode = True
import numpy as np

ROOT = Path(__file__).resolve().parents[1] / "models" / "overthrust"
ORIGINAL = ROOT / "original"
ARCHIVE_SHA = "7c10f9aa29beab25a40fc0cccede6631284bc2fa7e45a3511dbdceba8f5cf246"
INPUT_SHAPE = (187, 801, 801)  # [z,y,x], x fastest, original big endian.
OUTPUT_SHAPE = (100, 200, 200)
SPACING = 25.0
SOURCE = "https://zenodo.org/records/23469292"
VS_SOURCE = "https://pubs.usgs.gov/of/2005/1317/of2005-1317.pdf"
RHO_SOURCE = "https://pubs.usgs.gov/publication/sir20235061/full"


def sha256(path):
    result = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            result.update(block)
    return result.hexdigest()


def write_json(path, obj):
    path.write_text(json.dumps(obj, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def volume():
    path = ORIGINAL / "overthrust.vites"
    assert path.stat().st_size == int(np.prod(INPUT_SHAPE)) * 4
    return np.memmap(path, dtype=">f4", mode="r", shape=INPUT_SHAPE)


def extract():
    archive_path = ORIGINAL / "Overthrust_3D_CD1.tar.gz"
    assert sha256(archive_path) == ARCHIVE_SHA, "Original archive SHA-256 mismatch"
    prefix = "Overthrust_3D_CD1/"
    grid = prefix + "3-D_Overthrust_Model_Disk1/3D-Velocity-Grid/"
    files = {prefix + "README": "README_SEG.txt", prefix + "LICENSE": "LICENSE_CC_BY_4.0.txt",
             prefix + "SEG-EAGE_3-D_Modeling_Series_No1.pdf": "SEG_EAGE_original_booklet.pdf",
             grid + "overthrust.vites": "overthrust.vites", grid + "overthrust.vites.h": "overthrust.vites.h",
             grid + "overthrust.vites.vo": "overthrust.vites.vo"}
    manifest = []
    with tarfile.open(archive_path, "r:gz") as archive:
        for member_name, destination in files.items():
            member = archive.getmember(member_name)
            assert member.isfile(), "Only explicitly named regular files may be extracted"
            path = ORIGINAL / destination
            if not path.exists():
                temporary = path.with_name(path.name + ".part")
                with archive.extractfile(member) as source, temporary.open("xb") as target:
                    shutil.copyfileobj(source, target, length=1 << 20)
                assert temporary.stat().st_size == member.size
                temporary.rename(path)
            assert path.stat().st_size == member.size
            manifest.append(dict(archive_member=member_name, local_file=destination,
                                 bytes=member.size, sha256=sha256(path)))
            print("EXTRACTED", destination, member.size, flush=True)
    write_json(ORIGINAL / "extracted_files.json", manifest)


def plots_module():
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    return plt


def overview():
    vp = volume()
    minimum, maximum = float("inf"), -float("inf")
    for z in range(INPUT_SHAPE[0]):
        plane = vp[z]
        assert np.isfinite(plane).all() and (plane > 0).all()
        minimum, maximum = min(minimum, float(plane.min())), max(maximum, float(plane.max()))
    assert 1500 < minimum < maximum <= 8000
    # Sampling-based score only selects a varied crop; it is not a fault detector.
    candidates = []
    for y in range(80, 521, 40):
        for x in range(80, 521, 40):
            block = np.asarray(vp[:100:4, y:y + 200:4, x:x + 200:4], dtype=np.float64)
            dx, dy = np.abs(np.diff(block, axis=2)), np.abs(np.diff(block, axis=1))
            horizontal_contrast = float(dx.mean() + dy.mean())
            candidates.append(dict(x=x, y=y, z=0, horizontal_contrast_m_s=horizontal_contrast,
                                   vp_std_m_s=float(block.std())))
    candidates.sort(key=lambda c: c["horizontal_contrast_m_s"], reverse=True)
    write_json(ROOT / "crop_candidates.json", candidates)
    write_json(ORIGINAL / "volume_inspection.json", dict(shape_xyz=[801, 801, 187], spacing_m=25,
               vp_min_m_s=minimum, vp_max_m_s=maximum, raw_byte_order="big endian", order="x fastest",
               shape_evidence="overthrust.vites.h n1/n2/n3 and exact payload length",
               stale_metadata_warning="The .vo companion has inconsistent AXIS_N z=161; use the .h dimensions 187."))
    print("ORIGINAL RANGE", minimum, maximum, flush=True)
    print("TOP CANDIDATES", json.dumps(candidates[:8]), flush=True)
    plt = plots_module()
    fig, axes = plt.subplots(3, 3, figsize=(15, 11), constrained_layout=True)
    for col, index in enumerate((200, 400, 600)):
        im = axes[0, col].imshow(vp[:, index, :], extent=(0, 20, 4.65, 0), aspect="auto", vmin=minimum, vmax=maximum, cmap="viridis")
        axes[0, col].set(title=f"X-Z | Y={index * .025:g} km", xlabel="X (km)", ylabel="Depth Z (km)")
        axes[1, col].imshow(vp[:, :, index], extent=(0, 20, 4.65, 0), aspect="auto", vmin=minimum, vmax=maximum, cmap="viridis")
        axes[1, col].set(title=f"Y-Z | X={index * .025:g} km", xlabel="Y (km)", ylabel="Depth Z (km)")
    for col, index in enumerate((20, 60, 90)):
        axes[2, col].imshow(vp[index, ::4, ::4], extent=(0, 20, 20, 0), aspect="auto", vmin=minimum, vmax=maximum, cmap="viridis")
        axes[2, col].set(title=f"X-Y | Z={index * .025:g} km", xlabel="X (km)", ylabel="Y (km)")
        from matplotlib.patches import Rectangle
        c = candidates[0]
        axes[2, col].add_patch(Rectangle((c["x"] * .025, c["y"] * .025), 4.975, 4.975, fill=False, edgecolor="red", linewidth=1.5))
    fig.colorbar(im, ax=axes, label="Original Vp (m/s)", shrink=.8)
    fig.suptitle("Original SEG/EAGE Overthrust | 801 x 801 x 187 | 25 m | red: top crop candidate")
    fig.savefig(ROOT / "original_overview.png", dpi=160)
    plt.close(fig)


def estimate(vp):
    v = vp.astype(np.float64) / 1000.0
    assert ((v > 1.5) & (v < 8)).all(), "Vp is outside Brocher Vs fit range"
    vs = (0.7858 - 1.2344 * v + 0.7949 * v ** 2 - 0.1238 * v ** 3 + 0.0064 * v ** 4) * 1000
    assert ((v >= 1.5) & (v <= 6.1)).all(), "Vp is outside the adopted Gardner density range"
    rho = 1741 * v ** .25
    return vs.astype("<f4"), rho.astype("<f4")


def build(origin):
    x, y, z = origin
    assert x >= 0 and y >= 0 and z >= 0
    assert x + 200 <= 801 and y + 200 <= 801 and z + 100 <= 187
    output = ROOT / "crop_200x200x100"
    output.mkdir(exist_ok=False)
    vp = np.array(volume()[z:z + 100, y:y + 200, x:x + 200], dtype="<f4", order="C")
    vs, rho = estimate(vp)
    bulk = rho.astype(float) * (vp.astype(float) ** 2 - 4 / 3 * vs.astype(float) ** 2)
    shear = rho.astype(float) * vs.astype(float) ** 2
    assert np.isfinite(vp).all() and np.isfinite(vs).all() and np.isfinite(rho).all()
    assert (bulk > 0).all() and (shear > 0).all() and (rho > 0).all()
    for name, data in (("vp_original_crop_m_s.f32", vp), ("vs_estimated_m_s.f32", vs), ("rho_estimated_kg_m3.f32", rho)):
        data.tofile(output / name)
    model = output / "overthrust_200x200x100_elastic_estimated.s3dm"
    with model.open("xb") as target:
        # Version 1: 8-byte magic, 6 uint32 fields then float32 spacing; per-cell Vp/Vs/rho.
        target.write(struct.pack("<8s6If", b"S3DMOD1", 1, 200, 200, 100, 12, int(z == 0), SPACING))
        for k in range(100):
            np.stack((vp[k], vs[k], rho[k]), axis=-1).astype("<f4").tofile(target)
    assert model.stat().st_size == 36 + 12 * 200 * 200 * 100
    verify = np.memmap(model, dtype="<f4", mode="r", offset=36, shape=(*OUTPUT_SHAPE, 3))
    for c, field in enumerate((vp, vs, rho)):
        assert np.array_equal(verify[..., c].view("<u4"), field.view("<u4"))
    assert np.array_equal(vp.view("<u4"), np.asarray(volume()[z:z + 100, y:y + 200, x:x + 200], dtype="<f4").view("<u4"))
    for name in ("README_SEG.txt", "LICENSE_CC_BY_4.0.txt"):
        shutil.copyfile(ORIGINAL / name, output / name)
    metadata = dict(model="SEG/EAGE Overthrust original Vp crop + estimated elastic parameters",
                    original_source=SOURCE, original_archive_sha256=ARCHIVE_SHA,
                    original_vp_sha256=sha256(ORIGINAL / "overthrust.vites"),
                    shape_xyz=[200, 200, 100], spacing_m=25, array_order="C [z,y,x], x fastest",
                    raw_byte_order="little endian float32", crop_start_xyz_inclusive=[x, y, z],
                    crop_end_xyz_inclusive=[x + 199, y + 199, z + 99],
                    original_coordinate_start_m=[25 * x, 25 * y, 25 * z],
                    original_coordinate_end_m=[25 * (x + 199), 25 * (y + 199), 25 * (z + 99)],
                    local_node_span_m=[4975, 4975, 2475], vp_resampled=False, vp_padded=False,
                    vp_crop_bitwise_matches_original=True,
                    vs_method="Brocher regression: Vs_km_s=0.7858-1.2344*Vp_km_s+0.7949*Vp_km_s^2-0.1238*Vp_km_s^3+0.0064*Vp_km_s^4",
                    vs_reference=VS_SOURCE, vs_fit_range_km_s=[1.5, 8],
                    density_method="Gardner relation as reported by USGS 2023 eq.3: rho_kg_m3=1741*(Vp_km_s)^0.25",
                    density_reference=RHO_SOURCE, density_fit_range_km_s=[1.5, 6.1],
                    estimated_fields=["Vs", "density"],
                    limitation="Vp does not uniquely determine Vs/density; these empirical fields are not original or independently measured Overthrust parameters.",
                    s3dm_boundary=dict(cpml_cells=12, free_top=z == 0),
                    source_grid_header="overthrust.vites.h; n1=801,n2=801,n3=187; origins=0; spacings=25",
                    stale_vo_header_not_used=True, positive_bulk_modulus_min_Pa=float(bulk.min()),
                    positive_shear_modulus_min_Pa=float(shear.min()))
    metadata["ranges"] = {name: dict(min=float(field.min()), max=float(field.max()), mean=float(field.mean(dtype=float)))
                          for name, field in (("Vp_m_s", vp), ("Vs_estimated_m_s", vs), ("density_estimated_kg_m3", rho))}
    metadata["s3dm_roundtrip_bitwise_equal"] = True
    write_json(output / "metadata.json", metadata)
    write_configuration(output, model.name, float(vs.min()), z == 0)
    plot_crop(output, (vp, vs, rho), origin)
    write_readme(output, metadata)
    write_json(output / "SHA256.json", {f.name: sha256(f) for f in sorted(output.iterdir()) if f.is_file()})
    print("BUILT", output, json.dumps(metadata["ranges"]), flush=True)


def write_configuration(output, model_name, min_vs, free_top):
    # Optional starter configuration; model import alone still needs explicit initialization.
    config = (ROOT.parents[1] / "examples/controlled_geology/01_uniform.w3d").read_text(encoding="utf-8")
    replacements = {"model": f'"{model_name}"', "nx": "200", "ny": "200", "nz": "100", "pml": "12",
                    "spacing": "25", "dt_ms": "0.5", "free_top": str(int(free_top)), "steps": "4000",
                    "frequency": str(min(5., min_vs / (10 * 25))), "delay": "0.4", "source": "1250 2487.5 625",
                    "rx": "198", "ry": "5", "receiver_origin": "25 1000 25", "receiver_spacing": "25 500",
                    "cmp_bin": "25 25", "custom_model": "0", "region_count": "0"}
    lines = []
    for line in config.splitlines():
        key = line.split()[0]
        lines.append(key + " " + replacements[key] if key in replacements else line)
    (output / "starter_configuration.w3d").write_text("\n".join(lines) + "\n", encoding="utf-8")


def plot_crop(output, fields, origin):
    plt = plots_module()
    fig, axes = plt.subplots(3, 3, figsize=(14, 11), constrained_layout=True)
    labels = ("Original Vp (m/s)", "Estimated Vs (m/s)", "Estimated density (kg/m3)")
    for col, (field, label) in enumerate(zip(fields, labels)):
        low, high = float(field.min()), float(field.max())
        im = axes[0, col].imshow(field[:, 100, :], extent=(0, 4975, 2475, 0), aspect="auto", vmin=low, vmax=high, cmap="viridis", interpolation="nearest")
        axes[0, col].set(title=label + " | X-Z", xlabel="Local X (m)", ylabel="Local depth Z (m)")
        axes[1, col].imshow(field[:, :, 100], extent=(0, 4975, 2475, 0), aspect="auto", vmin=low, vmax=high, cmap="viridis", interpolation="nearest")
        axes[1, col].set(title="Y-Z at local X=2500 m", xlabel="Local Y (m)", ylabel="Local depth Z (m)")
        axes[2, col].imshow(field[60], extent=(0, 4975, 4975, 0), aspect="auto", vmin=low, vmax=high, cmap="viridis", interpolation="nearest")
        axes[2, col].set(title="X-Y at local Z=1500 m", xlabel="Local X (m)", ylabel="Local Y (m)")
        fig.colorbar(im, ax=axes[:, col], shrink=.8)
    fig.suptitle(f"Overthrust 200 x 200 x 100 | original start indices {origin} | 25 m | Vp unchanged; Vs/rho empirical")
    fig.savefig(output / "model_sections.png", dpi=180)
    plt.close(fig)


def write_readme(output, m):
    origin, end = m["crop_start_xyz_inclusive"], m["crop_end_xyz_inclusive"]
    ranges = m["ranges"]
    text = f'''# Overthrust 200×200×100 模型

原始 Vp 来自 SEG/EAGE Overthrust 发布 CD1；Vs 与密度为经验估算，**不是原始模型提供的数据，也不是唯一解**。

- 原始网格：801×801×187；25 m 等间距；原始文件为大端 float32，X 最快。
- 裁剪网格：X×Y×Z＝200×200×100，共 4,000,000 点；25 m 等间距。
- 原始索引从 0 开始，闭区间：{origin} → {end}。
- 原始米制起点：{m['original_coordinate_start_m']}；终点：{m['original_coordinate_end_m']}。
- 上述坐标基于原始 `.h` 文件的零起点网格，不代表真实地理坐标或海拔。
- 本地节点跨度：4975×4975×2475 m；与按单元数乘间距得到的 5000×5000×2500 m 不同。
- Vp 为原始数组直接裁剪，未插值、未平滑、未补层；大小端转换不改变数值位型。
- 原始 `.h` 的 801×801×187 与文件长度一致；`.vo` 旧头文件中的深度 161 与此不符，本次没有采用该头文件。

裁剪位置通过比较远离 X/Y 外边缘候选块的水平速度变化，并查看原始三向剖面选定，覆盖褶皱和逆冲构造变化明显的区域。保留原始 Z=0 顶面，不在地下截面另造自由地表。候选评分只是选区辅助，不是自动断层识别；完整候选列表在 `../crop_candidates.json`。

## 数据范围

| 参数 | 最小值 | 最大值 | 单位 |
|---|---:|---:|---|
| 原始 Vp | {ranges['Vp_m_s']['min']:.4f} | {ranges['Vp_m_s']['max']:.4f} | m/s |
| 估算 Vs | {ranges['Vs_estimated_m_s']['min']:.4f} | {ranges['Vs_estimated_m_s']['max']:.4f} | m/s |
| 估算密度 | {ranges['density_estimated_kg_m3']['min']:.4f} | {ranges['density_estimated_kg_m3']['max']:.4f} | kg/m³ |

## 缺失物性的补充方法

令 v＝Vp/1000，单位 km/s。

Vs＝1000×(0.7858−1.2344v＋0.7949v²−0.1238v³＋0.0064v⁴)，单位 m/s。
采用 [Brocher 回归关系，USGS OFR 2005-1317 第 9 页公式 1]({VS_SOURCE})，适用范围 1.5＜Vp＜8 km/s。

密度＝1741×v^0.25，单位 kg/m³。
采用 [USGS 2023 对 Gardner 关系的表述，公式 3]({RHO_SOURCE})，适用范围 1.5–6.1 km/s。

逐点核对适用速度范围，未做截断修补；计算后验证密度、剪切模量和体积模量均为正。
经验公式未区分具体岩性、流体、孔隙度和压力；由此获得的是一个可复现的派生弹性模型，不能称为官方 Overthrust 弹性真值。

## Wave3D 导入

- 直接导入 `overthrust_200x200x100_elastic_estimated.s3dm`：模型包含三维 Vp/Vs/密度，CPML 厚度 12；顶面自由表面为 {m['s3dm_boundary']['free_top']}。导入仅填入草稿，仍需点击“初始化模型”。
- `starter_configuration.w3d` 是可选完整配置，链接同目录 S3DM：固定 dt=0.5 ms，4000 步，低频爆炸源，990 道。它仅用于便捷准备，本任务没有运行该正演算例。
- 三份 `.f32` 为小端 float32 原始体数据，C 数组形状 `[100,200,200]`，顺序 `[Z,Y,X]`，X 最快；无文件头。
- S3DM 为小端格式：36 字节头，随后每个点按 Vp、Vs、密度三个 float32 交错写入，点顺序仍为 X 最快。Python 可用 `np.memmap(path,dtype='<f4',offset=36,shape=(100,200,200,3))` 读取。

![三向物性剖面](model_sections.png)

## 来源与授权

[原始发布包镜像及校验说明]({SOURCE})；原始发布：Aminzadeh, F., Brac, J., Kunz, T. (1997), SEG/EAGE 3-D Salt and Overthrust Models, SEG/EAGE 3-D Modeling Series No. 1。

Copyright 1997 Society of Exploration Geophysicists。数据采用 [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)。请将本目录的 `LICENSE_CC_BY_4.0.txt`、`README_SEG.txt` 和本说明与模型一并保留，说明本次裁剪及经验物性补充。
完整原始发布包、原始 Vp、网格头文件、原始说明和参考文献保存在 `../original/`。
`metadata.json` 保存精确范围、坐标、方法和验证结果；`SHA256.json` 保存本目录文件校验值。
'''
    (output / "README.md").write_text(text, encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("extract", "overview", "build"))
    parser.add_argument("--origin", nargs=3, type=int, metavar=("X", "Y", "Z"))
    args = parser.parse_args()
    if args.action == "extract":
        extract()
    elif args.action == "overview":
        overview()
    else:
        if args.origin is None:
            parser.error("build requires --origin X Y Z")
        build(tuple(args.origin))
