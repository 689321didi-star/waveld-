// Test-only drivers. The production kernels, source, sampling and CPML are unchanged.
// Reuse the exact original RTM fixture without changing its source or provenance.
#define main original_rtm_experiment_main
#include "../experiment.cpp"
#undef main
#include <sstream>

std::array<std::vector<float>*,9> fields(n::ElasticWavefield& w) {
 return {&w.vx_m_s,&w.vy_m_s,&w.vz_m_s,&w.sxx_pa,&w.syy_pa,&w.szz_pa,&w.sxy_pa,&w.sxz_pa,&w.syz_pa};
}
// Only a boundary fixture for analytic plane waves: copy physical periodic values
// into test-owned ghost cells. No production propagation stencil is duplicated.
struct PeriodicView {float* f[9];std::size_t nx,ny,nz,px,py,pz,ox,oy,oz;};
__global__ void wrap_kernel(PeriodicView v,bool z_periodic) {
 auto nx=v.nx,ny=v.ny;
 for(std::size_t i=blockIdx.x*blockDim.x+threadIdx.x;i<nx*ny*v.nz;i+=blockDim.x*gridDim.x){
  auto x=i%nx,y=(i/nx)%ny,z=i/(nx*ny);auto xx=x,yy=y,zz=z;
  if(x<v.ox||x>=v.ox+v.px)xx=v.ox+(x+v.px-v.ox)%v.px;
  if(y<v.oy||y>=v.oy+v.py)yy=v.oy+(y+v.py-v.oy)%v.py;
  if(z_periodic&&(z<v.oz||z>=v.oz+v.pz))zz=v.oz+(z+v.pz-v.oz)%v.pz;
  if(xx!=x||yy!=y||zz!=z){auto j=xx+nx*(yy+ny*zz);for(auto p:v.f)p[i]=p[j];}
 }
}
void wrap(d::DeviceElasticWavefield& w,bool z){auto a=w.const_view();const auto& g=w.grid();PeriodicView v{{const_cast<float*>(a.vx_m_s.data()),const_cast<float*>(a.vy_m_s.data()),const_cast<float*>(a.vz_m_s.data()),const_cast<float*>(a.sxx_pa.data()),const_cast<float*>(a.syy_pa.data()),const_cast<float*>(a.szz_pa.data()),const_cast<float*>(a.sxy_pa.data()),const_cast<float*>(a.sxz_pa.data()),const_cast<float*>(a.syz_pa.data())},g.allocated_nx(),g.allocated_ny(),g.allocated_nz(),g.nx,g.ny,g.nz,g.physical_origin_x(),g.physical_origin_y(),g.physical_origin_z()};wrap_kernel<<<128,256>>>(v,z);d::check_last_launch("validation periodic ghosts");}

