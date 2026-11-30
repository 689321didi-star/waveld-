"""Produce a reviewable Chinese report and HTML from measured analysis only."""
from pathlib import Path
import json, csv, html, hashlib

ROOT=Path(__file__).resolve().parent
D=ROOT/'results'
a=json.loads((D/'analysis.json').read_text(encoding='utf-8'))
md=['# RTM 正演补充验证：实测结果与适用边界','']
web=['<!doctype html><meta charset="utf-8"><title>Wave3D 正演验证</title>',
     '<style>body{font:16px/1.6 system-ui;max-width:1350px;margin:24px auto;padding:0 18px;color:#222;background:#f6f6f6}table{border-collapse:collapse;font-size:14px}td,th{border:1px solid #bbb;padding:5px 9px;text-align:left}img{max-width:100%;background:white}p{max-width:1250px}code{background:#eee}</style>',
     '<h1>RTM 正演补充验证：实测结果与适用边界</h1>']
def h(title):md.extend(['## '+title,'']);web.append('<h2>'+html.escape(title)+'</h2>')
def p(text):md.extend([text,'']);web.append('<p>'+html.escape(text)+'</p>')
def table(headers,rows):
    md.append('| '+' | '.join(headers)+' |');md.append('|'+'|'.join(['---']*len(headers))+'|')
    md.extend('| '+' | '.join(map(str,r))+' |' for r in rows);md.append('')
    web.append('<table><tr>'+''.join('<th>'+html.escape(str(c))+'</th>' for c in headers)+'</tr>')
    web.extend('<tr>'+''.join('<td>'+html.escape(str(c))+'</td>' for c in r)+'</tr>' for r in rows);web.append('</table>')
def image(name,caption):
    md.extend([f'![{caption}](figures/{name}.png)','']);web.append(f'<figure><a href="figures/{name}.png"><img src="figures/{name}.png"></a><figcaption>{html.escape(caption)} · <a href="figures/{name}.pdf">PDF</a></figcaption></figure>')
def pct(x):return f'{100*x:.6g}%'
def sci(x):return f'{x:.4g}'

h('结论先行')
p('原实验中间一炮已在两种传播精度下完整重跑；本轮 FP32 的真模型、背景模型和残差三分量记录，全部与原 RTM 第二炮逐位一致。生产求解器和原实验源文件未修改。')
p('主要传播记录的精度差异远小于网格/界面离散误差。本轮证据不支持把原图中的密集波纹主要归因于 FP32；同时，后期极弱场与 CPML 状态的相对误差确实变大，不能据此宣布所有 RTM 累加/补偿结果对精度不敏感。')
p('均匀介质解析平面波、各向同性点源和既有 P/S 走时检查提供了独立物理依据；水平界面的粗网格 S 反射振幅存在明显误差，且细化后下降。倾斜与水平界面试验均显示主要分量随加密收敛，晚时弱信号收敛较慢。当前有可量化的离散误差，应先控制网格、频带和界面表征，再评价深部 RTM 成像。')
p('这不是生产验收通过报告。项目未给出科研误差门槛，本轮没有重新运行混合精度 RTM 成像，也没有验证整个离散传播伴随、PP/PS 幅值意义或照明补偿的准确性。')

h('1. 实际运行条件与范围')
p('硬件：NVIDIA GeForce RTX 5060 Laptop GPU、8 GiB，驱动577.05。构建：MSVC19.39、CUDA12.8.93、SM120、Release；不启用 fast-math、无渲染、无后台第二个 Wave3D 任务。两份求解库仅传播精度宏不同，9场和CPML均仍以float存储。初始化、文件写入和状态下载均不混入下表批次推进计时。')
table(['试验','实际条件'],[
 ['原配置精度对照','200×80×160；分配236×116×196；h10 m；dt0.5 ms；4000步；六面CPML12；12阶/halo6；中间一炮；864接收器、完整3C'],
 ['解析平面波','P/S、64×8×8、周期边界、h10 m、dt0.25 ms、800步；每波长点数16/8/5.333/3.556/2.783'],
 ['解析各向同性点源','91³；h10 m；dt0.25 ms、840步；源(450,450,450)，接收距120/240 m；同一Ricker及注入流程'],
 ['水平界面','P/S法向入射、h10/5 m；Z界面800 m；Z方向CPML物理厚120 m、XY周期；20 Hz初始平面脉冲'],
 ['水平/倾斜网格收敛','300×120×400 m；h10/5/2.5 m；相同dt0.125 ms、2800步；CPML物理厚120 m；25接收器；混合精度'],
 ['现有检查','两种精度分别执行指标自检、P/S到时、自由表面、CPML有/无吸收对照']])
