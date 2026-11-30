"""Plot saved physical arrays only; no screenshots, no alteration of raw outputs."""
import json
from pathlib import Path
import sys
import hashlib
import numpy as np
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt

root=Path(sys.argv[1]).resolve()
p=json.loads((root/'parameters.json').read_text())
nx,ny,nz=p['shape_xyz']; nt=p['nt']; dt=p['dt']; shape=(nz,ny,nx)
figures=root/'figures';figures.mkdir(exist_ok=True)
plt.rcParams.update({'font.size':10,'axes.titlesize':11,'axes.linewidth':.7,'lines.linewidth':.8,'savefig.dpi':180,'pdf.fonttype':42,'svg.fonttype':'none'})
X=np.arange(nx)*10;Y=np.arange(ny)*10;Z=np.arange(nz)*10;t=p['first_time']+np.arange(nt)*dt
geometry=np.genfromtxt(root/'receivers.csv',delimiter=',',names=True)
def volume(path,dtype='<f4'):
 a=np.fromfile(path,dtype=dtype);assert a.size==nx*ny*nz and np.isfinite(a).all(),path
 return a.reshape(shape)
def save(fig,name):
 fig.savefig(figures/(name+'.png'),bbox_inches='tight');fig.savefig(figures/(name+'.pdf'),bbox_inches='tight');plt.close(fig)

def draw_wavefield_snapshots():
 """Per-panel absolute-peak normalization, with physical reference amplitudes."""
 from matplotlib.colors import Normalize
 steps=[400,800,1200,2000];extents=[[-5,X[-1]+5,-5,Y[-1]+5],[-5,X[-1]+5,Z[-1]+5,-5],[-5,Y[-1]+5,Z[-1]+5,-5]]
 dimensions=[(ny,nx),(nz,nx),(nz,ny)]
 def read(component,step,axis):
  a=np.fromfile(root/f'shot_2/wavefield/{component}_{step}_{axis}.f32',dtype='<f4').reshape(dimensions[axis])
  if not np.isfinite(a).all():raise ValueError('Nonfinite wavefield snapshot')
  return a
 def colorbar(fig,axes,image,label):
  bar=fig.colorbar(image,ax=axes,label=label,shrink=.88,pad=.025)
  bar.set_ticks([-1,-.5,0,.5,1]);bar.update_ticks()
 velocity={(step,axis):read('vz',step,axis) for step in steps for axis in range(3)}
 velocity_scales=[];norm=Normalize(-1,1);fig,axs=plt.subplots(4,3,figsize=(14,14),layout='constrained')
 for row,step in enumerate(steps):
  for axis in range(3):
   a=velocity[step,axis];reference=float(np.max(np.abs(a)));velocity_scales.append({'step':step,'axis':['XY','XZ','YZ'][axis],'reference_amplitude':reference})
   ax=axs[row,axis];image=ax.imshow(a/(reference if reference>0 else 1.),extent=extents[axis],origin='lower' if axis==0 else 'upper',cmap='RdBu_r',norm=norm,aspect='equal')
   ax.set(title=f'{["XY Z=600","XZ Y=400","YZ X=1000"][axis]} m\nt={step*dt:.2f} s\nA={reference:.3e} m/s',xlabel=('Y' if axis==2 else 'X')+' (m)',ylabel=('Y' if axis==0 else 'Z')+' (m)')
 assert all(ax.images[0].norm is norm for ax in axs.flat)
 fig.suptitle('Vz · per-panel peak normalization · A = max |Vz|',fontsize=12)
 colorbar(fig,axs,image,'Vz / A (dimensionless)');save(fig,'wavefield_vz')
 pressure={step:read('pressure',step,1) for step in steps};pressure_scales=[]
 p_norm=Normalize(-1,1);fig,axs=plt.subplots(1,4,figsize=(16,5),layout='constrained')
 for ax,step in zip(axs,steps):
  a=pressure[step];reference=float(np.max(np.abs(a)));pressure_scales.append({'step':step,'axis':'XZ','reference_amplitude':reference})
  image=ax.imshow(a/(reference if reference>0 else 1.),extent=extents[1],origin='upper',cmap='RdBu_r',norm=p_norm,aspect='equal')
  ax.set(title=f'Pressure t={(step-.5)*dt:.6g} s\nA = {reference:.3e} Pa',xlabel='X (m)',ylabel='Z (m)')
 assert all(ax.images[0].norm is p_norm for ax in axs)
 fig.suptitle('Pressure · per-panel peak normalization · A = max |pressure|',fontsize=12)
 colorbar(fig,axs,image,'Pressure / A (dimensionless)');save(fig,'wavefield_pressure')
 return {'policy':'per-panel absolute-peak normalization u/A, A=max(abs(u)); zero panels remain zero',
  'percentile_clipping':False,'per_panel_normalization':True,'vz':{'unit':'m/s','vmin':-1,'vmax':1,'panels':12,'panel_scales':velocity_scales},
  'pressure':{'unit':'Pa','vmin':-1,'vmax':1,'panels':4,'panel_scales':pressure_scales}}

