# Wave3D 科研绘图导出

入口：正式工作台“文件 → 导出科研图…”。本模块使用原始浮点数据重新绘图，完全独立于屏幕截图、显示纹理、显示增益与四视图渲染开关。PNG/PDF/SVG 均由同一个 Matplotlib 后端输出，默认 300 DPI。

## Python 环境

Windows 上使用独立环境，不需要嵌入 Python，也不自动安装依赖：

```powershell
py -m venv D:\wave3d-plot-env
& D:\wave3d-plot-env\Scripts\python.exe -m pip install -r tools\scientific_plot\requirements.txt
$env:WAVE3D_PLOT_PYTHON = 'D:\wave3d-plot-env\Scripts\python.exe'
& .\build-windows-cuda\Release\wave3d-v2.exe
```

也可以在导出弹窗的 Python 字段中填写解释器完整路径，包括空格或中文。该字段是一个可执行文件路径，不接受命令参数。缺少环境变量时默认查找 `python.exe`。弹窗中的路径和绘图选项仅在本次程序运行期间保留，不写入求解配置；跨次启动使用上述环境变量。依赖范围见 requirements.txt；本轮实际验证环境是 Python 3.14、NumPy 2.5.4、Matplotlib 3.11.2。

CMake 构建后把本目录复制到 exe 旁的 `scientific_plot/`。分发时需保留该目录；Python 环境另外部署。独立复现已有任务：

```powershell
& D:\wave3d-plot-env\Scripts\python.exe -B -X utf8 `
  .\build-windows-cuda\Release\scientific_plot\plot.py 'D:\结果目录\某任务\task.json'