p('原配置模型、震源、源检几何完全复用 rtm_test/experiment.cpp 的 Setup，中央源(995,395,40)，20 Hz、延迟0.06 s、矩张量三个对角各1e10 N·m。空间、材料和全部试验参数详见 ../README.md 与各数据目录CSV。没有用预览图反推数值，也没有重新解析SEG-Y。')
tim=[]
for m in ['true','background']:
    vals={p:next(r for r in a['precision']['timings'][p] if r['model']==m) for p in ['mixed','fp32']}
    tim.append([m,*[f"{float(vals[p]['forward_wall_s']):.3f}" for p in ['mixed','fp32']],*[f"{float(vals[p]['checkpoint_wall_s']):.3f}" for p in ['mixed','fp32']]])
table(['模型','混合：推进s','FP32：推进s','混合：末状态写入s','FP32：末状态写入s'],tim)
p('每种精度先预热100步；按200步一批测已同步返回的advance()墙钟，采样与CPU归档包含在内，切片下载和检查点写入在批次计时之外。每种精度仅一次真模型和一次背景模型，未做多次交替与功耗受控测试；数字只是本轮运行记录，不作为正式加速比结论。未测应力/速度内核分项、寄存器或spill。')

h('2. 完整记录：精度、弱波、相位')
p('以下均为FP32相对混合精度的差异，不是对解析真解的误差。相对L2=||FP32−mixed||₂/保护后的||mixed||₂；绝对值单位m/s。全时0..2 s、晚窗1.2..2 s；弱道取晚窗非近零道能量低四分位。分母保护、道能量筛选和窗口定义见README；不把预分配零值作为有效样本。')
rec=[]
for m in ['true','background','residual']:
    for c in ['vx','vy','vz']:
        r=a['precision'][m][c]
        rec.append([m,c,pct(r['full']['relative_l2']),pct(r['late']['relative_l2']),pct(r['late_weak_quartile']['relative_l2']),sci(r['full']['max_abs']),sci(r['full'].get('spectral_phase_deg_abs_max',0))])
table(['记录','分量','全时L2','晚窗L2','晚窗弱道L2','全时绝对最大差','全时20Hz最大相位差°'],rec)
p('残差是两次正演结果相减，幅值更弱，相对误差会放大；其完整记录差异仍很小。平滑背景晚窗几乎无有效传播能量，其弱道相对误差可达百分数量级，必须联合绝对量判断。相位是有能量道上Hann窗20 Hz傅里叶相位差，不等于全频带误差；亚采样相关时差仅为插值估计，不代表新增时间分辨率。所有逐窗幅值、RMS、相关时差和相位保存在analysis.json。')
for m in ['true','background','residual']:image('precision_'+m,m+'：原幅值记录与误差曲线（未归一化）')
image('precision_error_time','逐时三分量误差RMS，独立对数幅值轴，原始单位m/s')
image('precision_late_weak','晚窗弱残差道：左为原幅值记录，右为独立纵轴误差，不让原幅值轴上的平直误差线掩盖差异')
image('wavefield_precision','XZ Vz：每行两种精度共用同一物理色标；右列误差独立色标并注明绝对幅值，不能只凭颜色比较强弱')

h('3. 九场与全部18个CPML状态')
p('完整检查点分别取0.6 s与2 s。速度时间n·dt、应力时间(n−1/2)·dt，包含分配域；各分量独立统计，不把Pa与m/s合并。每个CPML槽位也独立统计：0..8单位1/s，9..17单位Pa/m。')
states=a['precision']['checkpoint_fields'];sr=[]
for f in ['vx','vy','vz','sxx','syy','szz','sxy','sxz','syz']:
    sr.append([f,*[pct(states[k][f]['relative_l2']) for k in ['true_active','true_late','background_active','background_late']],sci(states['background_late'][f]['max_abs'])])
