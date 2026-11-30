# 正演独立验证（保留原 RTM 实验）

本目录仅构建独立验证程序，没有修改生产求解器、正式应用或原 `experiment.cpp`。
`validation.cu` 复用原实验的 `Setup`，两份静态库仅传播精度宏不同。
混合精度仍是 float 存储、double 传播运算，不是完整双精度真解。

## 复现

在 `D:\ld\wave3d-v2` 使用 PowerShell：

```powershell
cmake -S rtm_test/validation -B rtm_test/validation/build -G "Visual Studio 17 2022" -A x64 -T "cuda=C:/Program Files/NVIDIA GPU Computing Toolkit/CUDA/v12.8"
cmake --build rtm_test/validation/build --config Release -j 4
$exe = 'rtm_test/validation/build/Release'
# 输出目录必须不存在；程序拒绝覆盖。依次执行，勿并行争用 GPU。
foreach ($p in @('mixed','fp32')) {
    & "$exe/validate_$p.exe" pair "rtm_test/validation/results/pair_$p"
    & "$exe/validate_$p.exe" active-state "rtm_test/validation/results/active_state_$p"
    & "$exe/validate_$p.exe" point-source "rtm_test/validation/results/point_source_$p"
    & "$exe/validate_$p.exe" physics "rtm_test/validation/results/physics_$p"
    & "$exe/validate_$p.exe" dispersion "rtm_test/validation/results/dispersion_$p"
    & "$exe/native_physics_$p.exe" --metrics-self-test
    foreach ($test in @('arrival','free-surface','cpml')) {
        & "$exe/native_physics_$p.exe" --run $test
    }
}
& "$exe/validate_mixed.exe" convergence 'rtm_test/validation/results/convergence_mixed'
& 'C:/Users/byai/AppData/Local/Programs/Python/Python314/python.exe' rtm_test/validation/analyze.py
& 'C:/Users/byai/AppData/Local/Programs/Python/Python314/python.exe' rtm_test/validation/report.py
```

本次执行顺序和真实耗时见日志；上述命令说明如何重新建立同类数据，并非伪装为多次交替测速。
要保留本次结果，请给新运行选择新的根目录，并相应修改分析脚本的 `DATA`。
依赖 Python、NumPy、Matplotlib；不需要 SciPy，不使用 GUI、渲染或 SEG-Y 重采样。

## 试验定义

1. **原 RTM 中间一炮精度对照**：200×80×160，分配236×116×196；h=10 m，dt=0.5 ms、4000步；六面CPML12、halo6、空间12阶；3层倾斜真模型和100 m平滑背景。源(995,395,40)、20 Hz Ricker、延迟0.06 s、矩张量对角各1e10 N·m；96×9接收阵，X20..1970、Y20..770、Z20，864个接收器，三分量、首样本dt、每步记录。与原实验 `parameters.json` / `receivers.csv` 一致。不重跑反传或成像。
2. **活动期/晚期完整状态**：0.6 s（1200步）和2 s（4000步），各自比较9场、18紧凑CPML状态和3C归档前缀；速度在n·dt，应力在(n−1/2)·dt。解析时逐数组分块，不混合物理单位。
3. **周期平面波**：64×8×8、h10 m、无CPML、halo6，Vp3000/Vs1500/ρ2200；P沿X、S沿X偏振Y，振幅1e−4 m/s。解析初值正确设置交错空间和负半步应力；dt0.25 ms、800步。每周期点数16、8、5.333、3.556、2.783，既对比连续解析波，也对比本差分格式的离散傅里叶解。周期ghost复制只存在于验证驱动，未改变传播公式。不同波数对应不同频率，不冒充原20 Hz宽带点源。
   另有**实际各向同性点源绝对幅值检查**：91³、h10 m、六面CPML12、halo6；Vp3000/Vs1500/ρ2200。源(450,450,450)、对角各1e10、Ricker20 Hz/延迟0.06 s；接收(570,450,450)/(690,450,450)，dt0.25 ms、840步，首样本dt。对球面P波势解求导，按同一交错插值计算解析Vx，不做增益/时间拟合。
4. **水平界面解析检查**：上层Vp3000/Vs1500/ρ2200，下层Vp4200/Vs2300/ρ2500，界面Z800，初始右行Ricker平面脉冲中心Z300，主频20 Hz。XY周期、Z两端物理厚度120 m的CPML；Z域0..2000，h10/5，8×8横截面。P1800步、S2800步，dt0.25 ms。接收Z500/1100；比较速度反射系数 `(Z1-Z2)/(Z1+Z2)` 和透射系数 `2Z1/(Z1+Z2)`，Z=ρc。解析记录明确包含现有接收器对交错位置的平均，不做拟合缩放或人为平移。
5. **水平/倾斜界面网格收敛**：独立小域300×120×400 m，界面Z=200（水平）或200+0.1(X−150)+0.06(Y−60)；上下层2600/1400/2100和3200/1800/2300。h10/5/2.5，三次使用相同dt0.125 ms、2800步、物理CPML厚120 m、halo6、12阶。源(150,60,60)、20 Hz Ricker、延迟0.06 s、对角各1e10；25接收器X30..270、步10、Y60、Z40。全部混合精度。此收敛试验含点源离散、材料界面离散、插值和CPML离散，不声称单独隔离台阶散射。
6. **现有物理检查**：原 `tests/physics_benchmark.cpp` 原样分别链接两种精度，运行指标自检、P/S走时、自由面牵引及CPML有/无吸收对照。沿用既有阈值，不能把这些较宽的工程阈值称为本轮新设生产验收门槛。

## 数据格式与边界

- `.f32` 小端IEEE float32；记录 `[receiver][sample]`，三分量独立文件；平面波 `[9 components][64 x samples]`。
- `.w3dc` 使用现有完整检查点格式，独立保存CPML；本轮不改变格式。不同传播精度身份不能互相恢复，分析仅只读比较数组。
- 误差统计float64：绝对最大/RMS、相对L2、相对峰值、振幅和相关/频域相位。逐窗口分母至少使用对应分量全时峰值的1e−8及1e−30绝对底线；逐点相对误差不作主指标。
- 后期低能量状态必须同时查看绝对幅值；本轮不把大相对误差自动视作失败，也不因为绝对值小而自动验收。
- `early`=0..0.25 s；`reflected`=0.25..1.2 s（包含反射/转换等，非分离的纯反射）；`late`=1.2..2 s；弱道为晚窗非近零道能量的低四分位。相位统计排除能量低于窗口最强道1e−3者，相关峰抛物线时差只是亚采样估计。
- 收敛比较的0.13 s后窗口仍可能包含直达S波/尾波，未做纯反射分离；未将最细网格当解析真解。
- 只给出测到的求解批次墙钟，不提供内核事件计时或正式速度验收结论；本轮未做交替多次功耗受控基准。
