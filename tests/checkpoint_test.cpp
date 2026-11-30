#include "wave3d/cuda/forward_session.hpp"
#include "../src/solver/checkpoint_io.hpp"
#include <chrono>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>

namespace n=wave3d;namespace d=n::cuda;namespace fs=std::filesystem;
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
template<class F>void rejects(F&& action){bool rejected=false;try{action();}catch(const std::exception&){rejected=true;}check(rejected,"Invalid checkpoint accepted");}
std::string digest(const std::string& value){d::checkpoint_detail::Sha256 h;h.add(value.data(),value.size());std::ostringstream text;for(auto byte:h.finish())text<<std::hex<<std::setw(2)<<std::setfill('0')<<unsigned(byte);return text.str();}
struct Fixture {
    n::Grid3D grid; n::ElasticCoefficients coefficients;n::PreparedMomentTensorSource source;n::PreparedSurfaceTraction load;n::PreparedReceiverSet receivers;n::CpmlProfile profile;std::optional<n::TractionFreeSurface> surface;
    bool traction;static constexpr std::size_t steps=640;
    Fixture(int order,bool free_top,bool use_load):grid{20,14,20,10,10,10,n::spatial_radius(order),{6,6},{6,6},{free_top?0u:6u,6},order},traction(use_load){
        auto model=n::make_homogeneous_model(grid,{3000,1500,2200});for(std::size_t i=grid.physical_cell_count()/2;i<model.vp_m_s.size();++i){model.vp_m_s[i]=4200;model.vs_m_s[i]=2300;model.density_kg_m3[i]=2500;}
        coefficients=n::prepare_elastic_coefficients(model);
        source=n::prepare_moment_tensor_source_stencils(grid,n::prepare_moment_tensor_source(grid,{95.3,65.2,50},0,{1e9,-4e8,8e8,2e8,-3e8,1e8},{20,.025,1}));
        if(free_top){surface=n::prepare_traction_free_surface(grid);load=n::prepare_surface_traction(grid,{{95.3,65.2,0},40,30,1e4,20,.025});}
        receivers=n::prepare_receiver_stencils(grid,n::prepare_receiver_set(grid,{{85,65,free_top?0.:30.},{105,65,40}}));
        profile=n::prepare_cpml_profile(grid,{.00025,4200,20,1e-3,2,1,{true,true,true,true,!free_top,true}});
    }
    std::unique_ptr<d::CudaForwardSession> make()const{if(traction)return std::make_unique<d::CudaForwardSession>(coefficients,load,receivers,profile,surface,steps);return std::make_unique<d::CudaForwardSession>(coefficients,source,receivers,profile,surface,steps);}
};
struct State {std::array<std::vector<float>,9> fields;std::array<std::vector<float>,18> cpml;std::array<std::vector<float>,3> traces;};
State capture(d::CudaForwardSession& session){State state;n::ElasticWavefield w(session.grid());session.download_wavefield(w);
    state.fields={std::move(w.vx_m_s),std::move(w.vy_m_s),std::move(w.vz_m_s),std::move(w.sxx_pa),std::move(w.syy_pa),std::move(w.szz_pa),std::move(w.sxy_pa),std::move(w.sxz_pa),std::move(w.syz_pa)};
    n::CpmlState cp(session.grid());session.download_cpml_state(cp);state.cpml=std::move(cp.fields);session.refresh_receiver_preview();for(int c=0;c<3;++c)state.traces[c]=session.receiver_history(c);return state;
}
void equal(const State& a,const State& b){const auto compare=[](const auto& x,const auto& y){for(std::size_t i=0;i<x.size();++i)check(x[i].size()==y[i].size()&&std::memcmp(x[i].data(),y[i].data(),x[i].size()*sizeof(float))==0,"Checkpoint continuation changed state/sample bits");};compare(a.fields,b.fields);compare(a.cpml,b.cpml);compare(a.traces,b.traces);}
std::vector<unsigned char> read(const fs::path& path){std::ifstream in(path,std::ios::binary);return {std::istreambuf_iterator<char>(in),{}};}
void write(const fs::path& path,const std::vector<unsigned char>& data){std::ofstream out(path,std::ios::binary);out.write(reinterpret_cast<const char*>(data.data()),data.size());check(bool(out),"Cannot create corrupt fixture");}
void restore_cases(const fs::path& directory,int order,bool top,bool traction){
    Fixture fixture(order,top,traction);auto continuous=fixture.make();(void)continuous->advance_remaining();const auto expected=capture(*continuous);continuous.reset();bool nonzero=false;
    for(const auto& field:expected.traces)for(float value:field)nonzero|=value!=0;check(nonzero,"All-zero checkpoint trace fixture");
    bool cp_nonzero=false;for(const auto& field:expected.cpml)for(float value:field)cp_nonzero|=value!=0;check(cp_nonzero,"Checkpoint fixture never reached CPML");
    for(std::size_t cut:{1u,255u,256u,257u,512u,640u}){
        const auto path=directory/("o"+std::to_string(order)+"-t"+std::to_string(top)+"-s"+std::to_string(traction)+"-n"+std::to_string(cut)+".w3dc");
        const d::CheckpointContext context{17,cut/2,"shot17; raw-prefix; output-stride2"};State saved;
        {auto session=fixture.make();(void)session->advance(cut);session->save_checkpoint(path,context);saved=capture(*session);rejects([&]{session->save_checkpoint(path,context);});}
        auto restored=fixture.make();restored->restore_checkpoint(path,context);check(restored->completed_steps()==cut&&restored->archived_receiver_steps()==cut,"Checkpoint lost time/archive cursor");equal(saved,capture(*restored));
        const auto time=restored->last_completed_step();check(time&&time->velocity_time_s==cut*.00025&&time->stress_time_s==(double(cut)-.5)*.00025,"Checkpoint changed staggered time levels");
        rejects([&]{restored->restore_checkpoint(path,context);});while(!restored->finished())(void)restored->advance(17);equal(expected,capture(*restored));
        if(order==12&&top&&!traction&&cut==257){
            auto original=read(path);auto corrupt=original;corrupt.back()^=1;const auto broken=directory/"bad-crc.w3dc";write(broken,corrupt);
            auto fresh=fixture.make();rejects([&]{fresh->restore_checkpoint(broken,context);});check(!fresh->failed()&&fresh->completed_steps()==0,"Corrupt preflight modified fresh session");(void)fresh->advance(1);
            auto wrong=context;++wrong.output_cursor;fresh=fixture.make();rejects([&]{fresh->restore_checkpoint(path,wrong);});
            auto changed=fixture;changed.coefficients.lambda_pa[0]=std::nextafter(changed.coefficients.lambda_pa[0],std::numeric_limits<float>::infinity());fresh=changed.make();rejects([&]{fresh->restore_checkpoint(path,context);});
            changed=fixture;changed.source.source.moment.m_xy_nm+=1;fresh=changed.make();rejects([&]{fresh->restore_checkpoint(path,context);});
            changed=fixture;changed.receivers=n::prepare_receiver_stencils(changed.grid,n::prepare_receiver_set(changed.grid,{{86,65,0},{105,65,40}}));fresh=changed.make();rejects([&]{fresh->restore_checkpoint(path,context);});
            changed=fixture;auto parameters=changed.profile.parameters;parameters.target_reflection=.002;changed.profile=n::prepare_cpml_profile(changed.grid,parameters);fresh=changed.make();rejects([&]{fresh->restore_checkpoint(path,context);});
            changed=fixture;parameters=changed.profile.parameters;parameters.dt_s=.0003;changed.profile=n::prepare_cpml_profile(changed.grid,parameters);fresh=changed.make();rejects([&]{fresh->restore_checkpoint(path,context);});
            // Repair CRCs after tampering with an array count: preflight must
            // still reject the layout without touching the fresh GPU state.
            corrupt=original;const auto first_array=192+d::checkpoint_detail::get(corrupt.data()+104,8);
            d::checkpoint_detail::put(corrupt.data()+first_array,fixture.grid.allocated_cell_count()+1,8);
            d::checkpoint_detail::Crc32 body_crc;body_crc.add(corrupt.data()+192,corrupt.size()-192);d::checkpoint_detail::put(corrupt.data()+112,body_crc.value(),4);
            d::checkpoint_detail::put(corrupt.data()+116,0,4);d::checkpoint_detail::Crc32 header_crc;header_crc.add(corrupt.data(),192);d::checkpoint_detail::put(corrupt.data()+116,header_crc.value(),4);
            write(broken,corrupt);fresh=fixture.make();rejects([&]{fresh->restore_checkpoint(broken,context);});check(!fresh->failed()&&fresh->completed_steps()==0,"Malformed count bypassed checkpoint preflight");
            corrupt=original;d::checkpoint_detail::put(corrupt.data()+8,99,4);write(broken,corrupt);fresh=fixture.make();rejects([&]{fresh->restore_checkpoint(broken,context);});
            corrupt=original;corrupt.pop_back();write(broken,corrupt);fresh=fixture.make();rejects([&]{fresh->restore_checkpoint(broken,context);});
        }
        fs::remove(path);
    }
    std::cout<<"PASS lossless checkpoint order="<<order<<" free_top="<<top<<" traction="<<traction<<" cuts=1,255,256,257,512,640; allocated nine fields, 18 CPML, 3-C records bitwise\n";
}
int main(int argc,char** argv){fs::path directory;bool owned=false;const auto cleanup=[&]{if(owned&&fs::weakly_canonical(directory).parent_path()==fs::weakly_canonical(fs::temp_directory_path())&&!fs::is_symlink(directory))fs::remove_all(directory);};
    try{
        check(digest("")=="e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855","SHA256 empty self-test failed");check(digest("abc")=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad","SHA256 abc self-test failed");
        check(digest(std::string(1000000,'a'))=="cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0","SHA256 multiblock self-test failed");
        if(argc==3&&std::string(argv[1])=="--write-fixture"){Fixture f(12,true,false);auto session=f.make();(void)session->advance(257);session->save_checkpoint(fs::u8path(argv[2]));return 0;}
        if(argc==3&&std::string(argv[1])=="--reject-fixture"){Fixture f(12,true,false);auto session=f.make();rejects([&]{session->restore_checkpoint(fs::u8path(argv[2]));});return 0;}
        directory=fs::temp_directory_path()/("wave3d-checkpoint-"+std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count()));owned=fs::create_directory(directory);check(owned,"Checkpoint fixture directory collision");
        for(int order:{4,8,12}){restore_cases(directory,order,false,false);restore_cases(directory,order,true,false);restore_cases(directory,order,true,true);}cleanup();return 0;
    }catch(const std::exception& e){try{cleanup();}catch(...){}std::cerr<<e.what()<<'\n';return 1;}}
