"""Independent layout/model/record/stack/checkpoint checks on completed files."""
from pathlib import Path
import hashlib,json,struct,sys
import csv
import numpy as np

root=Path(sys.argv[1]);p=json.loads((root/'parameters.json').read_text());done=json.loads((root/'completion.json').read_text())
assert done['status']=='complete' and done['shots_finished']==3 and done['full_checkpoint_continuation_bitwise'] and done['source_attribute_checks_bitwise']==12
nx,ny,nz=p['shape_xyz'];shape=(nz,ny,nx);cells=nx*ny*nz
z,y,x=np.ogrid[:nz,:ny,:nx];a=480+.10*(x*10-995)+.06*(y*10-395);b=1000+.18*(x*10-995)-.08*(y*10-395)
u=.5*(1+np.tanh((z*10-a)/100));v=.5*(1+np.tanh((z*10-b)/100))
models={}
for key,base,d1,d2 in [('vp',2600,600,700),('vs',1400,400,400),('rho',2100,200,200)]:
 for kind in ['true','background']:
  data=np.fromfile(root/f'models/{kind}_{key}.f32',dtype='<f4').reshape(shape)
  expected=np.where(z*10<a,base,np.where(z*10<b,base+d1,base+d1+d2)) if kind=='true' else base+d1*u+d2*v
  np.testing.assert_allclose(data,expected.astype(np.float32),rtol=1e-7,atol=.0003)
  models[(kind,key)]=data
for kind in ['true','background']:
 np.savez_compressed(root/f'models/{kind}_model.npz',vp=models[(kind,'vp')],vs=models[(kind,'vs')],density=models[(kind,'rho')],spacing_m=[10,10,10],origin_m=[0,0,0],array_order='zyx',vp_vs_unit='m/s',density_unit='kg/m3')
del models,u,v
receivers=np.genfromtxt(root/'receivers.csv',delimiter=',',names=True)
assert len(receivers)==864 and len(np.unique(receivers['id']))==864 and np.all(receivers['z_m']==20)
assert np.all(np.diff(receivers['x_m'][:96])>0) and receivers['x_m'][96]==receivers['x_m'][0]
nonzero_late=0
for shot in range(1,4):
 for comp in ['vx','vy','vz']:
  data=[np.fromfile(root/f'shot_{shot}/{kind}_{comp}.f32',dtype='<f4').reshape(864,4000) for kind in ['true','background','residual']]
  assert all(np.isfinite(a).all() and np.any(a) for a in data)
  np.testing.assert_array_equal(data[2],(data[0].astype(np.float64)-data[1]).astype(np.float32))
  nonzero_late+=bool(np.any(data[2][:,2400:]))
for kind in ['pp','ps_x','ps_y','ps_z','illumination']:
 stack=np.fromfile(root/f'stack_{kind}.f64',dtype='<f8');assert stack.size==cells and np.isfinite(stack).all() and np.any(stack)
 summed=np.zeros(cells,dtype=np.float64)
 for shot in range(1,4):
  single=np.fromfile(root/f'shot_{shot}/{kind}.f64',dtype='<f8');assert single.size==cells and np.isfinite(single).all();summed+=single
 np.testing.assert_array_equal(stack,summed)
cp_count=0
for cp in root.glob('shot_*/checkpoints/*.w3dc'):
 with cp.open('rb') as f:
  h=f.read(192)
 assert h[:8]==b'W3DCHK1\0' and struct.unpack_from('<I',h,60)[0]==1 and struct.unpack_from('<I',h,56)[0]==12
 assert cp.stat().st_size==192+struct.unpack_from('<Q',h,64)[0]
 n=struct.unpack_from('<Q',h,16)[0]
 assert struct.unpack_from('<d',h,160)[0]==(n-.5)*p['dt'] and struct.unpack_from('<d',h,168)[0]==n*p['dt']
 cp_count+=1
assert cp_count==59
selected=root/'shot_1/checkpoints/source_1200.w3dc';cp_nonzero=False
with selected.open('rb') as f:
 h=f.read(192);nallocated=struct.unpack_from('<Q',h,32)[0];context_bytes=struct.unpack_from('<Q',h,104)[0]
 f.seek(192+context_bytes+9*(8+nallocated*4))
 for slot in range(18):
  count=struct.unpack('<Q',f.read(8))[0];arr=np.frombuffer(f.read(count*4),dtype='<f4');assert arr.size==count and np.isfinite(arr).all();cp_nonzero|=bool(np.any(arr))