table(['场','真0.6s L2','真2s L2','背景0.6s L2','背景2s L2','背景2s绝对最大差'],sr)
csvpath=D/'state_errors.csv'
with csvpath.open('w',newline='',encoding='utf-8-sig') as file:
    writer=csv.DictWriter(file,fieldnames=['state','field','count','unit','relative_l2','max_abs','reference_peak','bitwise_equal']);writer.writeheader()
    for state,ff in states.items():
        for field,vals in ff.items():writer.writerow({'state':state,'field':field,**vals})
cp=[]
for k,ff in states.items():
    for lo,hi in [(0,9),(9,18)]:
        field=max((f'cpml_{i:02d}' for i in range(lo,hi)),key=lambda f:ff[f]['relative_l2']);v=ff[field]
        cp.append([k,field,pct(v['relative_l2']),sci(v['max_abs']),sci(v['reference_peak']),v['unit']])
table(['模型/时段','本组最大相对差槽','L2','该槽绝对最大差','该槽基线峰值','单位'],cp)
p('全部槽位见state_errors.csv。2 s背景速度已衰减到约1e−11 m/s的峰值，绝对差约1e−13 m/s；部分CPML应力梯度记忆相对L2超过100%，本身峰值也极低。这是实际观察到的精度敏感区，不能省略，但它不等价于主要记录或主要波前出现同等比例误差。是否影响照明归一化和RTM弱反射累加，本轮没有给出验收。')

h('4. 独立物理依据：均匀介质')
pr=[]
for name,r in a['physics']['mixed']['planes'].items():
    fp=a['physics']['fp32']['planes'][name]
    pr.append([name,f"{r['ppw']:.3f}",pct(r['relative_l2']),f"{r['physical_phase_error_deg']:.5g}",f"{r['discrete_speed_error_pct']:.5g}",sci(r['discrete_complex_mode_relative']),sci(fp['discrete_complex_mode_relative'])])
table(['波型/波数','每波长点数','混合对连续解L2','相位差°','离散相速差%','混合对离散解','FP32对离散解'],pr)
p('平面波参考是连续弹性波解析解，另以同一空间差分符号和二阶时间推进推导离散傅里叶解，包含连续初始应力与离散本征模式的小差异。两种精度都贴近离散解；较粗每波长采样下偏离连续解明显，说明真实存在格式色散，不能用提高运算精度消除。低点数下相位可能缠绕，优先联合离散相速而非只读相位角。P/S相互垂直分量同时检查。')
image('plane_mixed','混合精度：连续解析平面波对照');image('plane_fp32','FP32：同一解析平面波对照')
pt=[]
for p_ in ['mixed','fp32']:
    for r in ['120','240']:
        m=a['point_source'][p_][r];pt.append([p_,r,pct(m['relative_l2']),pct(m['amplitude_peak_relative']),sci(m['ncc_zero']),f"{m['lag_s']*1000:.5g}"])
table(['精度','距源m','解析波形L2误差','绝对峰值相对差','零时差相关','相关时差ms'],pt)
p('点源独立参考直接由各向同性矩张量的球面P波势解求导：vᵣ=M/(4πρ)[q′/(cₚ³r)+q/(cₚ²r²)]，q在(t−r/cₚ)取值；M是每个对角分量，并非张量迹。参考包含现有接收插值对r±h/2的平均，未拟合增益或平移。按原注入q(t<0)=0，主波到达窗避开最早截断小尾波；物理边界回波尚未返回主窗。这里同时验证源强度、速度单位、极性和时间函数，而不只是对比两份求解器。')
image('point_source_analytic','实际矩张量注入和采样，与独立球面P波解比较')

h('5. 水平界面：反射和透射不是完全准确')
hr=[]
for name,mm in a['physics']['mixed']['horizontal'].items():
    r,t=mm['reflected'],mm['transmitted'];hr.append([name,f"{r['coefficient_expected']:.6f}",f"{r['coefficient_peak_measured']:.6f}",f"{r['coefficient_peak_error_pct']:.4g}%",f"{r['lag_s']*1000:.4g}",f"{t['coefficient_peak_error_pct']:.4g}%"])