def write_html(statistics):
 html=['<!doctype html><meta charset="utf-8"><title>Wave3D RTM experiment</title><style>body{max-width:1400px;margin:24px auto;font-family:Arial;background:#eee;color:#222}img{max-width:100%;background:white}section{margin-bottom:28px}pre{white-space:pre-wrap}</style><h1>Wave3D · 三层倾斜模型 RTM 实验</h1><p>真实数据重绘；FP32 传播、FP64 成像累加。现有正时间倒序记录反传流程，不是完整离散伴随。</p>']
 for name in ['models_true_background','acquisition','gathers_shot_1','gathers_shot_2','gathers_shot_3','wiggle_and_single_trace','wavefield_vz','wavefield_pressure','imaging_xz','illumination_and_deep_image','imaging_three_planes','pp_depth_profiles']:
  caption=''
  if name in ('wavefield_vz','wavefield_pressure'):
   key='vz' if name=='wavefield_vz' else 'pressure';scale=statistics['display']['wavefield_color_scale'][key]
   caption=f'<p>逐图归一化：每个面板除以自身绝对峰值 A，色标为无量纲 −1～1，标题标出 A（{scale["unit"]}）。红色为正、蓝色为负，白色接近零；无百分位裁剪。用于观察波场形态，各面板相同颜色不代表相同绝对振幅，微弱信号也会被放大。</p>'
  image=figures/(name+'.png');version=hashlib.sha256(image.read_bytes()).hexdigest()[:12]
  html.append(f'<section><h2>{name}</h2>{caption}<a href="figures/{name}.png?v={version}"><img src="figures/{name}.png?v={version}"></a><p><a href="figures/{name}.pdf?v={version}">PDF</a></p></section>')
 html.append('<h2>实际运行与验证</h2><pre>'+json.dumps(statistics['completion'],indent=2)+'</pre>')
 (root/'index.html').write_text('\n'.join(html),encoding='utf-8')

if '--wavefields-only' in sys.argv:
 statistics=json.loads((root/'analysis.json').read_text(encoding='utf-8'))
 statistics['display']['wavefield_color_scale']=draw_wavefield_snapshots()
 (root/'analysis.json').write_text(json.dumps(statistics,indent=2),encoding='utf-8');write_html(statistics)
 print(json.dumps(statistics['display']['wavefield_color_scale']));sys.exit(0)
