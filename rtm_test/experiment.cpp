// Independent orchestration of the project's existing RTM baseline. No solver formula changes.
#include "wave3d/cuda/forward_session.hpp"
#include "wave3d/cuda/rtm.hpp"
#include "wave3d/numerics/elastic_validation.hpp"
#include "memory_plan.hpp"
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <cstring>
namespace n=wave3d;namespace d=n::cuda;namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;using Traces=std::array<std::vector<float>,3>;
void need(bool b,const char* s){if(!b)throw std::runtime_error(s);}
template<class T>void write(const fs::path& p,const std::vector<T>& v){need(!fs::exists(p),"Output exists");std::ofstream f(p,std::ios::binary);f.write((const char*)v.data(),v.size()*sizeof(T));need(bool(f),"Write failed");}
double elapsed(Clock::time_point t){return std::chrono::duration<double>(Clock::now()-t).count();}
struct Setup{
 n::Grid3D g{200,80,160,10,10,10,6,{12,12},{12,12},{12,12},12};
 const std::size_t nt=4000,block=200;const double dt=.0005;
 n::ElasticCoefficients truth,background;n::CpmlProfile profile;n::PreparedReceiverSet receivers;
 Setup(const fs::path& out){
  auto model=n::make_homogeneous_model(g,{2600,1400,2100});auto smooth=model;
  for(std::size_t z=0;z<g.nz;++z)for(std::size_t y=0;y<g.ny;++y)for(std::size_t x=0;x<g.nx;++x){
   auto i=g.physical_linear_index(x,y,z);double a=480+.10*(x*10.-995)+.06*(y*10.-395),b=1000+.18*(x*10.-995)-.08*(y*10.-395);
   double u=.5*(1+std::tanh((z*10.-a)/100)),v=.5*(1+std::tanh((z*10.-b)/100));
   int layer=z*10.<a?0:z*10.<b?1:2;const float vp[]{2600,3200,3900},vs[]{1400,1800,2200},rho[]{2100,2300,2500};
   model.vp_m_s[i]=vp[layer];model.vs_m_s[i]=vs[layer];model.density_kg_m3[i]=rho[layer];
   smooth.vp_m_s[i]=float(2600+600*u+700*v);smooth.vs_m_s[i]=float(1400+400*u+400*v);smooth.density_kg_m3[i]=float(2100+200*u+200*v);
  }
  fs::create_directory(out/"models");const char* names[]{"vp","vs","rho"};
  const std::vector<float>* a[]{&model.vp_m_s,&model.vs_m_s,&model.density_kg_m3};const std::vector<float>* b[]{&smooth.vp_m_s,&smooth.vs_m_s,&smooth.density_kg_m3};
  for(int c=0;c<3;++c){write(out/"models"/(std::string("true_")+names[c]+".f32"),*a[c]);write(out/"models"/(std::string("background_")+names[c]+".f32"),*b[c]);}
  truth=n::prepare_elastic_coefficients(model);background=n::prepare_elastic_coefficients(smooth);
  profile=n::prepare_cpml_profile(g,{dt,3900,20,.001,2,1,{true,true,true,true,true,true}});
  std::vector<n::PhysicalPoint3D> p;for(int y=0;y<9;++y)for(int x=0;x<96;++x)p.push_back({20+1950.*x/95,20+750.*y/8,20});
  receivers=n::prepare_receiver_stencils(g,n::prepare_receiver_set(g,p));
 }
 auto source(int shot)const{return n::prepare_moment_tensor_source_stencils(g,n::prepare_moment_tensor_source(g,{500+495.*shot,395,40},0,n::isotropic_explosion(1e10),{20,.06,1}));}
 auto session(const n::ElasticCoefficients& c,const n::PreparedMomentTensorSource& src)const{return std::make_unique<d::CudaForwardSession>(c,src,receivers,profile,std::nullopt,nt);}
};
void slices(d::CudaForwardSession& session,const fs::path& folder,std::size_t step){
 n::ElasticWavefield w(session.grid());session.download_wavefield(w);const auto& g=w.grid;
 for(int axis=0;axis<3;++axis){auto width=axis==2?g.ny:g.nx,height=axis==0?g.ny:g.nz;std::vector<float> vz(width*height),p(vz.size());
  for(std::size_t v=0;v<height;++v)for(std::size_t u=0;u<width;++u){auto x=axis==2?g.nx/2:u,y=axis==0?v:axis==1?g.ny/2:u,z=axis==0?std::size_t(60):v;
   auto i=g.linear_index(x+g.physical_origin_x(),y+g.physical_origin_y(),z+g.physical_origin_z());
   vz[v*width+u]=float(.5*(double(w.vz_m_s[i])+w.vz_m_s[i-g.allocated_nx()*g.allocated_ny()]));p[v*width+u]=float(-(double(w.sxx_pa[i])+w.syy_pa[i]+w.szz_pa[i])/3);
  }write(folder/("vz_"+std::to_string(step)+"_"+std::to_string(axis)+".f32"),vz);write(folder/("pressure_"+std::to_string(step)+"_"+std::to_string(axis)+".f32"),p);
 }
}
bool same_files(const fs::path& a,const fs::path& b){if(fs::file_size(a)!=fs::file_size(b))return false;std::ifstream x(a,std::ios::binary),y(b,std::ios::binary);std::array<char,65536> u{},v{};while(x){x.read(u.data(),u.size());y.read(v.data(),v.size());if(x.gcount()!=y.gcount()||std::memcmp(u.data(),v.data(),x.gcount()))return false;}return true;}
struct Reverse{
 d::DeviceElasticWavefield wave;d::DeviceElasticCoefficients coeff;d::DeviceCpmlProfile profile;d::DeviceCpmlState cpml;d::DeviceReceiverSet receivers;d::DeviceRtmData data;d::DeviceModeAttributes modes;d::DeviceRtmImages images;
 Reverse(const Setup& s,const Traces& r):wave(s.g),coeff(s.background),profile(s.profile),cpml(s.profile),receivers(s.receivers),data(r,s.receivers.receivers.size(),s.nt),modes(s.g),images(s.g){}
 void step(const Setup& s,std::size_t t,const d::DeviceBuffer<float>& source){d::add_receiver_transpose(wave,receivers,data,t-1,-1);d::compute_mode_attributes(wave.const_view(),modes);d::accumulate_rtm_images(source,modes,images,s.dt);d::update_elastic_stresses_cpml(wave,coeff,profile,cpml);d::update_elastic_velocities_cpml(wave,coeff,profile,cpml);}
};
int main(int argc,char** argv){try{
 need(argc==2,"Usage: rtm_three_layer <new output directory>");fs::path out=fs::u8path(argv[1]);need(!fs::exists(out),"Refusing to overwrite output");fs::create_directories(out);
 auto start=Clock::now();d::check(cudaFree(nullptr),"CUDA init");need(d::CudaForwardSession::propagation_precision_id()==1,"Expected FP32 solver");
 Setup s(out);auto cells=s.g.physical_cell_count();const double limit=n::elastic_cfl_dt_limit_s(s.g,3900,.9);need(s.dt<=limit,"CFL failed");
 std::size_t free=0,total=0;d::check(cudaMemGetInfo(&free,&total),"memory preflight");need(free>2ull*1024*1024*1024,"Need 2 GiB free VRAM");need(fs::space(out).available>24ull*1024*1024*1024,"Need 24 GiB free disk");
 cudaDeviceProp gpu{};d::check(cudaGetDeviceProperties(&gpu,0),"device info");
 std::ofstream meta(out/"parameters.json");meta<<std::setprecision(17)<<"{\"shape_xyz\":[200,80,160],\"allocated_xyz\":[236,116,196],\"spacing_m\":[10,10,10],\"origin_m\":[0,0,0],\"order\":12,\"halo\":6,\"cpml\":12,\"free_top\":false,\"dt\":"<<s.dt<<",\"nt\":"<<s.nt<<",\"first_time\":"<<s.dt<<",\"shots\":3,\"receivers_xy\":[96,9],\"receiver_count\":864,\"source_x\":[500,995,1490],\"source_y\":395,\"source_z\":40,\"frequency_hz\":20,\"delay_s\":0.06,\"moment_diagonal_nm\":1e10,\"background_smoothing_m\":100,\"checkpoint_steps\":200,\"precision\":\"FP32 propagation, float64 image accumulation\",\"gpu\":\""<<gpu.name<<"\",\"cfl_limit_s\":"<<limit<<",\"cfl_fraction\":"<<s.dt/limit<<",\"field_layout\":\"[z][y][x], x fastest\",\"record_layout\":\"[receiver][sample], X fastest within receiver array\",\"amplitude_unit\":\"m/s\",\"mode_units\":\"1/s\",\"image_units\":\"1/s\",\"propagation_adjoint\":false,\"fast_math\":false,\"slice_layers_xyz\":[100,40,60]}\n";meta.close();
 std::ofstream geometry(out/"receivers.csv");geometry<<std::setprecision(17)<<"id,x_m,y_m,z_m\n";for(std::size_t i=0;i<s.receivers.receivers.size();++i){auto p=s.receivers.receivers[i].receiver.physical_location;geometry<<i+1<<','<<p.x_m<<','<<p.y_m<<','<<p.z_m<<'\n';}geometry.close();
 std::ofstream timings(out/"timings.csv");timings<<"shot,phase,seconds\n";
 const char* cn[]{"vx","vy","vz"};const char* im[]{"pp","ps_x","ps_y","ps_z","illumination"};std::array<std::vector<double>,5> stack;for(auto& v:stack)v.assign(cells,0);
 std::size_t verified=0;bool checkpoint_equal=false;
 for(int shot=0;shot<3;++shot){auto dir=out/("shot_"+std::to_string(shot+1));fs::create_directory(dir);fs::create_directory(dir/"checkpoints");fs::create_directory(dir/"wavefield");
  auto source=s.source(shot);const auto context=[&](std::size_t t){return d::CheckpointContext{std::uint64_t(shot+1),t,"three-dipping-layer-fp32-v1"};};
  const auto checkpoint=[&](std::size_t t){return dir/"checkpoints"/("source_"+std::to_string(t)+".w3dc");};
  Traces truth,background,residual;auto phase=Clock::now();
  {auto f=s.session(s.truth,source);while(!f->finished()){auto t=f->completed_steps();auto next=std::min(s.nt,((t/200)+1)*200);(void)f->advance(next-t);if(shot==1&&(next==400||next==800||next==1200||next==2000))slices(*f,dir/"wavefield",next);std::cout<<"shot "<<shot+1<<" truth "<<next<<'/'<<s.nt<<std::endl;}truth=f->take_receiver_traces();}
  timings<<shot+1<<",truth_forward,"<<elapsed(phase)<<std::endl;phase=Clock::now();
  std::map<std::size_t,std::vector<float>> reference;
  {auto f=s.session(s.background,source);d::DeviceModeAttributes modes(s.g);while(!f->finished()){
    auto t=f->completed_steps();auto next=std::min(s.nt,((t/200)+1)*200);if(shot==0&&t<1237&&next>1237)next=1237;(void)f->advance(next-t);
    if(next==600||next==1200||next==2400||next==4000){d::compute_mode_attributes(f->device_wavefield_view(),modes,true);auto& v=reference[next];v.resize(cells);modes.fields[0].copy_to_host(v.data(),cells);}
    if(next%s.block==0&&next<s.nt)f->save_checkpoint(checkpoint(next),context(next));
    if(shot==0&&next==1237){auto expected=dir/"checkpoints/continuous_1237.w3dc",actual=dir/"checkpoints/restored_1237.w3dc";f->save_checkpoint(expected,context(next));auto restored=s.session(s.background,source);restored->restore_checkpoint(checkpoint(1200),context(1200));(void)restored->advance(37);restored->save_checkpoint(actual,context(next));checkpoint_equal=same_files(expected,actual);need(checkpoint_equal,"Full checkpoint continuation bytes differ");std::cout<<"PASS nine fields + CPML + receiver prefix checkpoint continuation"<<std::endl;}
    std::cout<<"shot "<<shot+1<<" background/checkpoint "<<next<<'/'<<s.nt<<std::endl;
   }background=f->take_receiver_traces();}
  timings<<shot+1<<",background_and_checkpoint,"<<elapsed(phase)<<std::endl;
  for(int c=0;c<3;++c){residual[c].resize(truth[c].size());bool nonzero=false;for(std::size_t i=0;i<truth[c].size();++i){need(std::isfinite(truth[c][i])&&std::isfinite(background[c][i]),"Nonfinite records");residual[c][i]=float(double(truth[c][i])-background[c][i]);nonzero|=residual[c][i]!=0;}need(nonzero,"Zero residual component");write(dir/(std::string("true_")+cn[c]+".f32"),truth[c]);write(dir/(std::string("background_")+cn[c]+".f32"),background[c]);write(dir/(std::string("residual_")+cn[c]+".f32"),residual[c]);}
  truth={};background={};phase=Clock::now();
  {Reverse reverse(s,residual);d::DeviceBuffer<float> source_p(cells);std::vector<float> scalar(cells);auto end=s.nt;
   while(end){auto begin=((end-1)/s.block)*s.block;auto archive_path=dir/"source_p_block.f32";
    {auto f=s.session(s.background,source);if(begin)f->restore_checkpoint(checkpoint(begin),context(begin));d::DeviceModeAttributes modes(s.g);std::ofstream archive(archive_path,std::ios::binary);
     for(auto time=begin+1;time<=end;++time){(void)f->advance(1);d::compute_mode_attributes(f->device_wavefield_view(),modes,true);modes.fields[0].copy_to_host(scalar.data(),cells);auto ref=reference.find(time);if(ref!=reference.end()){need(std::memcmp(ref->second.data(),scalar.data(),cells*4)==0,"Recomputed source attribute mismatch");++verified;}archive.write((const char*)scalar.data(),cells*4);}archive.close();need(bool(archive)&&fs::file_size(archive_path)==(end-begin)*cells*4,"Source archive incomplete");}
    {std::ifstream archive(archive_path,std::ios::binary);for(auto time=end;time>begin;--time){archive.seekg(std::streamoff((time-begin-1)*cells*4));archive.read((char*)scalar.data(),cells*4);need(bool(archive),"Source archive read failed");source_p.copy_from_host(scalar.data(),cells);reverse.step(s,time,source_p);}}
    d::synchronize();fs::remove(archive_path);end=begin;std::cout<<"shot "<<shot+1<<" RTM remaining "<<end<<'/'<<s.nt<<std::endl;
   }
   for(int c=0;c<5;++c){std::vector<double> v(cells);reverse.images.fields[c].copy_to_host(v.data(),cells);for(std::size_t i=0;i<cells;++i){need(std::isfinite(v[i]),"Nonfinite image");stack[c][i]+=v[i];}write(dir/(std::string(im[c])+".f64"),v);}
  }timings<<shot+1<<",reconstruction_and_reverse_image,"<<elapsed(phase)<<std::endl;
 }
 for(int c=0;c<5;++c)write(out/(std::string("stack_")+im[c]+".f64"),stack[c]);need(verified==12&&checkpoint_equal,"Missing checkpoint checks");
 std::ofstream done(out/"completion.json");done<<"{\"status\":\"complete\",\"shots_finished\":3,\"source_attribute_checks_bitwise\":"<<verified<<",\"full_checkpoint_continuation_bitwise\":true,\"wall_s\":"<<elapsed(start)<<"}\n";
 std::cout<<"COMPLETE wall_s="<<elapsed(start)<<std::endl;return 0;
 }catch(const std::exception& e){std::cerr<<"RTM FAILED: "<<e.what()<<std::endl;return 1;}}