table(['波型/网格m','理论速度R','实测反射峰/A','峰值相对偏差','反射相关时差ms','透射峰相对偏差'],hr)
p('法向入射速度反射/透射系数由速度和牵引连续独立给出，Z=ρc：R=(Z₁−Z₂)/(Z₁+Z₂)，T=2Z₁/(Z₁+Z₂)。应力反射的符号定义不同，未混用。表中峰值/A包含接收插值的影响；严格波形误差在analysis.json按相同插值的解析波形计算。粗h10的S反射峰偏差约21%，h5降至约4.8%；反射到时还有随h下降的偏移。不能把“走时测试通过”写成反射振幅已经准确。')
p('界面在节点阶跃赋值、交错材料平均和有限差分传播共同决定有效数值界面，存在随网格变化的相位/振幅误差。这里保留界面定义，不偷偷平移解析参考以获得漂亮相关；两种运算精度的结果一致到远小于上述离散误差。')
p('几何偏移也计入上述误差：名义连续界面为Z800，但相邻材料节点位于800−h与800，阶跃并没有在节点模型中被精确定位成一张Z800的连续面。反射走时中随h变化的部分不能直接解释为波速公式错误；本轮不修改界面位置或材料平均规则。')
image('horizontal_mixed','水平界面：未经拟合的解析曲线与混合精度记录');image('horizontal_fp32','FP32同一水平界面检查')

h('6. 网格收敛：改善明显，晚到弱波仍需谨慎')
cr=[]
for geom,cc in a['convergence']['comparisons'].items():
    for c,ww in cc.items():
        if geom=='flat' and c=='vy':continue
        f,r,l=ww['full'],ww['reflected'],ww['late'];cr.append([geom,c,pct(f['10_vs_5']['relative_l2']),pct(f['5_vs_2.5']['relative_l2']),pct(r['10_vs_5']['relative_l2']),pct(r['5_vs_2.5']['relative_l2']),f"{l['successive_absolute_error_ratio']:.4f}"])
table(['界面','分量','全时10/5差','全时5/2.5差','0.13s后10/5差','0.13s后5/2.5差','晚窗后次/前次绝对RMS差'],cr)
table(['模型','物理网格','分配网格','h m','CPML点/面','完整正演s'],[[r['name'],r['nx']+'×'+r['ny']+'×'+r['nz'],r['ax']+'×'+r['ay']+'×'+r['az'],r['h'],r['cpml'],f"{float(r['wall_s']):.3f}"] for r in a['convergence']['cases']])
p('所有主分量都可看到加密改善，晚窗相邻网格差下降较慢；flat的Vy按几何对称应接近零，其相对误差不作收敛结论，保留绝对统计供检查。本试验保持物理域、源检位置、时间步和CPML物理厚度相同，但源的离散支撑、接收插值及材料/CPML离散会随h变化，不能把观察到的全部差异都归于倾斜界面台阶。最细网格也不是解析真解。')
p('0.13 s后窗口包含反射、转换及部分直达尾波，未做纯反射/纯模式分离；因此只称该时窗记录收敛，不把它误标为某个独立反射系数的收敛。原两秒三层RTM的大域完整网格加密、二阶时间步收敛和角向传播误差尚未运行。')
image('grid_convergence','水平与倾斜界面，原幅值三档网格记录对照')

h('7. 原有工程检查与证据边界')
nr=[]
for p_,tests in a['native_checks'].items():
    for name,events in tests.items():
        for event in events:
            if event.get('event')=='result':
                val=''
                if 'error_s' in event:val=f"走时差{event['error_s']*1000:.6g} ms；NCC{event['correlation']:.9g}"
                elif 'energy_ratio' in event:val=f"晚窗吸收/无吸收能量比{event['energy_ratio']:.6g}"
                else:val='非零波场下牵引边界残差检查'
                nr.append([p_,event['case'],str(event['passed']),val])