void record_write(const fs::path& out,const std::string& name,const Traces& r){const char* cs[]{"vx","vy","vz"};for(int c=0;c<3;++c)write(out/(name+"_"+cs[c]+".f32"),r[c]);}
void precision_pair(const fs::path& out){
 Setup s(out);std::ofstream timing(out/"timings.csv");timing<<"model,forward_wall_s,checkpoint_wall_s\n";
 // Full warmup, same kernels/geometry, excluded from timings.
 {auto f=s.session(s.truth,s.source(1));(void)f->advance(100);}
 Traces a,b;
 for(int bg=0;bg<2;++bg){auto name=bg?"background":"true";auto dir=out/name;fs::create_directory(dir);fs::create_directory(dir/"wavefield");
  auto f=s.session(bg?s.background:s.truth,s.source(1));auto t=Clock::now();double measured=0,checkpoint_s=0;
  while(!f->finished()){t=Clock::now();(void)f->advance(200);measured+=elapsed(t);auto step=f->completed_steps();
   if(step==400||step==800||step==1200||step==2000||step==4000)slices(*f,dir/"wavefield",step);
   if(step==4000){t=Clock::now();f->save_checkpoint(dir/"final.w3dc",{2,step,"forward-validation-v1"});checkpoint_s+=elapsed(t);}
   std::cout<<name<<" "<<step<<"/4000"<<std::endl;
  }
  auto r=f->take_receiver_traces();record_write(out,name,r);if(bg)b=std::move(r);else a=std::move(r);
  timing<<name<<','<<measured<<','<<checkpoint_s<<std::endl;
 }
 Traces residual;for(int c=0;c<3;++c){residual[c].resize(a[c].size());for(std::size_t i=0;i<a[c].size();++i)residual[c][i]=float(double(a[c][i])-b[c][i]);}record_write(out,"residual",residual);
}
void active_state(const fs::path& out){Setup s(out);for(int bg=0;bg<2;++bg){auto f=s.session(bg?s.background:s.truth,s.source(1));(void)f->advance(1200);auto name=bg?"background":"true";fs::create_directory(out/name);f->save_checkpoint(out/name/"active.w3dc",{2,1200,"forward-validation-active-v1"});std::cout<<"active state "<<name<<std::endl;}}
void point_source(const fs::path& out){
 n::Grid3D g{91,91,91,10,10,10,6,{12,12},{12,12},{12,12},12};auto coeff=n::prepare_elastic_coefficients(n::make_homogeneous_model(g,{3000,1500,2200}));
 auto src=n::prepare_moment_tensor_source_stencils(g,n::prepare_moment_tensor_source(g,{450,450,450},0,n::isotropic_explosion(1e10),{20,.06,1}));
 auto rx=n::prepare_receiver_stencils(g,n::prepare_receiver_set(g,{{570,450,450},{690,450,450}}));
 auto profile=n::prepare_cpml_profile(g,{.00025,3000,20,.001,2,1,{true,true,true,true,true,true}});
 d::CudaForwardSession f(coeff,src,rx,profile,std::nullopt,840);while(!f.finished())(void)f.advance(64);auto r=f.take_receiver_traces();record_write(out,"point",r);std::cout<<"point source complete"<<std::endl;
}
constexpr double pi=3.14159265358979323846;
constexpr double amp=1e-4;
void plane_waves(const fs::path& out,bool high_frequency=false){
 n::Grid3D g{64,8,8,10,10,10,6,{0,0},{0,0},{0,0},12};auto model=n::make_homogeneous_model(g,{3000,1500,2200});d::DeviceElasticCoefficients coeff(n::prepare_elastic_coefficients(model));
 const double dt=.00025;const int nt=800;
 std::ofstream meta(out/"plane.csv");meta<<"mode,m,h,dt,nt,nx,speed,amplitude\n";
 for(int shear=0;shear<2;++shear)for(int m:(high_frequency?std::vector<int>{18,23}:std::vector<int>{4,8,12})){
  n::ElasticWavefield w(g);auto ff=fields(w);double c=shear?1500:3000,k=2*pi*m/(g.nx*g.dx_m),lambda=2200.*(3000.*3000.-2*1500.*1500.);
  for(std::size_t z=0;z<g.allocated_nz();++z)for(std::size_t y=0;y<g.allocated_ny();++y)for(std::size_t x=0;x<g.allocated_nx();++x){
   auto i=g.linear_index(x,y,z);double xx=(double(x)-g.physical_origin_x())*10;
   if(shear){w.vy_m_s[i]=float(amp*std::cos(k*xx));w.sxy_pa[i]=float(-2200*c*amp*std::cos(k*(xx+5+c*dt/2)));}
   else{w.vx_m_s[i]=float(amp*std::cos(k*(xx+5)));w.sxx_pa[i]=float(-2200*c*amp*std::cos(k*(xx+c*dt/2)));w.syy_pa[i]=w.szz_pa[i]=float(-lambda/c*amp*std::cos(k*(xx+c*dt/2)));}
  }
  d::DeviceElasticWavefield device(g);device.upload(w);wrap(device,true);
  for(int t=0;t<nt;++t){d::update_elastic_stresses(device,coeff,dt);wrap(device,true);d::update_elastic_velocities(device,coeff,dt);wrap(device,true);}d::synchronize();device.download(w);
  std::vector<float> result;for(auto f:ff)for(std::size_t x=0;x<g.nx;++x)result.push_back((*f)[g.linear_index(x+g.physical_origin_x(),g.physical_origin_y()+4,g.physical_origin_z()+4)]);
  std::string name=std::string(shear?"s":"p")+std::to_string(m);write(out/(name+".f32"),result);meta<<name<<','<<m<<",10,"<<dt<<','<<nt<<",64,"<<c<<','<<amp<<'\n';std::cout<<"plane "<<name<<std::endl;
 }
}
double ricker(double t){auto x=pi*20*t;return (1-2*x*x)*std::exp(-x*x);}
void horizontal(const fs::path& out){
 std::ofstream meta(out/"horizontal.csv");meta<<"name,h,dt,nt,c1,c2,rho1,rho2,z0,interface,zr0,zr1,amplitude\n";
 for(int shear=0;shear<2;++shear)for(double h:{10.,5.}){
  std::size_t nz=std::size_t(2000/h)+1,pml=std::size_t(120/h);n::Grid3D g{8,8,nz,float(h),float(h),float(h),6,{0,0},{0,0},{pml,pml},12};
  auto model=n::make_homogeneous_model(g,{3000,1500,2200});
  for(std::size_t z=0;z<g.nz;++z)if(z*h>=800)for(std::size_t y=0;y<g.ny;++y)for(std::size_t x=0;x<g.nx;++x){auto i=g.physical_linear_index(x,y,z);model.vp_m_s[i]=4200;model.vs_m_s[i]=2300;model.density_kg_m3[i]=2500;}
  auto hostcoeff=n::prepare_elastic_coefficients(model);d::DeviceElasticCoefficients coeff(hostcoeff);
  double dt=.00025,c1=shear?1500:3000,c2=shear?2300:4200;std::size_t nt=shear?2800:1800;
  auto profile=n::prepare_cpml_profile(g,{dt,4200,20,.001,2,1,{false,false,false,false,true,true}});d::DeviceCpmlProfile dp(profile);d::DeviceCpmlState state(profile);
  n::ElasticWavefield w(g);for(std::size_t z=0;z<g.allocated_nz();++z)for(std::size_t y=0;y<g.allocated_ny();++y)for(std::size_t x=0;x<g.allocated_nx();++x){
   double zz=(double(z)-g.physical_origin_z())*h;auto i=g.linear_index(x,y,z);
   if(shear){w.vx_m_s[i]=float(amp*ricker((zz-300)/c1));w.sxz_pa[i]=float(-2200*c1*amp*ricker((zz+h/2-300+c1*dt/2)/c1));}
   else{w.vz_m_s[i]=float(amp*ricker((zz+h/2-300)/c1));w.szz_pa[i]=float(-2200*c1*amp*ricker((zz-300+c1*dt/2)/c1));w.sxx_pa[i]=w.syy_pa[i]=float(-2200*(3000.*3000-2*1500.*1500)/c1*amp*ricker((zz-300+c1*dt/2)/c1));}
  }
  auto receivers=n::prepare_receiver_stencils(g,n::prepare_receiver_set(g,{{h*3,h*3,500},{h*3,h*3,1100}}));d::DeviceReceiverSet dr(receivers);d::DeviceReceiverTraces traces(2,nt,dt);
  d::DeviceElasticWavefield device(g);device.upload(w);wrap(device,false);
  for(std::size_t t=0;t<nt;++t){d::update_elastic_stresses_cpml(device,coeff,dp,state);wrap(device,false);d::update_elastic_velocities_cpml(device,coeff,dp,state);wrap(device,false);d::sample_receivers_after_velocity_step(device,dr,traces,t);}d::synchronize();auto r=traces.take_history();
  std::string name=std::string(shear?"s":"p")+std::to_string(int(h));record_write(out,name,r);
  meta<<name<<','<<h<<','<<dt<<','<<nt<<','<<c1<<','<<c2<<",2200,2500,300,800,500,1100,"<<amp<<'\n';std::cout<<"horizontal "<<name<<std::endl;
 }
}
void convergence(const fs::path& out){
 std::ofstream meta(out/"convergence.csv");meta<<"name,dipping,h,dt,nt,nx,ny,nz,ax,ay,az,cpml,receivers,wall_s\n";
 for(int dip=0;dip<2;++dip)for(double h:{10.,5.,2.5}){
  auto nx=std::size_t(300/h)+1,ny=std::size_t(120/h)+1,nz=std::size_t(400/h)+1,p=std::size_t(120/h);
  n::Grid3D g{nx,ny,nz,float(h),float(h),float(h),6,{p,p},{p,p},{p,p},12};auto model=n::make_homogeneous_model(g,{2600,1400,2100});
  for(std::size_t z=0;z<nz;++z)for(std::size_t y=0;y<ny;++y)for(std::size_t x=0;x<nx;++x){double b=200+dip*(.1*(x*h-150)+.06*(y*h-60));if(z*h>=b){auto i=g.physical_linear_index(x,y,z);model.vp_m_s[i]=3200;model.vs_m_s[i]=1800;model.density_kg_m3[i]=2300;}}
  auto coeff=n::prepare_elastic_coefficients(model);auto src=n::prepare_moment_tensor_source_stencils(g,n::prepare_moment_tensor_source(g,{150,60,60},0,n::isotropic_explosion(1e10),{20,.06,1}));
  std::vector<n::PhysicalPoint3D> points;for(int r=0;r<25;++r)points.push_back({30.+10*r,60,40});auto rx=n::prepare_receiver_stencils(g,n::prepare_receiver_set(g,points));
  const double dt=.000125;const std::size_t nt=2800;auto profile=n::prepare_cpml_profile(g,{dt,3200,20,.001,2,1,{true,true,true,true,true,true}});
  std::string name=std::string(dip?"dip_":"flat_")+std::to_string(h);auto t=Clock::now();d::CudaForwardSession session(coeff,src,rx,profile,std::nullopt,nt);while(!session.finished())(void)session.advance(200);double seconds=elapsed(t);auto r=session.take_receiver_traces();record_write(out,name,r);
  meta<<name<<','<<dip<<','<<h<<','<<dt<<','<<nt<<','<<nx<<','<<ny<<','<<nz<<','<<g.allocated_nx()<<','<<g.allocated_ny()<<','<<g.allocated_nz()<<','<<p<<",25,"<<seconds<<std::endl;std::cout<<"convergence "<<name<<" "<<seconds<<"s"<<std::endl;
 }
}
int main(int argc,char** argv){try{
 need(argc==3,"Usage: validate_{mixed,fp32} <pair|physics|dispersion|convergence> <new output directory>");auto out=fs::u8path(argv[2]);need(!fs::exists(out),"Refusing overwrite");fs::create_directories(out);d::check(cudaFree(nullptr),"CUDA init");cudaDeviceProp gpu{};d::check(cudaGetDeviceProperties(&gpu,0),"GPU");
 std::ofstream info(out/"run.json");info<<"{\"precision_id\":"<<d::CudaForwardSession::propagation_precision_id()<<",\"gpu\":\""<<gpu.name<<"\",\"fast_math\":false,\"build\":\"Release CUDA 12.8 SM120\"}\n";info.close();auto t=Clock::now();std::string task=argv[1];
 if(task=="pair")precision_pair(out);else if(task=="active-state")active_state(out);else if(task=="point-source")point_source(out);else if(task=="physics"){plane_waves(out);horizontal(out);}else if(task=="dispersion")plane_waves(out,true);else if(task=="convergence")convergence(out);else throw std::runtime_error("Unknown task");
 std::ofstream done(out/"complete.json");done<<"{\"wall_s\":"<<elapsed(t)<<",\"status\":\"complete\"}\n";std::cout<<"COMPLETE "<<task<<std::endl;return 0;
 }catch(const std::exception& e){std::cerr<<"VALIDATION FAILED: "<<e.what()<<std::endl;return 1;}}
