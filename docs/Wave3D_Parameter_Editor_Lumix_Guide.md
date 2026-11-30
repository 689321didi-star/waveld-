# Wave3D 参数编辑区实施指导：Lumix Inspector 源码分析

版本：1.0  
整理日期：2026-11-10  
面向对象：负责 Wave3D Dear ImGui 界面的 Codex 与开发者

## 1. 目标与边界

在已有左侧参数配置区内，实现“模型配置／观测配置／求解配置”三个页面。属性编辑行参考用户提供的 Lumix Inspector 截图：紧凑、左标签右控件、轻微圆角、细分隔线、粗体可折叠标题。

本轮不调整主体区域划分、Docking 布局、工作区控制台、右侧状态、左下生效配置、地震记录和底部信息区。不设计输出配置，也不删除现有输出逻辑。不迁移 Lumix 引擎、渲染器或实体组件系统。

本文区分三类内容：

- **源码事实**：核对了下述固定提交中的实现。
- **截图观察**：仅能从用户截图判断，不能据此确定历史版本和实际 DPI。
- **Wave3D 约定**：为当前项目制定的适配要求，不代表 Lumix 本身就是这样实现。

## 2. 证据基线与版本差异

核对仓库：[nem0/LumixEngine](https://github.com/nem0/LumixEngine)。固定提交：`9b2f82eeb5607a99b536ff48445618472fec99f5`。本文不声称该提交就是截图所属版本，也不声称它永远是仓库最新版本。

该提交内置 ImGui 的版本标识为 `1.92.7 WIP`、`IMGUI_VERSION_NUM 19265`，包含 Docking。Wave3D 应继续使用自己的现有版本，不为复制外观而直接升级或替换 ImGui。字体接口、Child 参数及部分枚举存在版本差异，代码必须按本项目头文件适配。

| 截图观察 | 核对到的源码 | 实施结论 |
|---|---|---|
| `environment` 名称框在 General 上方 | 名称编辑在 General 内，使用 InputTextWithHint | 名称框不是搜索框；不能以当前位置认定当前源码的布局 |
| Scale 只有一个值 | 当前使用 DragFloat3 | 截图可能属于另一版本，不把单值 Scale 当成通用三维输入规范 |
| Color、Intensity、Fog bottom 等字段 | 当前 Environment 注册了 Light color、Direct intensity 等不同属性 | 复用控件机制，不照搬环境组件字段 |
| Inspector 标签为棕橙色 | 保存的默认 ini 中 TabSelected 是灰色 | 截图标签颜色不能由该默认 ini 唯一还原 |
| 数字看起来是灰色输入框 | 多数实际是 DragFloat/DragScalarN | 外观像输入框，但支持拖动修改与键盘输入 |

## 3. 截图与组件映射

| 视觉元素 | 对应实现 | 备注 |
|---|---|---|
| Inspector 面板 | ImGui::Begin，窗口名含图标及 `##inspector` | Docking 外框属于全局窗口系统 |
| 对象名称 | InputTextWithHint，AutoSelectAll | 全宽文本编辑 |
| General | TreeNodeEx，DefaultOpen，临时 PushFont 粗体 | 无需独立卡片 |
| ID | Label + Text | 只读文本 |
| Position | DragScalarN，Double，3 分量，`%.3f` | 并非所有向量都采用 float |
| Rotation | ImGuiEx::InputRotation，内部 DragFloat3 | 还含弧度/角度转换与旋转约束，不能拿来直接编辑震源坐标 |
| Scale | 当前 DragFloat3，拖动速度 0.1 | 截图为单分量，版本有差异 |
| Environment 分组 | Separator + TreeNodeEx + 粗体 + Font Awesome 图标 | 有 Enabled 属性的组件还可能在标题行带 Checkbox |
| 右侧省略号 | ImGuiEx::IconButton + OpenPopup/BeginPopup | 当前组件菜单含 Remove component |
| 浮点属性 | DragFloat | 从反射元数据取得范围，修改后写回编辑器 |
| RGB 编辑和色块 | 带颜色属性的 Vec3 → ColorEdit3 | 无需手工拼装三个 RGB 输入和色块 |
| 四分量数值 | Vec4 → DragFloat4；颜色 Vec4 → ColorEdit4 | Shadowmap cascades 使用四分量编辑路线 |
| 布尔属性 | Checkbox | 仍与其他控件左边缘对齐 |
| 枚举属性 | BeginCombo + Selectable | 由属性元数据提供选项 |

Lumix 的属性绘制由 `GridUIVisitor` 访问反射属性驱动。类型决定控件，属性标记决定颜色、角度转换、范围、只读等行为。Wave3D 的字段数量和结构相对明确，可以显式绘制，不必复制该反射系统。

## 4. 最关键的布局：Label 的真实实现

源码位置：[imgui_user.inl 的 Label](https://github.com/nem0/LumixEngine/blob/9b2f82eeb5607a99b536ff48445618472fec99f5/external/imgui/imgui_user.inl#L1182)。

### 4.1 实际布局过程

1. 获取当前 `GetContentRegionAvail().x`，记为 W。
2. 计算右侧参考宽度为 0.6W，左侧文本矩形宽度为 0.4W。
3. 调用 AlignTextToFramePadding，使文本基线与控件对齐。
4. 用 ItemSize、ItemAdd 注册标签区域。
5. 用 RenderTextEllipsis 绘制文本；宽度不足时省略，悬停显示完整标签。
6. 调用 SameLine。
7. 调用 SetNextItemWidth(-1)，让下一控件填满当前行右侧。

因此“40%／60%”是布局意图，不是严格无间隙分割。SameLine 默认间隙会占空间，右侧实际宽度还受可用区域和尾部余量影响。W 是当前缩进、窗口内边距和滚动条处理后的可用宽度，不是窗口总宽。

**源码没有为这些普通属性行调用 BeginTable，也没有使用旧式 Columns。** 整齐感主要来自统一比例、相同缩进层级、统一样式和右侧填满。

### 4.2 在 Wave3D 中如何适配

- 封装一套属性行辅助方法，所有普通字段共用；不要在每个字段上硬编码坐标。
- 以 40% 标签列为初始值。先在当前左侧面板宽度与中文字体下验证。
- 同级分组维持相同缩进；不同层级会改变可用宽度，不承诺所有嵌套级别的控件都落在同一条竖线上。
- 参数名保留单位，长标签用省略与悬停提示，不让标签侵入控件。
- 数值、Combo、Checkbox、只读文本使用同一控件起点。
- 文件路径等特殊行可以独立全宽，但不要破坏普通属性行的规则。

可选实现路线：

| 路线 | 特点 | 建议 |
|---|---|---|
| 按 Lumix 的 Label 实现适配 | 最接近其布局行为；依赖 imgui_internal.h 的内部函数 | 仅在项目明确接受内部 API 时采用，集中隔离版本依赖 |
| 使用公共 API 写属性行助手 | SameLine、Dummy、DrawList 文本裁剪等组合 | 默认优先；省略文本需正确处理 UTF-8，不能按字节任意截中文 |
| 无边框两列表格 | 公共 Table API，列宽与标签对齐较易管理 | 可以作为明确的替代方案，但不能称其为 Lumix 原实现；需消除单元格额外留白 |

首次实施选定一种路线，避免三个页面分别使用三套布局。若复用内部 Label，不能只复制函数却漏掉内部头文件及版本适配。

## 5. 折叠标题、菜单和控件标识

### 5.1 分组标题

`componentTreeNode()` 先画 Separator，再切换粗体，调用带 DefaultOpen 与 AllowOverlap 的 TreeNodeEx。后者允许标题行叠放其他交互元素。它不是具有大面积背景的 Framed 标题卡片。

Wave3D 使用普通折叠标题与细分隔线。仅在标题上确有按钮时处理重叠；无菜单就不加省略号。初始展开用 DefaultOpen 或一次性条件，不要每帧强制展开而使用户无法折叠。

只在 TreeNodeEx 返回 true 时绘制内容并调用 TreePop。字体入栈和出栈不受是否展开影响，必须配对。

### 5.2 图标菜单

Lumix 的 IconButton 临时设置零 FramePadding 和透明 Button 背景，内部是 SmallButton；禁用态用 BeginDisabled，提示用 Tooltip。组件菜单依赖该引擎的业务动作。

Wave3D 只在确有“恢复本组默认值”等已定义操作时增加菜单，并明确只改待应用配置。不要复制 Remove component，也不要为视觉一致添加空菜单。

### 5.3 稳定 ID

Lumix 经常先 PushID(prop.name)，再使用隐藏标签 `##v`。可见标签由 Label 单独绘制。

Wave3D 使用稳定的业务 ID，例如 `model/grid/dx`，不要仅用翻译后的中文标签作唯一标识。页面、分组、阵列条目各自建立 ID 作用域。否则多处 `##value` 会互相抢焦点，折叠状态也可能串联。

下例仅展示组织关系，是适配示例，不是已在 Wave3D 编译验证的补丁：

```cpp
// 以下 PropertyLabel 为项目自定义助手，不是原生 ImGui API。
ImGui::PushID("model.grid.spacing");
PropertyLabel("网格间距 (m)");
bool changed = ImGui::DragScalarN(
    "##value", ImGuiDataType_Double, spacing, 3,
    spacing_drag_speed, nullptr, nullptr, "%.3f");
ImGui::PopID();
if (changed) {
    // 只更新待应用配置并标记需要校验；不要重建 GPU 会话。
    draft_dirty = true;
}
```

代码假设 spacing 是实际 double[3]。若项目类型不同，必须匹配数据类型；禁止把 float 数组传给 Double 控件。

## 6. 样式参数、颜色、字体与 DPI

### 6.1 保存配置中的样式基线

下表来自 `data/studio_default.ini`，不是从截图像素反推。数值用作未缩放参考，最终按 Wave3D 的 DPI 策略应用。

| 属性 | 值 | 影响 |
|---|---|---|
| WindowPadding | 4, 4 | 面板内容外边距 |
| FramePadding | 8, 2 | 控件内部横纵留白 |
| FrameRounding | 2 | 输入框轻微圆角 |
| FrameBorderSize | 0 | 输入控件靠填色区分，不逐项描边 |
| ItemSpacing | 4, 2 | 控件间和属性行间距离 |
| ItemInnerSpacing | 2, 4 | 多分量输入横向间隔等 |
| IndentSpacing | 21 | TreeNode 内容缩进 |
| ScrollbarSize / Rounding | 14 / 2 | 滚动条宽度与圆角 |
| GrabMinSize / Rounding | 10 / 2 | 拖动手柄 |
| WindowBorderSize | 1 | 窗口边框，不是每个属性的边框 |
| TabRounding / BorderSize | 2 / 0 | 页签外观 |

行高不应再设置一个与字体无关的常数。普通单行控件高度通常由字体高度与上下 FramePadding 构成，行间再计 ItemSpacing.y。例如 18 的字体高度、上下各 2 的 padding、行间 2，参考行节距约 24；这不是截图的实测值。

### 6.2 颜色基线

以下均为默认 ini 中 alpha=1 的数值；十六进制是取整后的近似值。

| 用途 | RGB 浮点 | 近似颜色 |
|---|---|---|
| WindowBg、ChildBg | 0.16, 0.16, 0.16 | #292929 |
| FrameBg | 0.26, 0.26, 0.26 | #424242 |
| FrameBgHovered | 0.32, 0.32, 0.32 | #525252 |
| FrameBgActive | 0.37, 0.37, 0.37 | #5E5E5E |
| Border、Separator | 0.24, 0.24, 0.24 | #3D3D3D |
| Text | 1, 1, 1 | #FFFFFF |
| TextDisabled | 0.5, 0.5, 0.5 | #808080 |

这些颜色用于解释 Lumix，**不要求覆盖 Wave3D 已定的全局主题**。若当前参数区确实需要接近截图，局部调整输入框填充与分隔线即可；保留已有页签选中色和外框风格。

### 6.3 不把保存配置当成唯一运行时真值

`studio_app.cpp` 初始化中还出现 FramePadding.y=0、ItemSpacing.y=2、ItemInnerSpacing.x=2。设置加载、主题选择和局部 PushStyleVar 都可能改变最终值。`settings.cpp` 还有 Theme_Lumix，不能将所有来源混成一份“截图精确参数”。

调试时记录参数区绘制点实际的 GetStyle() 数值，而不是只看某个配置文件。局部 Push/Pop 必须配对；WindowPadding 若用于子窗口，应在 BeginChild 之前设置。不要修改其他面板的全局样式。

### 6.4 字体与图标

该提交加载 Roboto-Light、Roboto-Bold、JetBrainsMono-Regular，并使用 Font Awesome 字体；字体尺寸结合 dpi/96。保存配置 font_size=18，代码回退值为 16，不能把二者都当成固定运行值。

Wave3D 保留现有中文字体；Roboto 本身不能解决完整中文覆盖。分组使用匹配中文的粗体资源，若没有则先使用现有可读字体，不使用重复绘制文本伪造粗体。复用已有图标字体，不为每个属性加图标。

DPI 缩放只能统一执行一次，避免已 ScaleAllSizes 后再给局部参数乘同样比例。验证 100%、125%、150% 下的中文、XYZ 控件和页签，不将截图宽度当成项目固定尺寸。

## 7. Wave3D 三页面结构

页签固定在参数区顶部：**模型配置／观测配置／求解配置**。页签下方使用独立滚动内容区，每页保持自己的滚动与折叠状态。每页内部只设必要的分组，不为每个组再嵌一层带滚动条的 Child。

三个页签必须在参数区允许的最小宽度下完整显示。依据实际中文字体测量文本与页签 padding 决定最小宽度；不依靠隐藏、换行或不断压小字体来解决。保持已有主体布局。

### 7.1 模型配置

| 分组 | 字段顺序 | 编辑约束 |
|---|---|---|
| 地下模型 | 来源 → 文件/模型类型 → Vp、Vs、ρ 来源 → 摘要 | 只显示现有支持能力，区分导入数据与派生物性 |
| 计算网格 | Nx/Ny/Nz → Δx/Δy/Δz → 物理范围 | 数量用整数；间距带 m；范围按项目定义派生 |
| 边界条件 | 顶面条件 → 其他边界 → CPML 厚度 → 高级参数 | 自由表面在此；CPML 详细项默认折叠 |

模型范围、网格数量和间距不能成为互不关联的自由输入。沿用元数据和重采样规则，明确“节点间跨度”与“单元覆盖范围”的项目约定，不随意用 NΔx 或 (N−1)Δx 替换现有定义。物理域与含 CPML/halo 的分配域分别标识。

### 7.2 观测配置

| 分组 | 字段顺序 | 编辑约束 |
|---|---|---|
| 震源 | 类型 → 位置 → 信号类型 → 主频/频带 → 幅值 → 专属参数 | 先类型后数值；按实际类型切换单位和专属字段 |
| 接收器 | 布置方式 → 位置/范围 → 数量/间距 → 记录分量 → 已有采样设置 | 由布置方式决定主输入和派生量 |

矩张量与地表牵引不得共用含义不清的“强度”字段。地表牵引的接触尺寸、载荷单位以及位置规则沿用当前实现；矩张量参数只在对应类型显示。隐藏不相关字段时不要隐式重置其草稿值，类型转换规则由业务层决定。

XYZ 统一 X、Y、Z 顺序。允许在该组首次出现多分量输入处给出简短列说明，必要时为每个分量提供提示，不能只靠红绿蓝颜色表达轴向。

### 7.3 求解配置

| 分组 | 字段顺序 | 编辑约束 |
|---|---|---|
| 数值格式 | 空间阶数 → 时间精度 → 实际传播精度 | 当前固定二阶、构建级精度只读显示 |
| 时间设置 | Δt → 总步数/模拟时长 → 校验摘要 | 明确主输入与派生值，沿用时间层约定 |
| 计算资源 | GPU 选择 → 设备信息 → 已实现的域分解能力 → 预算 | 不创建尚未实现的多 GPU 假选项 |

多 GPU 后续扩展顺序：执行模式 → 设备选择 → 自动/手动分解 → 轴或分块数量 → 子域与显存摘要。通信边界属于求解配置，不能混入物理 CPML 边界。halo 按离散格式推导，不让用户任意填写。

## 8. 数值输入与状态绑定规范

### 8.1 数值编辑

- 网格数量、步数等使用整数类型，避免 float 中转。
- UI 的 float/double 与配置字段类型一致。显示格式不能改变内部精度。
- 时间步长可显示 ms、内部存 s，但转换应集中进行，避免每帧来回转换而累计舍入或误标 dirty。
- 拖动速度按参数量级设置，不能照搬 Lumix 对所有普通 float 使用的速度 1。
- 原生 Drag 输入的拖动范围与键盘输入约束不一定完全相同；按当前 ImGui 版本检查 flags，并在业务层校验。
- 中间编辑值允许暂时不完整；在确认、失焦或应用时按既有规则处理，不在每次敲键时弹窗。
- 负数是否有效依字段决定，不设置一个通用“全部大于零”的规则。
- 时间步长、密度、位置等显示单位明确；极小数不得因 `%.3f` 显示成 0.000。

### 8.2 待应用配置与生效配置

Lumix 示例会通过 editor.setProperty 修改编辑器属性。Wave3D 必须适配自己的会话语义，不能直接照搬为“改控件即更新正在运行的求解器”。

三个页面编辑同一个待应用配置对象；左下生效配置读取当前会话的实际配置快照。切换页签、折叠分组及修改普通字段不会初始化 CUDA 或应用配置。

应用配置继续走现有统一入口。若仓库没有该入口，先报告实际结构并设计单一流程，不为每个页面各建一套初始化逻辑。运行和暂停时是否可编辑沿用已有权限，不擅自放开。

控件局部临时变量、配置草稿和活动会话须明确区分；不要每帧用活动会话值覆盖用户正在输入的草稿。

### 8.3 校验

错误紧邻字段显示；完整诊断在需要时展开。页签可带小错误标记，定位到对应页和分组。跨页检查放在相关字段及求解摘要中，例如震源位置与顶面条件兼容性。

检查状态至少区分“未检查／需重新检查／通过／不通过”。参数改变后旧结果失效，不能继续显示绿色通过。页面上的预算如尚未计算，显示“未计算”，不能显示虚构显存数值。

## 9. 推荐代码组织

不要求照抄文件名，优先服从仓库现有结构：

- 参数面板入口：绘制页签、管理页面 UI 状态、调用三个页面函数。
- 属性控件助手：标签与控件对齐、只读行、单位与提示、局部样式。
- 页面绘制：模型页、观测页、求解页，各自绑定同一草稿。
- 配置业务层：派生值、单位转换、合法性检查、应用流程，保持与绘制分离。

分组折叠使用稳定 ID；跨启动持久化是否需要以现有配置系统为准。每页一个稳定 Child ID 可保留运行期间的滚动状态。不要每帧调用 SetScrollY(0)。

不要把 GPU 枚举、大模型解析或完整数值校验无条件放进每帧绘制循环。用已有缓存与刷新事件；异步结果在 UI 线程按版本匹配后展示，不能用过期结果覆盖新草稿。

## 10. 实施顺序与交付边界

1. 检查现有 ImGui 版本、字体/DPI、参数存储、会话应用入口；列出现有字段映射。
2. 建立三个固定页签和各自滚动内容，不改业务行为。
3. 用“计算网格”做样板，完成整数 XYZ、浮点 XYZ、只读范围、标签截断与提示。
4. 调整样板行高、列宽、分组缩进；确认中文和最小面板宽度，再推广。
5. 迁移模型、观测、求解字段，保持原先字段含义和校验。
6. 补充分组条件显示、草稿状态和检查失效逻辑。
7. 构建并运行相关现有检查，提供三个页面截图及一张有长标签/错误提示的截图。

本文代码片段是组织示例，没有在用户的 Wave3D 仓库编译。本次分析检查的是 Lumix 参考源码，不代表已经审查用户最新实现。

## 11. 验收清单

### 布局与风格

- [ ] 只修改参数区内部，外部区域不移动。
- [ ] 三个页签单行完整显示，页签固定，内容滚动。
- [ ] 页面切换保留滚动、折叠和编辑值。
- [ ] 同级属性标签和控件对齐，无大小不一的临时输入框。
- [ ] 分组使用细线与紧凑标题，无新增大卡片或重复边框。
- [ ] 数值框轻微圆角、低行间距；字体没有为容纳内容被过度压小。
- [ ] 长中文标签、文件路径、三分量数值在最小面板宽度下可用。
- [ ] 100%、125%、150% DPI 无重复缩放、缺字或严重裁切。

### 行为与数据

- [ ] 反复切换页面不初始化求解器、不提交草稿、不重置输入。
- [ ] 重复标签下的控件 ID 独立，折叠与键盘焦点不串联。
- [ ] 整数、double、单位转换、极小时间步长往返正确。
- [ ] 键盘直接输入也执行项目规定的范围校验。
- [ ] 震源类型变化只显示对应字段，源位置约束保持原行为。
- [ ] 修改草稿不改变左下生效配置；应用成功后才同步活动快照。
- [ ] 检查结果随依赖字段变化失效，未知状态不伪装通过。
- [ ] GPU 信息来自实际设备；未实现的多 GPU 功能无假操作。
- [ ] 无每帧磁盘扫描、模型重载或重复 CUDA 初始化。
- [ ] 样式、字体、ID、Tree、Child 和 Tab 的 Begin/End、Push/Pop 成对。

## 12. 源码索引与复用说明

所有链接固定到同一个核对提交，避免 main 更新导致行号漂移。

| 内容 | 参考 |
|---|---|
| Inspector 窗口 | [property_grid.cpp，约 860 行](https://github.com/nem0/LumixEngine/blob/9b2f82eeb5607a99b536ff48445618472fec99f5/src/editor/property_grid.cpp#L860) |
| General、名称、位置、旋转、缩放 | [property_grid.cpp，684 行起](https://github.com/nem0/LumixEngine/blob/9b2f82eeb5607a99b536ff48445618472fec99f5/src/editor/property_grid.cpp#L684) |
| 标量属性访问器 | [property_grid.cpp，103 行起](https://github.com/nem0/LumixEngine/blob/9b2f82eeb5607a99b536ff48445618472fec99f5/src/editor/property_grid.cpp#L103) |
| Vec3、颜色、Vec4、布尔值 | [property_grid.cpp，250 行起](https://github.com/nem0/LumixEngine/blob/9b2f82eeb5607a99b536ff48445618472fec99f5/src/editor/property_grid.cpp#L250) |
| 分组与菜单 | [property_grid.cpp，599 行起](https://github.com/nem0/LumixEngine/blob/9b2f82eeb5607a99b536ff48445618472fec99f5/src/editor/property_grid.cpp#L599) |
| Label 布局 | [imgui_user.inl，1182 行起](https://github.com/nem0/LumixEngine/blob/9b2f82eeb5607a99b536ff48445618472fec99f5/external/imgui/imgui_user.inl#L1182) |
| IconButton | [imgui_user.inl，1130 行起](https://github.com/nem0/LumixEngine/blob/9b2f82eeb5607a99b536ff48445618472fec99f5/external/imgui/imgui_user.inl#L1130) |
| Environment 属性注册 | [render_module.gen.h，55 行起](https://github.com/nem0/LumixEngine/blob/9b2f82eeb5607a99b536ff48445618472fec99f5/src/renderer/render_module.gen.h#L55) |
| 字体与初始化局部样式 | [studio_app.cpp，2320 行起](https://github.com/nem0/LumixEngine/blob/9b2f82eeb5607a99b536ff48445618472fec99f5/src/editor/studio_app.cpp#L2320) |
| 保存的默认样式 | [studio_default.ini](https://github.com/nem0/LumixEngine/blob/9b2f82eeb5607a99b536ff48445618472fec99f5/data/studio_default.ini) |
| 主题函数 | [settings.cpp，777 行起](https://github.com/nem0/LumixEngine/blob/9b2f82eeb5607a99b536ff48445618472fec99f5/src/editor/settings.cpp#L777) |
| ImGui 版本标识 | [imgui.h](https://github.com/nem0/LumixEngine/blob/9b2f82eeb5607a99b536ff48445618472fec99f5/external/imgui/imgui.h) |
| 仓库许可原文 | [LICENSE](https://github.com/nem0/LumixEngine/blob/9b2f82eeb5607a99b536ff48445618472fec99f5/LICENSE) |

直接引入或改写源码片段时保留对应来源和许可说明，并核对所引文件及第三方资源的各自许可。本文推荐复用布局机制和小型助手，不把整个 Lumix 编辑器作为 Wave3D 依赖。
