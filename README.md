# Wave3D（waveld-）

基于 C++17、CUDA 和 OpenGL 的三维弹性波模拟工作台。主工程只提供 **RTX 5060** 和 **RTX 2080 Ti** 两种单卡构建，默认选择 5060。

## 新机器 clone 后的操作流程

### 1. 安装开发环境

每台机器安装一次：

| 依赖 | 安装要求 |
| --- | --- |
| Visual Studio 2022 或 Build Tools 2022 | 勾选“使用 C++ 的桌面开发”，安装 MSVC v143 x64/x86 工具集和 Windows 10/11 SDK；选择与 CUDA 12.8 兼容的工具集。 |
| CUDA Toolkit 12.8 | 在 VS 安装完成后安装，并包含 Visual Studio 集成。两种显卡都使用此版本。 |
| NVIDIA 显卡驱动 | 支持本机显卡、CUDA 12.8 和 OpenGL 3.3 Core；5060 需使用支持 RTX 50 系列的驱动。 |
| CMake 3.31.x | 安装时加入 PATH。 |
| 64 位 Python | 建议使用 3.11 或 3.12，用于科研绘图和分析。 |
| Git | 用于 clone 仓库和后续更新。 |

GLFW、GLEW、GLM、Dear ImGui、ImPlot 和 UI 扩展已随 `third_party/` 提供，无需单独安装。当前构建使用 `cudart64_12.dll`，按本文安装 CUDA 12.8；CUDA 13.x 尚需调整运行库部署。编译器兼容性见 [CUDA 12.8 Windows 安装指南](https://docs.nvidia.com/cuda/archive/12.8.0/cuda-installation-guide-microsoft-windows/index.html)。

### 2. 准备 Python 环境

打开新的 PowerShell，进入实际 clone 目录：

```powershell
cd C:\你的目录\waveld-

python -m venv .venv
.\.venv\Scripts\python.exe -m pip install --upgrade pip
.\.venv\Scripts\python.exe -m pip install -r .\tools\scientific_plot\requirements.txt
```

若系统通过 `py -3.12` 启动 Python，将第一条 Python 命令改为 `py -3.12 -m venv .venv`。无需激活虚拟环境。工作台科研图导出时，选择本仓库 `.venv\Scripts\python.exe` 的完整路径。

### 3. 在 CMakeLists.txt 中选择显卡

打开根目录的 `CMakeLists.txt`，找到顶部的这一行：

```cmake
set(WAVE3D_GPU "5060")
```

按本机显卡修改，只支持以下两个值：

| 显卡 | 参数值 | 生成的 CUDA 架构 |
| --- | --- | --- |
| RTX 5060 | `"5060"` | `120` |
| RTX 2080 Ti | `"2080ti"` | `75` |

例如，2080 Ti 机器改为：

```cmake
set(WAVE3D_GPU "2080ti")
```

算力编号依据 [NVIDIA GPU Compute Capability 表](https://developer.nvidia.com/cuda/gpus)。参数值区分大小写。每次只生成选中显卡架构的设备代码，不包含通用双架构或自动识别模式。

### 4. 配置、编译并启动

按上一步修改后，两台机器均执行相同命令，无需编辑 JSON：

```powershell
$pythonExe = (Resolve-Path .\.venv\Scripts\python.exe).Path
cmake -S . -B build-windows -G "Visual Studio 17 2022" -A x64 -T "cuda=12.8" "-DPython3_EXECUTABLE=$pythonExe"
cmake --build build-windows --config Release --parallel
.\build-windows\Release\wave3d-v2.exe
```

配置输出会显示实际选择，例如 `Wave3D GPU: 5060; CUDA architecture: 120`。若修改了文件中的显卡参数，重新执行配置和构建命令即可。

上述方式使用 `CMakeLists.txt` 中的选择。如果曾对同一构建目录使用 `-DWAVE3D_GPU=...`，缓存值会优先于文件默认值；可在配置命令中增加 `-UWAVE3D_GPU` 清除该覆盖。更换 VS/CUDA 工具链时，使用新的构建目录，或使用 `cmake --fresh` 重新配置。

## 使用预设构建（可选）

如果习惯使用预设，`CMakePresets.json` 只保留两个单卡版本。预设会显式选择对应显卡，优先于 `CMakeLists.txt` 中的默认值：

| 显卡 | 配置与构建预设 | 启动路径 |
| --- | --- | --- |
| RTX 5060 | `windows-cuda-5060` | `build-windows-cuda-5060\Release\wave3d-v2.exe` |
| RTX 2080 Ti | `windows-cuda-2080ti` | `build-windows-cuda-2080ti\Release\wave3d-v2.exe` |

例如，5060 使用：

```powershell
cmake --preset windows-cuda-5060
cmake --build --preset windows-cuda-5060 --parallel
.\build-windows-cuda-5060\Release\wave3d-v2.exe
```

2080 Ti 将预设名称和启动路径中的 `5060` 换成 `2080ti`。这两个预设各自使用独立构建目录，不再提供旧的 `windows-cuda`、`windows-cuda-native` 和 `windows-ui` 预设。

## 日常更新

在仓库根目录执行；如果 `git pull` 提示本地的显卡参数修改与更新冲突，先保留并处理该修改，再继续构建：

```powershell
git pull
cmake --build build-windows --config Release --parallel
.\build-windows\Release\wave3d-v2.exe
```

使用预设时，改为对应的预设构建命令和启动路径。若更新涉及 Python 依赖，再执行一次 requirements 安装命令。

## 常见问题

| 现象 | 处理 |
| --- | --- |
| 找不到 `cmake` 或 VS2022 编译器 | 检查 CMake PATH、VS 的 C++ 工作负载，重新打开终端。 |
| 找不到 CUDA toolset、`nvcc` 或 `cudart64_12.dll` | 检查完整 CUDA 12.8 Toolkit 和 VS 集成；仅安装驱动不够。 |
| `Unsupported gpu architecture 'compute_120'` | 检查实际 Toolkit 是否为 12.8；2080 Ti 机器应选择 `2080ti`。 |
| `no kernel image is available for execution on the device` | 检查显卡参数与实际设备是否一致，重新配置并构建。 |
| 缺少 NumPy 或 Matplotlib | 在科研绘图实际使用的 Python 环境中安装 requirements。 |

主工作台默认启用 CUDA，默认关闭测试构建。`tests/` 和 `rtm_test/` 已加入 `.gitignore`，本地文件保留，但新机器 clone 后不包含这些目录；主程序构建不依赖它们。

如果已有构建目录缓存了 `BUILD_TESTING=ON`，执行一次以下命令关闭测试，再正常编译：

```powershell
cmake -S . -B build-windows -DBUILD_TESTING=OFF
```

当前环境尚未完成两种显卡上的实际编译运行验证。
