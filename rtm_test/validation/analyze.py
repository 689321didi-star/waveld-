"""Bounded-memory analysis. All arithmetic/statistics use float64.
Mixed propagation is a comparison baseline, never an analytic ground truth.
"""
from pathlib import Path
import csv, json, struct, hashlib, html
import numpy as np
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt

ROOT = Path(__file__).resolve().parent
DATA = ROOT/'results'
FIG = DATA/'figures'
FIG.mkdir(exist_ok=True)
plt.rcParams.update({'font.size':10, 'figure.dpi':120, 'savefig.dpi':170,
                     'axes.grid':True, 'grid.alpha':.18, 'lines.linewidth':1.0})
SUMMARY = {}

def save(fig, name):
    fig.savefig(FIG/(name+'.png'), bbox_inches='tight')
    fig.savefig(FIG/(name+'.pdf'), bbox_inches='tight')
    plt.close(fig)

def rows(path):
    return list(csv.DictReader(path.open(encoding='utf-8-sig')))

def metrics(reference, actual, floor=None):
    a,b=np.asarray(reference,dtype=np.float64),np.asarray(actual,dtype=np.float64)
    assert a.shape==b.shape and np.isfinite(a).all() and np.isfinite(b).all()
    d=b-a; peak=float(np.max(np.abs(a),initial=0)); n=a.size
    floor=max(peak*1e-8,1e-30) if floor is None else max(floor,1e-30)
    den=max(float(np.linalg.norm(a)),floor*np.sqrt(n))
    an=max(float(np.max(np.abs(a),initial=0)),floor)
    return dict(max_abs=float(np.max(np.abs(d),initial=0)),rms_abs=float(np.sqrt(np.mean(d*d))) if n else 0,
                relative_l2=float(np.linalg.norm(d)/den),relative_max=float(np.max(np.abs(d),initial=0)/an),
                reference_peak=peak,amplitude_peak_relative=float((np.max(np.abs(b),initial=0)-peak)/an),
                denominator_point_floor=floor,bitwise_equal=bool(np.array_equal(a,b)))