```

成功输出不能直接原位覆盖。需重新绘制时复制任务的 `task.json` 和 `data.f32` 到新的空目录，再修改配置、执行命令。

## 当前能力及数据来源

| 类型 | 原始输入与默认处理 |
|---|---|
| 波场切片 | XY/XZ/YZ；Vx/Vy/Vz、速度模、压力。默认导出活动切片方向及共享观察位置；也可选择另一切片方向。物理节点上的原始 float32 标量，不含 CPML/halo、材料底图或源检标记。速度沿用工作区交错到节点的相邻平均；压力为 `-(sxx+syy+szz)/3`，速度模为配准后向量模。无颜色编码、自动增益或过滤。 |
| 灰度道集 | 当前活动炮的已归档 CPU 记录，默认 Vz、全部接收器、不归一化、100% 裁剪百分位（不裁剪）。每个接收器一行原始时间序列，Python 显示时转置为时间行、接收器列。 |
| Wiggle | 同一份 CPU 记录。正振幅向道基线右侧填充。默认显式选择“全局峰值”归一化，缩放 0.45；可以改为不归一化或逐道峰值，操作均记录在 JSON 中。默认最多绘制 80 道，按固定步长抽取道；每道超过 4000 点时按原始时间索引保留分段极值与端点。 |
| 单检波器波形 | 当前活动炮中指定道序、指定 Vx/Vy/Vz 分量。完整有效时间序列和实际幅值；不提供隐式归一化或裁剪。 |

导出范围中的道序从 1 开始，指当前记录的接收器顺序，独立于可能不连续的 trace ID。文件保存原 trace ID、原接收器索引和坐标；图中按采集顺序排列，刻度标注 trace ID，不把它当作等间距物理距离。面阵仍按现有记录顺序展开，不解释为测线距离。

时间始终使用 `record_first_time(record) + sample * record.dt`，不使用求解页面草稿或输出重采样选项推算。记录只包含 `sample < record.samples` 的实际归档数据，忽略分配容量中的未采样尾部。记录快照可能比当前已完成求解步稍早，以 JSON 的有效样本数为准，不强制额外下载。

波场至少需要一个已完成时间步。使用 `last_completed_step()` 分别保留速度和应力物理时间，压力图使用应力时间，其余使用速度时间。节点坐标、三方向真实间距、XY 原点均来自实际会话；XZ/YZ 的 Z 向下，XY 的 Y 向上。图像范围包含节点中心两侧半格像素边界，保持真实物理纵横比。坐标参考沿用项目局部笛卡尔约定，不推断 EPSG 或实际地理定位。

## 快照与执行流程

1. Application 在主线程收集已完成步身份、实际会话网格和导出参数；记录使用 `borrow_record()` 的元数据与安全缓冲引用。
2. 复用既有 `start_background()` 冻结推进和可能释放记录的操作。波场仅在主线程通过 `extract_scientific_slice()` 读取一张原始切片，无 GL 映射、FBO、颜色或全三维九场下载；CPU 文件写入在既有后台任务执行。记录直接从 `record_values()` 按 `storage_stride` 逐道复制有效前缀。
3. 数据与配置完整写入后，另一个独立 CpuTask 调用 `CreateProcessW`，显式指定 Python 可执行文件，正确引用每个参数；不使用 shell。仅向子进程继承标准输入与日志句柄，绘图不接触控制器或 CUDA/GL。
4. 制作快照的后台任务完成后，原运行状态恢复；Python 可以与继续推进的求解器并行。原本暂停或完成的任务不会自动运行。Python 全程使用 Agg，不弹出绘图窗口。
5. 子进程返回码、日志、非空图片和完成清单均检查后报告成功。导出错误独立于数值求解错误，不重置会话，不改变既有记录/SEG-Y 输出。程序退出时取消并回收本模块创建的子进程。

快照阶段会暂缓求解推进；它不是异步 GPU 快照队列，也不是完整计算检查点。GPU 切片下载有一次同步，时间随切片尺寸变化。Python 阶段不保持求解缓冲引用、不占用 CUDA 会话锁。

## 协议 v1

每次在指定目录创建唯一的 `wave3d_plot_<时间戳>_<序号>/`，不覆盖已有任务：

| 文件 | 内容 |
|---|---|
| `data.f32` | 无文件头、IEEE float32、小端、C 行优先。波场 `[垂直节点][水平节点]`；记录 `[接收器][有效样本]`。 |
| `task.json` | schema `wave3d.scientific_plot`、version 1、kind、component、amplitude_unit；data 描述类型、字节序、排列和二维 shape；grid 描述物理网格、间距、原点和坐标约定；snapshot 描述修订/完成步及波场交错时间；slice 或 record 描述方向/层或炮号/接收器/真实时钟；plot 描述格式、图幅、DPI、归一化、裁剪及抽稀参数。 |
| `python.log` | 子进程 UTF-8 输出及错误。解释器启动前失败时可能不存在。 |
| `figure.png/pdf/svg` | 指定格式的实际成图。PDF/SVG 中栅格数据可栅格化，坐标、文字保持矢量表达。 |
| `result.json` | 仅完整成功后生成，包含库版本、实际变换、范围及绘制的接收器索引等。 |

配置先写入 `.part` 再提交；图片先写入 `figure.partial.*`，成功后改名。失败或取消可能保留未完成任务及日志供排查，不能把缺少成功退出/完成清单的图片当作成功任务。导出数据不会自动删除；任务目录同时是复现包。

Python 严格检查协议、二进制长度、形状、NaN/Inf、有限时钟、图像尺寸和覆盖冲突。当前限制：单任务原始快照不超过 2 GiB；DPI 72–1200、图幅每边 2–30 英寸且不超过 1 亿像素。这些是导出保护范围，不是求解器约束。大型数据仍受 CPU/Matplotlib 内存限制。

## 范围及扩展

只导出当前活动炮，不新增历史炮内存副本、SEG-Y 重新解析、三维体论文重绘、RTM 图或快照按钮后端。非统一道时钟、未知分量/幅值单位及非有限数据明确拒绝。Python 尚未提供安装器、环境自动发现、任务历史 UI 和跨平台进程管理；Windows 上的实际 Python 环境需用户提供。

新增 RTM 剖面等类型时，在协议 `kind` 中增加类型及专属物理元数据，扩展 Python 的 `draw()` 分派和 C++ 快照来源即可；不需改动正演算法或当前四视图显示通路。破坏兼容的数据协议变更应提升 version。

## 原实现核查与改动文件

原有 `application.cpp` 负责 GLFW/ImGui 工作台及推进，`Controller::tick()` 通过 CUDA 会话完成传播、接收采样与 CPU 归档。`Record` 已支持自有 `values` 和借用 `views`，`record_values()`/`record_sample()` 及 `record_first_time()` 可复用。`trace_panel.hpp`、`trace_gather_ui.inl` 和 `TracePreviewCache` 已有密度图、Wiggle、波瓣填充和单道多分量显示，新记录区已接入；本模块不复制这些 ImPlot UI 实现。现有 CUDA/GL 标量提取与 GL 目标绑定，因而新增无 GL 依赖的切片读取入口；科学图与屏幕配色/缓存解耦。

可复用的后台机制是 `CpuTask`、主线程 `on_main()` 与现有目录选择对话框。原先没有可直接复用的 Python 进程管理或科研图任务协议，也未引入通用 JSON 库。本轮新增小型严格 JSON 写出端，Python 使用标准库 JSON 读取；没有更换依赖或业务生命周期。

新增：

- `src/workbench/scientific_plot_exporter.hpp/.cpp`：配置、稳定文件快照、任务目录、Windows 进程和结果管理。
- `src/workbench/scientific_slice.hpp`：无显示资源的原始切片读取接口。
- `src/workbench/scientific_plot_ui.inl`：小型导出弹窗和现有后台流程连接。
- `tools/scientific_plot/plot.py`、`requirements.txt`、本说明：实际绘图后端、环境约束和协议说明。

修改：`application.cpp` 只增加接入及错误状态保护；`seven_region_layout.hpp` 只增加文件菜单回调；`cuda_interop.cu` 增加复用 `render_sample()` 的显式切片读取函数；`CMakeLists.txt` 编译导出器并部署脚本。未修改正演公式、采样、记录归档、SEG-Y 输出或七区结构。

## 本轮实际验证（2026-11-12）

硬件/构建：RTX 5060 Laptop GPU、CUDA 12.8、Release、混合传播精度（ID 0）；实际 GUI 环境为 150% 缩放。

- 已知独立小矩阵：四种图 × PNG/PDF/SVG 共 12 份，验证像素方向、非等距网格及非零原点、道排序/转置、半采样边界、首样本/采样间隔、单道峰值与时间、正振幅向右填充、极值抽稀及原始数组不变。PNG 经 Pillow 解码，PDF 经独立 pypdf 打开并验证文字和页面尺寸，SVG 经 XML 解析并确认保留文字元素。
- C++ 到 Python：另测四种图的三种格式；中文与空格任务路径、中文与空格解释器路径；借用缓冲中每道有效长度 9、实际跨度 13，未采样尾部放置 NaN，确认导出只含有效前缀。写出后释放原缓冲，Python 仍成功生成图片。
- 真实正演：32×24×32 物理节点、10 m 间距、CPML 6、自由表面、12 阶、dt=0.25 ms、1500 步、8 个接收器，非零记录。对 XY/XZ/YZ × 五个标量的 15 组 CUDA 原始切片逐节点与独立 CPU 配准对照；验证没有 GL 映射。单独通过 Application 后台快照导出压力切片与 Vz 记录。
- 运行/暂停/完成：257 步时记录仍借用 1500 步跨度的历史缓冲；导出不改变暂停状态或已有样本，Python 期间正常恢复推进；完成后转为自有数据仍可导出。与同配置、不执行导出的连续正演对比，全部三分量记录及九个完整波场数组一致。
- 失败与回收：无解释器、独立空环境缺 NumPy、文件被独占锁定而不可写、非法目录、非统一时间轴、重复结果均明确拒绝。受控长时子进程取消后被回收，不产生完成结果。既有数值失败状态不会被只读导出清除。
- 实际 GUI 截图检查：1600×1000 及缩小后的弹窗；后者受既有工作区最小宽度约束，实际客户区为 1110×720。修复弹窗越界，长参数区滚动，底部按钮保留。中文与图标正常，未改动其他区域布局。
- 相关既有检查通过：`trace_preview_test`、`--workspace-smoke`、`--scalar-test`（原生切片、批量提取、GL 状态/资源生命周期、体绘制及 CPML 显示）；`--solver-precision` 确认仍为 0。

这些验证支持当前最小实现的正确性，不是大规模模型内存/延迟压力测试。按照项目约定，临时测试源码、独立预览程序、截图和生成样例均在验证后清理，仅保留上述模块源码及必要部署说明。