def interface(x,y,number):return (480+.10*(x-995)+.06*(y-395)) if number==0 else (1000+.18*(x-995)-.08*(y-395))
def xz(ax,a,title,cmap='viridis',signed=False,overlay=True,limit=None):
 section=a[:,ny//2,:]
 if signed:
  limit=limit or max(float(np.percentile(np.abs(section),99.5)),1e-30);im=ax.imshow(section,extent=[-5,X[-1]+5,Z[-1]+5,-5],cmap=cmap,vmin=-limit,vmax=limit,aspect='equal')
 else:im=ax.imshow(section,extent=[-5,X[-1]+5,Z[-1]+5,-5],cmap=cmap,aspect='equal')
 if overlay:
  for k in range(2):ax.plot(X,interface(X,Y[ny//2],k),'--',color='lime',lw=.9)
 ax.set(title=title,xlabel='X (m)',ylabel='Z (m)');return im

if '--shot-image' in sys.argv:
 shot=int(sys.argv[sys.argv.index('--shot-image')+1]);images={key:volume(root/f'shot_{shot}/{key}.f64','<f8') for key in ['pp','ps_x','ps_y','ps_z','illumination']}
 floor=.01*float(np.median(images['illumination'][20:]));normalized=images['pp']/(images['illumination']+max(floor,np.finfo(float).tiny))
 fig,axs=plt.subplots(2,3,figsize=(15,10),layout='constrained')
 for ax,key in zip(axs.flat,['pp','ps_x','ps_y','ps_z','illumination','normalized_pp']):
  im=xz(ax,normalized if key=='normalized_pp' else images[key],f'Shot {shot} {key}',cmap='magma' if key=='illumination' else 'RdBu_r',signed=key!='illumination');fig.colorbar(im,ax=ax,shrink=.6)
 save(fig,f'imaging_shot_{shot}');sys.exit(0)

models={}
fig,axs=plt.subplots(2,3,figsize=(15,9),layout='constrained')
for row,kind in enumerate(['true','background']):
 for col,key in enumerate(['vp','vs','rho']):
  a=volume(root/'models'/f'{kind}_{key}.f32');models[(kind,key)]=a
  im=xz(axs[row,col],a,f'{kind.title()} {key} · Y={Y[ny//2]:g} m');fig.colorbar(im,ax=axs[row,col],label='kg/m³' if key=='rho' else 'm/s',shrink=.7)
save(fig,'models_true_background')
fig=plt.figure(figsize=(12,6));ax=fig.add_subplot(121,projection='3d'); xx,yy=np.meshgrid(X[::4],Y[::3])
for k,color in enumerate(['#5d93b7','#a87b4b']):ax.plot_surface(xx,yy,interface(xx,yy,k),color=color,alpha=.55,linewidth=0)
ax.scatter(geometry['x_m'][::4],geometry['y_m'][::4],geometry['z_m'][::4],s=2,c='black')
ax.scatter(p['source_x'],[395]*3,[40]*3,c='red',marker='*',s=80)
ax.set(xlabel='X (m)',ylabel='Y (m)',zlabel='Z down (m)',title='True interfaces and acquisition');ax.set_zlim(Z[-1],0);ax.set_box_aspect((X[-1],Y[-1],Z[-1]))
ax=fig.add_subplot(122);ax.scatter(geometry['x_m'],geometry['y_m'],s=3,c='black',label='864 receivers, Z=20 m');ax.scatter(p['source_x'],[395]*3,marker='*',s=100,c='red',label='3 shots, Z=40 m');ax.set_aspect('equal');ax.set(xlabel='X (m)',ylabel='Y (m)',title='XY acquisition');ax.legend(fontsize=8,loc='upper center',bbox_to_anchor=(.5,-.18));save(fig,'acquisition')
if '--models-only' in sys.argv:
 print('Model and acquisition plots complete');sys.exit(0)

statistics={'models':{f'{kind}_{key}':{'min':float(a.min()),'max':float(a.max()),'unit':'kg/m3' if key=='rho' else 'm/s'} for (kind,key),a in models.items()},'records':{},'images':{},'display':{'gather_clip_percentile':99.5,'image_clip_percentile':99.5,'raw_data_modified':False}}
(root/'model_definition.json').write_text((Path(__file__).parent/'model_definition.json').read_text(encoding='utf-8'),encoding='utf-8')
for shot in range(1,4):
 if '--records-only' in sys.argv and not (root/f'shot_{shot}/residual_vz.f32').exists():continue
 folder=root/f'shot_{shot}';fig,axs=plt.subplots(3,3,figsize=(15,11),layout='constrained')
 for col,comp in enumerate(['vx','vy','vz']):
  values={kind:np.memmap(folder/f'{kind}_{comp}.f32',dtype='<f4',mode='r',shape=(864,nt)) for kind in ['true','background','residual']}
  for row,kind in enumerate(['true','background','residual']):
   a=values[kind];assert np.isfinite(a).all();line=a[4*96:5*96];limit=max(float(np.percentile(np.abs(line),99.5)),1e-30)
   ax=axs[row,col];im=ax.imshow(line.T,extent=[20-(1950/95)/2,1970+(1950/95)/2,t[-1]+dt/2,t[0]-dt/2],aspect='auto',cmap='gray',vmin=-limit,vmax=limit,interpolation='nearest');ax.set(title=f'{kind} {comp.upper()} · shot {shot}',xlabel='Receiver X (m), Y=395 m',ylabel='Time (s)');fig.colorbar(im,ax=ax,label='m/s',shrink=.7)
   stats={'max_abs':float(np.max(np.abs(a))),'rms':float(np.sqrt(np.mean(np.asarray(a,dtype=np.float64)**2))),'late_1p2_2s_rms':float(np.sqrt(np.mean(np.asarray(a[:,t>=1.2],dtype=np.float64)**2)))}
   statistics['records'][f'shot{shot}_{kind}_{comp}']=stats
  assert np.allclose(values['residual'],(values['true'].astype(np.float64)-values['background']).astype(np.float32),rtol=0,atol=0)
 save(fig,f'gathers_shot_{shot}')
if '--records-only' in sys.argv:
 print('Available record plots complete');sys.exit(0)

# Reuse the scientific exporter's independently defined wiggle primitive.
import importlib.util
spec=importlib.util.spec_from_file_location('wave3d_plot',Path(__file__).resolve().parents[1]/'tools/scientific_plot/plot.py');renderer=importlib.util.module_from_spec(spec);spec.loader.exec_module(renderer)
record=np.memmap(root/'shot_2/residual_vz.f32',dtype='<f4',mode='r',shape=(864,nt))
line=record[384:480];fig,axs=plt.subplots(1,2,figsize=(13,8),layout='constrained');peak=max(float(np.max(np.abs(line))),1e-30)
for j in range(0,96,3):
 ids=renderer.envelope_indices(line[j],2000);renderer.wiggle_trace(axs[0],t[ids],line[j,ids]/peak,j+1,2)
axs[0].set(xlim=(-2,100),ylim=(t[-1],t[0]),xlabel='Receiver order within central row',ylabel='Time (s)',title='Shot 2 residual Vz · positive fill · global scaling')
for comp,color in zip(['vx','vy','vz'],['#426f9b','#43835b','#bd5d58']):
 a=np.memmap(root/f'shot_2/true_{comp}.f32',dtype='<f4',mode='r',shape=(864,nt));axs[1].plot(t,a[384+24],label=comp.upper(),color=color)
axs[1].set(xlabel='Time (s)',ylabel='Velocity (m/s)',title='Shot 2 · receiver ID 409 · unnormalized');axs[1].legend();save(fig,'wiggle_and_single_trace')

images={key:volume(root/f'stack_{key}.f64','<f8') for key in ['pp','ps_x','ps_y','ps_z','illumination']}
illum=images['illumination'];epsilon=max(.01*float(np.median(illum[20:])),np.finfo(float).tiny);normalized=images['pp']/(illum+epsilon)
statistics['display']['illumination_epsilon']=epsilon
statistics['display']['illumination_epsilon_policy']='0.01 * median illumination for Z >= 200 m; display only'
fig,axs=plt.subplots(2,3,figsize=(15,10),layout='constrained')
for ax,key in zip(axs.flat,['pp','ps_x','ps_y','ps_z','illumination','normalized_pp']):
 a=normalized if key=='normalized_pp' else images[key];signed=key!='illumination';im=xz(ax,a,key.replace('_',' ').upper(),cmap='RdBu_r' if signed else 'magma',signed=signed)
 fig.colorbar(im,ax=ax,label='display ratio' if key=='normalized_pp' else '1/s',shrink=.65)
 statistics['images'][key]={'max_abs':float(np.max(np.abs(a))),'finite':bool(np.isfinite(a).all())}
save(fig,'imaging_xz')
from matplotlib.colors import LogNorm
fig,axs=plt.subplots(1,2,figsize=(13,6),layout='constrained')
for ax,a,title in [(axs[0],illum,'Source illumination (log color scale)'),(axs[1],np.abs(normalized),'Absolute compensated PP (log color scale)')]:
 section=a[:,ny//2,:];positive=section[section>0];lo=max(float(np.percentile(positive,1)),np.finfo(float).tiny);hi=float(positive.max())
 im=ax.imshow(section,extent=[-5,X[-1]+5,Z[-1]+5,-5],aspect='equal',cmap='magma',norm=LogNorm(lo,hi));ax.set(title=title,xlabel='X (m)',ylabel='Z (m)');fig.colorbar(im,ax=ax,shrink=.7)
 for k in range(2):ax.plot(X,interface(X,Y[ny//2],k),'--',color='lime',lw=.8)
save(fig,'illumination_and_deep_image')
fig,axs=plt.subplots(1,3,figsize=(16,5),layout='constrained')
for ax,(plane,section,extent,xlabel,ylabel) in zip(axs,[('XZ',normalized[:,ny//2,:],[-5,X[-1]+5,Z[-1]+5,-5],'X','Z'),('YZ',normalized[:,:,nx//2],[-5,Y[-1]+5,Z[-1]+5,-5],'Y','Z'),('XY Z=1000 m',normalized[100],[-5,X[-1]+5,-5,Y[-1]+5],'X','Y')]):
 limit=max(float(np.percentile(np.abs(section),99.5)),1e-30);im=ax.imshow(section,extent=extent,origin='lower' if plane.startswith('XY') else 'upper',cmap='RdBu_r',vmin=-limit,vmax=limit,aspect='equal');ax.set(title=plane,xlabel=xlabel+' (m)',ylabel=ylabel+' (m)');fig.colorbar(im,ax=ax,shrink=.6)
save(fig,'imaging_three_planes')
fig,axs=plt.subplots(1,3,figsize=(14,6),layout='constrained')
for ax,column in zip(axs,[60,100,140]):
 profile=normalized[:,ny//2,column];ax.plot(profile,Z,color='black')
 for k in range(2):ax.axhline(interface(X[column],Y[ny//2],k),color='green',linestyle='--',lw=1)
 ax.set(ylim=(Z[-1],0),xlabel='PP / (illumination + epsilon)',ylabel='Z (m)',title=f'X={X[column]:g}, Y={Y[ny//2]:g} m')
save(fig,'pp_depth_profiles')

statistics['display']['wavefield_color_scale']=draw_wavefield_snapshots()

# Compare interface amplitudes with nearby off-interface zones, without claiming resolution acceptance.
section=np.abs(normalized[:,ny//2,:]);scores=[]
for k in range(2):
 depths=interface(X,Y[ny//2],k);selected=[];offset=[]
 for x in range(30,nx-30):
  z=int(round(depths[x]/10));selected.append(np.max(section[max(0,z-5):z+6,x]));offset.append(np.mean(section[max(0,z+10):min(nz,z+20),x]))
 scores.append({'interface':k+1,'median_local_peak':float(np.median(selected)),'median_deeper_reference':float(np.median(offset))})
statistics['interface_diagnostics']=scores
statistics['completion']=json.loads((root/'completion.json').read_text())
(root/'analysis.json').write_text(json.dumps(statistics,indent=2),encoding='utf-8')

# Lightweight local report, every picture opens at full resolution.
write_html(statistics)
print('PLOTS COMPLETE',figures)
print(json.dumps(statistics['completion']))