assert cp_nonzero
validation={'status':'passed','model_arrays_match_independent_formulas':True,'all_record_residuals_exact':True,'nonzero_late_residual_components':nonzero_late,'stack_exact_sum_of_three_shots':True,'checkpoint_files_checked':cp_count,'selected_checkpoint_all_18_cpml_finite_and_some_nonzero':True,'checkpoint_continuation_file_bitwise':True,'recomputed_source_attribute_bitwise_checks':12}
(root/'validation.json').write_text(json.dumps(validation,indent=2),encoding='utf-8')
with (root/'manifest_sha256.txt').open('w',encoding='utf-8') as out:
 for path in sorted(root.rglob('*')):
  if path.suffix not in ['.f32','.f64','.w3dc','.npz']:continue
  digest=hashlib.sha256()
  with path.open('rb') as f:
   while block:=f.read(4*1024*1024):digest.update(block)
  out.write(digest.hexdigest()+'  '+path.relative_to(root).as_posix()+'\n')
print(json.dumps(validation))
project=Path(__file__).resolve().parents[1]
sources=[project/'rtm_test/experiment.cpp',project/'rtm_test/CMakeLists.txt']+list((project/'src/solver').glob('*'))+list((project/'include/wave3d').rglob('*.hpp'))
with (root/'source_manifest_sha256.txt').open('w',encoding='utf-8') as f:
 for path in sorted(sources):
  if path.is_file():f.write(hashlib.sha256(path.read_bytes()).hexdigest()+'  '+path.relative_to(project).as_posix()+'\n')
rows=list(csv.DictReader((root/'timings.csv').open()))
checkpoint_bytes=sum(f.stat().st_size for f in root.glob('shot_*/checkpoints/*.w3dc'))
all_bytes=sum(f.stat().st_size for f in root.rglob('*') if f.is_file())
report=['# 三层倾斜模型 RTM 实测报告','',f"已完成 3 炮。GPU：{p['gpu']}；FP32 传播、FP64 成像累加；未使用 fast-math。",'',f"物理网格 {nx}×{ny}×{nz}，分配网格 236×116×196；10 m 间距，dt={p['dt']} s，4000 步，2 s，864 个三分量接收器。",'',f"完整数值实验墙钟时间：{done['wall_s']:.3f} s（包括模型构建、正演、检查点、重算、反传、成像及原始结果写入；不含编译与最终绘图）。运行中曾生成预览图，故该值不是隔离条件下的性能基准。",'', '| 炮号 | 阶段 | 实测秒数 |','|---|---|---:|']
labels={'truth_forward':'真实模型正演','background_and_checkpoint':'背景正演与检查点（首炮含恢复验证）','reconstruction_and_reverse_image':'源波场重算、反传与成像'}
for row in rows:report.append(f"| {row['shot']} | {labels[row['phase']]} | {float(row['seconds']):.3f} |")
report+=['','检查结果：模型数组与独立公式一致；27 个记录分量文件有限且非零，残差与实际两次正演记录之差一致；三炮图像累加与单炮之和完全一致。',f"59 个检查点头、精度、时间层和文件长度检查通过，完整检查点约 {checkpoint_bytes/1024**3:.3f} GiB；所选检查点的 18 个 CPML 辅助场均有限且存在非零值。",'连续 1237 步与恢复 1200 步后继续 37 步的完整检查点逐字节一致；12 个源 P 属性重算时间点逐位一致。该验证没有覆盖全时刻图像与全时存储参考的逐位比较。',f"结果文件当前总大小约 {all_bytes/1024**3:.3f} GiB。原始文件校验和见 manifest_sha256.txt。",'', '## 图件','', '- [全部图件浏览](index.html)','- [真实与背景物性](figures/models_true_background.png)','- [震源与接收系统](figures/acquisition.png)','- [第二炮真实／背景／残差道集](figures/gathers_shot_2.png)','- [三炮累加成像](figures/imaging_xz.png)','- [深部与照明对照](figures/illumination_and_deep_image.png)','- [三方向成像切片](figures/imaging_three_planes.png)','- [波场切片](figures/wavefield_vz.png)','', '## 可接受性与限制','', '本次证明工程流程完成、恢复可重现且输出有效，不等于 RTM 成像精度验收通过。采用项目现有正时间倒序记录反传，并非完整离散传播伴随；P/S 是散度/旋度属性；仅 3 炮、有限接收孔径，近源与低波数伪影不可忽略。未启用自由表面。', '照明补偿、百分位裁剪和对数色标只用于明确标注的显示图；原始相关成像保留。图中绿色参考线来自真实界面，未参与成像。配置细节见 model_definition.json，逐项数值见 analysis.json 与 validation.json。']
(root/'REPORT.md').write_text('\n'.join(report)+'\n',encoding='utf-8')