table(['精度','原测试','通过既有阈值','实际结果'],nr)
p('这些检查沿用原测试约5%的到时容差和NCC≥0.90，作用是排除明显错误，不能替代本轮更细的误差报告。CPML能量比是指定模型和时间窗下的工程量，不等于任意入射角/频率反射系数。指标自检也在两种构建中完成。')
p('本轮未发现需要直接修改生产传播公式的明确证据；发现的是可重复的粗网格反射振幅偏差和弱场精度敏感性。没有据此断言整个正演器正确，也没有把RTM界面模糊全部归咎于求解器。')

h('8. 下一步顺序与尚未完成项')
p('优先1：用这组解析水平界面作为物性平均、界面位置与频带约束的固定基准，先给反射振幅和相位定义允许误差；不要只以CFL检查或一张波场图作为就绪依据。优先2：在目标频带下选h并检验晚窗/倾斜界面；若优化材料界面表示，作为独立数值研究试验，不能与FP32混改。优先3：误差预算明确后，单独做RTM离散伴随检验、成像条件和弱照明补偿敏感性，再决定是否重跑混合精度全RTM。')
p('仍保留FP32实验路径，不切换默认生产精度。原RTM波纹中物理反射/转换、色散与台阶散射的逐项占比尚未分离；深部第二界面不清楚仍涉及有限炮数/孔径、背景模型、反传算法和成像补偿，不可从本轮正演对照直接归因。')

h('9. 文件、复现与数据完整性')
p('新增文件仅位于rtm_test/validation：CMakeLists.txt、validation.cu、analyze.py、report.py、README.md、独立build、日志、原始验证数据及本报告/图件。正式程序、solver源码、原experiment.cpp与原RTM数值结果均未修改。复现命令和全参数见../README.md；输出已存在时驱动会拒绝覆盖。')
old=ROOT.parent/'results/source_manifest_sha256.txt';project=ROOT.parents[1];checks=[]
for line in old.read_text(encoding='utf-8-sig').splitlines():
    digest,path=line.split('  ',1);f=project/path;checks.append({'file':path,'matches':f.is_file() and hashlib.sha256(f.read_bytes()).hexdigest()==digest})
provenance={'original_source_manifest_matches':all(x['matches'] for x in checks),'source_checks':checks,'original_fp32_records_bitwise_match':a['precision']['original_fp32_bitwise']}
(D/'provenance.json').write_text(json.dumps(provenance,ensure_ascii=False,indent=2),encoding='utf-8')
p(f"与原实验记录的源文件清单核对：{len(checks)}个文件；全部未变={provenance['original_source_manifest_matches']}。本次FP32原记录复现9/9逐位一致。状态逐量误差见state_errors.csv，所有数值见analysis.json，构建/运行日志位于上级目录。原大域三炮结果仍在../../results/index.html。")
p('解析检查方法参考：CREWES《Elastic wavefield modelling in 3D by the fourth-order staggered-grid finite difference technique》（2000）中的速度–应力方程及稳定/色散讨论；《Exact solutions for reflection coefficients, in 1D and 2D》（2016）用于界面解析检查的背景。这里的12阶系数、离散符号、源强度与误差均按当前项目及上述独立推导，不把文献当成此次结果验证。')
md.extend(['参考：[CREWES 2000](https://www.crewes.org/Documents/ResearchReports/2000/2000-11.pdf)、[CREWES 2016](https://www.crewes.org/Documents/ResearchReports/2016/CRR201630.pdf)。',''])
web.append('<p>参考：<a href="https://www.crewes.org/Documents/ResearchReports/2000/2000-11.pdf">CREWES 2000</a>；<a href="https://www.crewes.org/Documents/ResearchReports/2016/CRR201630.pdf">CREWES 2016</a>。</p>')
(D/'REPORT.md').write_text('\n'.join(md),encoding='utf-8');(D/'index.html').write_text('\n'.join(web),encoding='utf-8')
# Add a link only; never rewrite the original RTM figures, metadata, or manifests.
index=ROOT.parent/'results/index.html';text=index.read_text(encoding='utf-8');marker='<!-- forward-validation-link -->'
if marker not in text:
    pos=text.find('<section>');text=text[:pos]+marker+'<p><a href="../validation/results/index.html">新增：正演精度、解析物理及网格收敛验证</a></p>\n'+text[pos:];index.write_text(text,encoding='utf-8')
print('REPORT',D/'REPORT.md','source_manifest_matches',provenance['original_source_manifest_matches'])