def phase_metrics(a,b,dt,frequency=20.):
    a,b=np.asarray(a,dtype=np.float64),np.asarray(b,dtype=np.float64)
    # Lag of b relative to a: positive means b is delayed. Bounded +/- 4 ms.
    norm=np.linalg.norm(a)*np.linalg.norm(b)
    if norm<1e-35: return {'valid':False}
    lags=np.arange(-min(8,len(a)//8),min(8,len(a)//8)+1)
    scores=[]
    for lag in lags:
        aa=a[:len(a)-lag] if lag>0 else a[-lag:] if lag<0 else a
        bb=b[lag:] if lag>0 else b[:len(b)+lag] if lag<0 else b
        scores.append(float(aa@bb/(max(np.linalg.norm(aa)*np.linalg.norm(bb),1e-300))))
    j=int(np.argmax(scores));lag=float(lags[j])
    if 0<j<len(scores)-1:
        y0,y1,y2=scores[j-1:j+2];den=y0-2*y1+y2
        if abs(den)>1e-15:lag+=float(np.clip(.5*(y0-y2)/den,-.5,.5))
    t=np.arange(len(a))*dt;w=np.hanning(len(a));z=np.exp(-2j*np.pi*frequency*t)
    fa=np.sum(a*w*z);fb=np.sum(b*w*z)
    return dict(valid=True,lag_s=lag*dt,ncc_zero=float(a@b/norm),ncc_best=float(scores[j]),
                spectral_phase_deg=float(np.angle(fb*np.conj(fa),deg=True)),
                peak_time_shift_s=float((np.argmax(np.abs(b))-np.argmax(np.abs(a)))*dt))

def precision():
    dt=.0005;nt=4000;nr=864;t=(np.arange(nt)+1)*dt
    result={}; windows={'full':(0,2),'early':(0,.25),'reflected':(.25,1.2),'late':(1.2,2)}
    for model in ['true','background','residual']:
        result[model]={}
        fig,ax=plt.subplots(3,2,figsize=(12,8),sharex=True)
        for ci,c in enumerate(['vx','vy','vz']):
            a=np.fromfile(DATA/'pair_mixed'/f'{model}_{c}.f32','<f4').reshape(nr,nt).astype(float)
            b=np.fromfile(DATA/'pair_fp32'/f'{model}_{c}.f32','<f4').reshape(nr,nt).astype(float)
            cm={};peak=float(np.max(np.abs(a)));floor=max(1e-30,peak*1e-8)
            for name,(lo,hi) in windows.items():
                mask=(t>lo)&(t<=hi);aa=a[:,mask];bb=b[:,mask];m=metrics(aa,bb,floor)
                energy=np.linalg.norm(aa,axis=1);ids=np.flatnonzero(energy>max(energy.max()*1e-3,1e-25))
                ph=[phase_metrics(aa[i],bb[i],dt) for i in ids]
                m['phase_trace_count']=len(ph)
                for key in ['lag_s','spectral_phase_deg','amplitude_peak_relative']:
                    vals=[abs(v[key]) for v in ph] if key!='amplitude_peak_relative' else [abs(metrics(aa[i],bb[i],floor)[key]) for i in ids]
                    if vals:m[key+'_abs_median']=float(np.median(vals));m[key+'_abs_max']=float(np.max(vals))
                cm[name]=m
            late=(t>1.2);e=np.linalg.norm(a[:,late],axis=1);valid=np.flatnonzero(e>max(e.max()*1e-3,1e-25));weak=valid[e[valid]<=np.quantile(e[valid],.25)]
            cm['late_weak_quartile']=metrics(a[weak][:,late],b[weak][:,late],floor);cm['late_weak_quartile']['receiver_count']=len(weak)
            # Fixed channel common to all components, plus channel with max late error.
            rid=4*96+48;wid=int(np.argmax(np.linalg.norm((b-a)[:,late],axis=1)))
            for j,r in enumerate([rid,wid]):
                ax[ci,j].plot(t,a[r],label='mixed');ax[ci,j].plot(t,b[r],'--',label='FP32')
                ax[ci,j].plot(t,b[r]-a[r],label='FP32 - mixed',alpha=.8)
                ax[ci,j].set_title(f'{model} {c}, receiver {r+1}');ax[ci,j].set_ylabel('velocity (m/s)')
            result[model][c]=cm
        ax[0,0].legend(fontsize=8);ax[-1,0].set_xlabel('time (s)');ax[-1,1].set_xlabel('time (s)');fig.tight_layout();save(fig,'precision_'+model)
    # All quantities separately, including compact CPML memories. No mixed units norm.
    fields=['vx','vy','vz','sxx','syy','szz','sxy','sxz','syz']+[f'cpml_{i:02d}' for i in range(18)]+['record_vx','record_vy','record_vz']
    checks={}
    for model,state,group,file in [(m,s,g,f) for m in ['true','background'] for s,g,f in [('late','pair','final.w3dc'),('active','active_state','active.w3dc')]]:
        paths=[DATA/f'{group}_{p}'/model/file for p in ['mixed','fp32']]
        handles=[p.open('rb') for p in paths];headers=[f.read(192) for f in handles]
        for o in [16,24,32,40,48,120,128,136,144,160,168]:
            assert headers[0][o:o+8]==headers[1][o:o+8],('checkpoint dimension/time',o)
        for f,h in zip(handles,headers):f.seek(192+struct.unpack_from('<Q',h,104)[0])
        out={}
        for name in fields:
            counts=[struct.unpack('<Q',f.read(8))[0] for f in handles];assert counts[0]==counts[1];count=counts[0]
            offsets=[f.tell() for f in handles];aa=[np.memmap(p,dtype='<f4',mode='r',offset=o,shape=(count,)) for p,o in zip(paths,offsets)]
            sa=sd=0.;pa=pd=0.;equal=True
            for i in range(0,count,262144):
                a=aa[0][i:i+262144].astype(float);b=aa[1][i:i+262144].astype(float);assert np.isfinite(a).all() and np.isfinite(b).all()
                d=b-a;sa+=float(a@a);sd+=float(d@d);pa=max(pa,float(np.max(np.abs(a),initial=0)));pd=max(pd,float(np.max(np.abs(d),initial=0)));equal=equal and np.array_equal(a,b)
            out[name]=dict(count=count,relative_l2=float(np.sqrt(sd)/max(np.sqrt(sa),pa*1e-8*np.sqrt(count),1e-30)),max_abs=pd,reference_peak=pa,bitwise_equal=bool(equal),unit='m/s' if name in ['vx','vy','vz'] or name.startswith('record') else 'Pa' if name in fields[3:9] else '1/s' if int(name[-2:])<9 else 'Pa/m')
            del aa
            for f,o in zip(handles,offsets):f.seek(o+count*4)
        for f in handles:assert f.read()==b'';f.close()
        checks[model+'_'+state]=out
    # Reproduce original FP32 forward records, instead of assuming they match.
    original={}
    for model in ['true','background','residual']:
        for c in ['vx','vy','vz']:
            a=DATA/'pair_fp32'/f'{model}_{c}.f32';b=ROOT.parent/'results/shot_2'/f'{model}_{c}.f32'
            original[model+'_'+c]=hashlib.sha256(a.read_bytes()).hexdigest()==hashlib.sha256(b.read_bytes()).hexdigest()
    result['checkpoint_fields']=checks;result['original_fp32_bitwise']=original
    result['timings']={p:rows(DATA/f'pair_{p}'/'timings.csv') for p in ['mixed','fp32']}
    return result

def physics():
    result={};coeff=np.array([160083/131072,-12705/131072,22869/1310720,-5445/1835008,847/2359296,-63/2883584])
    for precision in ['mixed','fp32']:
        base=DATA/f'physics_{precision}';extra=DATA/f'dispersion_{precision}';rout={};fig,axes=plt.subplots(2,5,figsize=(17,6))
        for r in rows(base/'plane.csv')+rows(extra/'plane.csv'):
            name=r['mode'];shear=name[0]=='s';m=int(r['m']);n=int(r['nx']);h=float(r['h']);dt=float(r['dt']);nt=int(r['nt']);c=float(r['speed']);A=float(r['amplitude']);T=nt*dt
            path=(extra if m>12 else base)/(name+'.f32')
            k=2*np.pi*m/(n*h);x=np.arange(n)*h+(0 if shear else h/2);a=np.fromfile(path,'<f4').reshape(9,n)[int(shear)].astype(float)
            ref=A*np.cos(k*(x-c*T));co=2*np.mean(a*np.exp(-1j*k*x));exact=A*np.exp(-1j*k*c*T)
            symbol=2/h*np.sum(coeff*np.sin((np.arange(6)+.5)*k*h));omega=2/dt*np.arcsin(c*dt*symbol/2)
            # Exact solution of the discrete Fourier mode for our CONTINUUM
            # staggered initial stress. Includes small backward branch mismatch.
            initial_stress_factor=np.cos(k*c*dt/2)-1j*np.sin(k*c*dt/2)
            # v_n = v_0 cos(n theta) + B sin(n theta), derived from first update.
            theta=omega*dt
            v1=1-c*c*dt*dt*symbol*symbol-1j*c*dt*symbol*initial_stress_factor.conjugate()
            B=(v1-np.cos(theta))/np.sin(theta)
            predicted=A*(np.cos(nt*theta)+B*np.sin(nt*theta))
            metrics_ = metrics(ref,a)
            metrics_.update(ppw=n/m,physical_phase_error_deg=float(np.angle(co/exact,deg=True)),amplitude_ratio=float(abs(co)/A),discrete_omega=float(omega),discrete_speed_error_pct=float((omega/(k*c)-1)*100),discrete_phase_prediction_deg=float(np.angle(np.exp(-1j*(omega-k*c)*T),deg=True)),discrete_complex_mode_relative=float(abs(co-predicted)/A))
            # Vanishing nonphysical transverse fields demonstrate polarization.
            full=np.fromfile(path,'<f4').reshape(9,n)
            metrics_['transverse_velocity_max_m_s']=float(np.max(np.abs(full[[0,2] if shear else [1,2]])))
            rout[name]=metrics_;ax=axes[int(shear),[4,8,12,18,23].index(m)];ax.plot(x,ref/A,label='continuum');ax.plot(x,a/A,'--',label=precision);ax.set_title(f'{name}: {n/m:.2f} pts/wavelength');ax.set_xlabel('X (m)');ax.set_ylabel('v / initial A')
        axes[0,0].legend(fontsize=8);fig.tight_layout();save(fig,'plane_'+precision)
        horizontal={};fig,axes=plt.subplots(2,2,figsize=(12,7))
        for ri,r in enumerate(rows(base/'horizontal.csv')):
            name=r['name'];shear=name[0]=='s';h=float(r['h']);dt=float(r['dt']);nt=int(r['nt']);t=(np.arange(nt)+1)*dt;c1=float(r['c1']);c2=float(r['c2']);A=float(r['amplitude']);Z1=float(r['rho1'])*c1;Z2=float(r['rho2'])*c2;R=(Z1-Z2)/(Z1+Z2);Tr=2*Z1/(Z1+Z2)
            comp='vx' if shear else 'vz';a=np.fromfile(base/f'{name}_{comp}.f32','<f4').reshape(2,nt).astype(float)
            def q(t):v=np.pi*20*t;return (1-2*v*v)*np.exp(-v*v)
            # Apply exactly the existing point sampler's spatial staggering to
            # the continuum reference, not a fitted amplitude or time shift.
            def pulse(tau,c):return q(t-tau) if shear else .5*(q(t-tau+h/(2*c))+q(t-tau-h/(2*c)))
            events=[('incident',0,200/c1,1,c1),('reflected',0,800/c1,R,c1),('transmitted',1,500/c1+300/c2,Tr,c2)]
            mm={};ax=axes[ri//2,ri%2]
            for en,rid,tau,factor,speed in events:
                ref=A*factor*pulse(tau,speed);mask=np.abs(t-tau)<=.035
                m=metrics(ref[mask],a[rid,mask]);m.update(phase_metrics(ref[mask],a[rid,mask],dt));m['arrival_expected_s']=tau;m['coefficient_expected']=factor
                signed_peak=(np.max(a[rid,mask]) if factor>0 else np.min(a[rid,mask]))/A
                m['coefficient_peak_measured']=float(signed_peak);m['coefficient_peak_error_pct']=float((signed_peak/factor-1)*100)
                mm[en]=m
                ax.plot(t[mask],ref[mask]/A,'k:',label='analytic' if en=='incident' else None);ax.plot(t[mask],a[rid,mask]/A,label=en)
            ax.set_title(f'{precision} {name}, P/S interface');ax.set_xlabel('time (s)');ax.set_ylabel('velocity / initial A');ax.legend(fontsize=8);horizontal[name]=mm
        fig.tight_layout();save(fig,'horizontal_'+precision);result[precision]={'planes':rout,'horizontal':horizontal}
    return result

def convergence():
    base=DATA/'convergence_mixed';rr=rows(base/'convergence.csv');result={'cases':rr,'comparisons':{}};dt=.000125;nt=2800;t=(np.arange(nt)+1)*dt
    fig,axes=plt.subplots(2,3,figsize=(13,7),sharex=True)
    for dip in ['flat','dip']:
        result['comparisons'][dip]={}
        names={float(r['h']):r['name'] for r in rr if r['name'].startswith(dip)}
        for ci,c in enumerate(['vx','vy','vz']):
            aa={h:np.fromfile(base/(name+'_'+c+'.f32'),'<f4').reshape(25,nt).astype(float) for h,name in names.items()}
            mm={};floor=max(float(np.max(np.abs(aa[2.5])))*1e-8,1e-30)
            for window,mask in [('full',np.ones(nt,dtype=bool)),('reflected',t>=.13),('late',t>=.25)]:
                m1=metrics(aa[5][:,mask],aa[10][:,mask],floor);m2=metrics(aa[2.5][:,mask],aa[5][:,mask],floor)
                mm[window]={'10_vs_5':m1,'5_vs_2.5':m2,'successive_absolute_error_ratio':m2['rms_abs']/max(m1['rms_abs'],1e-30), 'apparent_order':float(np.log2(max(m1['rms_abs'],1e-30)/max(m2['rms_abs'],1e-30)))}
            result['comparisons'][dip][c]=mm
            ax=axes[int(dip=='dip'),ci]
            # Center symmetry can suppress Vx/Vy: use maximum-energy fine channel.
            rid=int(np.argmax(np.linalg.norm(aa[2.5][:,t>=.13],axis=1)))
            for h,a in aa.items():ax.plot(t,a[rid],label=f'h={h} m')
            ax.set_title(f'{dip} {c}, receiver {rid+1}');ax.set_ylabel('velocity (m/s)');ax.set_xlabel('time (s)');ax.axvline(.13,color='k',alpha=.2)
    axes[0,0].legend(fontsize=8);fig.tight_layout();save(fig,'grid_convergence')
    return result

def point_source():
    # Independent spherical solution for an isotropic stress-rate moment source:
    # phi_tt-cp^2 Laplacian(phi)=-M q(t) delta(x)/rho, v=grad(phi).
    # v_r=M/(4 pi rho) [q'(t-r/cp)/(cp^3 r)+q(t-r/cp)/(cp^2 r^2)].
    dt=.00025;nt=840;t=(np.arange(nt)+1)*dt;cp=3000.;rho=2200.;M=1e10;result={}
    def analytic(r):
        tau=t-r/cp;u=tau-.06;a=(np.pi*20)**2
        q=(1-2*a*u*u)*np.exp(-a*u*u);dq=(-6*a*u+4*a*a*u**3)*np.exp(-a*u*u)
        q[tau<0]=0;dq[tau<0]=0
        return M/(4*np.pi*rho)*(dq/(cp**3*r)+q/(cp**2*r*r))
    fig,axes=plt.subplots(1,2,figsize=(12,4))
    for p in ['mixed','fp32']:
        result[p]={};base=DATA/f'point_source_{p}'
        a=np.fromfile(base/'point_vx.f32','<f4').reshape(2,nt).astype(float)
        for i,r in enumerate([120.,240.]):
            ref=.5*(analytic(r-5)+analytic(r+5));mask=np.abs(t-(.06+r/cp))<=.035
            mm=metrics(ref[mask],a[i,mask]);mm.update(phase_metrics(ref[mask],a[i,mask],dt));mm['radius_m']=r
            mm['expected_peak_m_s']=float(np.max(np.abs(ref[mask])));mm['measured_peak_m_s']=float(np.max(np.abs(a[i,mask])))
            result[p][str(int(r))]=mm
            if p=='mixed':axes[i].plot(t[mask],ref[mask],'k:',label='analytic spherical P')
            axes[i].plot(t[mask],a[i,mask],'-' if p=='mixed' else '--',label=p);axes[i].set_title(f'isotropic source, r={r:g} m');axes[i].set_xlabel('time (s)');axes[i].set_ylabel('Vx (m/s)');axes[i].legend(fontsize=8)
        result[p]['transverse_velocity_peak']=max(float(np.max(np.abs(np.fromfile(base/f'point_{c}.f32','<f4')))) for c in ['vy','vz'])
    fig.tight_layout();save(fig,'point_source_analytic');return result

def wavefield_comparison():
    fig,axes=plt.subplots(3,3,figsize=(13,10));out={}
    for row,step in enumerate([1200,2000,4000]):
        aa=[np.fromfile(DATA/f'pair_{p}'/'true/wavefield'/f'vz_{step}_1.f32','<f4').reshape(160,200).astype(float) for p in ['mixed','fp32']]
        a,b=aa;error=b-a;A=max(float(np.max(np.abs(a))),1e-30);D=max(float(np.max(np.abs(error))),1e-30)
        out[str(step)]=metrics(a,b);out[str(step)]['max_error_over_baseline_peak']=D/A
        for j,(v,label,limit) in enumerate([(a,'mixed',A),(b,'FP32',A),(error,'FP32 - mixed',D)]):
            ax=axes[row,j];im=ax.imshow(v,origin='upper',extent=[-5,1995,1595,-5],cmap='RdBu_r',vmin=-limit,vmax=limit,aspect='equal');ax.set_title(f'{label}, t={step*.0005:g}s\nscale +/- {limit:.3g} m/s');ax.set_xlabel('X (m)');ax.set_ylabel('Z (m)');fig.colorbar(im,ax=ax,shrink=.72,pad=.02)
    fig.tight_layout();save(fig,'wavefield_precision');return out

def error_curves():
    t=(np.arange(4000)+1)*.0005;late=t>1.2
    fig,axes=plt.subplots(3,2,figsize=(12,8));fig2,ax2=plt.subplots(3,1,figsize=(11,8),sharex=True)
    for ci,c in enumerate(['vx','vy','vz']):
        for model in ['true','background','residual']:
            a,b=[np.fromfile(DATA/f'pair_{p}'/f'{model}_{c}.f32','<f4').reshape(864,4000).astype(float) for p in ['mixed','fp32']]
            error=b-a;ax2[ci].semilogy(t,np.maximum(np.sqrt(np.mean(error**2,axis=0)),1e-30),label=model)
            if model!='residual':continue
            e=np.linalg.norm(a[:,late],axis=1);valid=np.flatnonzero(e>e.max()*1e-3);weak=valid[e[valid]<=np.quantile(e[valid],.25)]
            rid=int(weak[np.argmax(np.linalg.norm(error[weak][:,late],axis=1)/e[weak])])
            axes[ci,0].plot(t[late],a[rid,late],label='mixed');axes[ci,0].plot(t[late],b[rid,late],'--',label='FP32')
            axes[ci,0].set_title(f'weak residual {c}, receiver {rid+1}');axes[ci,0].set_ylabel('velocity (m/s)')
            axes[ci,1].plot(t[late],error[rid,late],color='tab:red');axes[ci,1].set_title(f'{c}: FP32 - mixed (own amplitude scale)');axes[ci,1].set_ylabel('error (m/s)')
        ax2[ci].set_title(c);ax2[ci].set_ylabel('error RMS (m/s)');ax2[ci].legend(fontsize=8)
    for ax in axes[-1]:ax.set_xlabel('time (s)')
    axes[0,0].legend(fontsize=8);ax2[-1].set_xlabel('time (s)');fig.tight_layout();fig2.tight_layout();save(fig,'precision_late_weak');save(fig2,'precision_error_time')

def main():
    SUMMARY['precision']=precision();SUMMARY['physics']=physics();SUMMARY['convergence']=convergence();SUMMARY['point_source']=point_source();SUMMARY['wavefield_precision']=wavefield_comparison();error_curves()
    native={}
    for p in ['mixed','fp32']:
        native[p]={}
        for test in ['metrics','arrival','free-surface','cpml']:
            f=ROOT/f'native_{p}_{test}.log'
            if f.exists():
                # PowerShell redirection may emit UTF-16LE on Windows.
                raw=f.read_bytes();txt=raw.decode('utf-16') if raw.startswith(b'\xff\xfe') else raw.decode('utf-8-sig')
                native[p][test]=[json.loads(s) for s in txt.splitlines() if s.startswith('{')]
    SUMMARY['native_checks']=native
    (DATA/'analysis.json').write_text(json.dumps(SUMMARY,indent=2,ensure_ascii=False,allow_nan=False),encoding='utf-8')
    print(json.dumps({m:{c:SUMMARY['precision'][m][c]['full']['relative_l2'] for c in ['vx','vy','vz']} for m in ['true','background','residual']},indent=2))

if __name__=='__main__':main()
