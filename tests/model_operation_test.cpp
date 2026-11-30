#include "workbench/model.hpp"
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <sstream>

namespace fs=std::filesystem;
using namespace workbench;
namespace {
void check(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
struct Fixtures {
    fs::path directory;
    std::vector<fs::path> owned;
    Fixtures(){directory=fs::temp_directory_path()/("wave3d-model-operation-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        check(fs::create_directory(directory),"Cannot create exclusive model-operation test directory");}
    fs::path file(const std::string& name){auto result=directory/name;owned.push_back(result);auto part=result;part+=L".part";owned.push_back(part);return result;}
    void cleanup(){for(const auto& path:owned){std::error_code error;fs::remove(path,error);if(error)throw std::runtime_error("Cannot clean owned model-operation fixture");}
        std::error_code error;fs::remove(directory,error);if(error||fs::exists(directory))throw std::runtime_error("Model-operation fixture directory was not empty");}
    ~Fixtures(){try{cleanup();}catch(const std::exception& error){std::cerr<<error.what()<<'\n';}}
};
std::vector<unsigned char> bytes(const fs::path& path){std::ifstream in(path,std::ios::binary);check(bool(in),"Cannot read test output");return {std::istreambuf_iterator<char>(in),{}};}
std::uint32_t bits(float value){std::uint32_t result=0;std::memcpy(&result,&value,4);return result;}
void append_u32(std::vector<unsigned char>& out,std::uint32_t value){for(int i=0;i<4;++i)out.push_back(static_cast<unsigned char>(value>>(8*i)));}
std::vector<unsigned char> reference_s3dm(const Model& model){
    const auto& g=model.physical.grid;std::vector<unsigned char> out{'S','3','D','M','O','D','1',0};
    for(const auto value:{std::uint32_t(1),std::uint32_t(g.nx),std::uint32_t(g.ny),std::uint32_t(g.nz),
        std::uint32_t(g.x_boundary.lower_absorbing),std::uint32_t(model.free_top?1:0),bits(float(g.dx_m))})append_u32(out,value);
    for(std::size_t i=0;i<g.physical_cell_count();++i){append_u32(out,bits(model.physical.vp_m_s[i]));
        append_u32(out,bits(model.physical.vs_m_s[i]));append_u32(out,bits(model.physical.density_kg_m3[i]));}
    return out;
}
std::uint64_t fingerprint(const Model& model){std::uint64_t result=1469598103934665603ull;
    for(const auto* values:{&model.physical.vp_m_s,&model.physical.vs_m_s,&model.physical.density_kg_m3})for(float value:*values){result^=bits(value);result*=1099511628211ull;}return result;}
Config configuration(){Config c;c.nx=72;c.ny=64;c.nz=32;c.pml=6;c.steps=521;c.batch=17;c.preset=7;
    c.source[0]=355;c.source[1]=315;c.source[2]=90;c.rx=8;c.receiver_origin[1]=315;c.receiver_spacing[0]=40;return c;}
using Predicate=std::function<bool(const OperationProgress&)>;
template<class F>void cancelled(F run,Predicate predicate){
    OperationControl* observed=nullptr;bool reached=false;
    OperationControl control([&](const OperationProgress& p){if(predicate(p)){reached=true;observed->request_cancel();}});observed=&control;
    bool threw=false;try{OperationScope scope(control);run();}catch(const OperationCancelled&){threw=true;}
    check(reached&&threw&&control.cancel_requested(),"Real operation did not observe deterministic cancellation");
    check(current_operation==nullptr,"Cancellation left a bound operation scope");
}
Predicate during(const char* phase){return [=](const OperationProgress& p){return p.phase==phase&&p.completed>0&&(!p.total||p.completed<p.total);};}
Predicate at(const char* phase){return [=](const OperationProgress& p){return p.phase==phase;};}
template<class F>void cancelled_output(const fs::path& path,F write,Predicate predicate){
    cancelled(write,std::move(predicate));auto part=path;part+=L".part";
    check(!fs::exists(path)&&!fs::exists(part),"Cancelled operation committed output or retained .part");
}
template<class F>void refuses_existing(const fs::path& path,F write){
    {std::ofstream out(path,std::ios::binary);out<<"keep original target\n";}
    const auto before=bytes(path);bool threw=false;try{write();}catch(const std::exception&){threw=true;}
    check(threw&&bytes(path)==before,"Existing target was overwritten");auto part=path;part+=L".part";check(!fs::exists(part),"Refused existing target left .part");
}
template<class F>void normal_with_progress(F run,std::set<std::string>& phases){
    OperationControl control([&](const OperationProgress& p){check(!p.total||p.completed<=p.total,"Progress exceeded its declared total");phases.insert(p.phase);});
    OperationScope scope(control);run();check(!control.cancel_requested(),"Normal operation requested cancellation");
}
void model_checks(Fixtures& fixture){
    const auto c=configuration();const auto model=generate(c);const auto original=fingerprint(model);
    check(model.physical.grid.physical_cell_count()*12>1024*1024,"S3DM test does not cross a bounded I/O block");
    cancelled([&]{(void)generate(c);},during("Allocate model"));
    cancelled([&]{(void)generate(c);},during("Generate model"));
    cancelled([&]{validate(c,model);},during("Validate model"));
    cancelled([&]{validate(c,model);},at("Validate acquisition"));
    OperationControl pre_cancelled;pre_cancelled.request_cancel();bool caught=false;
    try{OperationScope scope(pre_cancelled);(void)generate(c);}catch(const OperationCancelled&){caught=true;}check(caught,"Pre-cancelled generation was not refused");
    std::set<std::string> phases;
    normal_with_progress([&]{const auto regenerated=generate(c);check(fingerprint(regenerated)==original,"Progress changed generated float bits");validate(c,regenerated);},phases);
    const auto source=fixture.file("source.s3dm");write_s3dm(source,model);check(bytes(source)==reference_s3dm(model),"Blocked S3DM bytes differ from canonical v1 format");
    const auto progressed=fixture.file("progressed.s3dm");normal_with_progress([&]{write_s3dm(progressed,model);},phases);
    check(bytes(source)==bytes(progressed),"S3DM progress changed file bits");
    Model restored;normal_with_progress([&]{restored=read_s3dm(source);},phases);
    check(fingerprint(restored)==original&&wave3d::same_grid_geometry(restored.physical.grid,model.physical.grid)&&restored.free_top==model.free_top,"S3DM roundtrip changed model bits or geometry");
    cancelled([&]{(void)read_s3dm(source);},during("Allocate S3DM model"));
    cancelled([&]{(void)read_s3dm(source);},during("Read S3DM payload"));
    const auto partial=fixture.file("cancel-payload.s3dm"),commit=fixture.file("cancel-commit.s3dm"),existing=fixture.file("existing.s3dm");
    cancelled_output(partial,[&]{write_s3dm(partial,model);},during("Write S3DM payload"));
    cancelled_output(commit,[&]{write_s3dm(commit,model);},at("Commit output"));
    refuses_existing(existing,[&]{write_s3dm(existing,model);});
    check(fingerprint(model)==original,"Cancelled operations modified their input model");
    for(const auto* phase:{"Allocate model","Generate model","Validate model","Read S3DM payload","Write S3DM payload","Commit output"})check(phases.count(phase)!=0,"Successful model operation omitted a progress phase");
}
void config_checks(Fixtures& fixture){
    const std::string linked="models/layer \"quoted\".s3dm";
    for(int version=1;version<=2;++version){
        auto c=configuration();if(version==2){c.shot_rows=2;c.shot_dy=.25;c.output_sampling.mode=OutputSamplingMode::Interval;c.output_sampling.interval_s=.0007;
            c.output_sampling.target_samples=17;c.world_origin[0]=12345.75;c.world_origin[1]=-987.5;c.cmp_bin[0]=12.5;c.cmp_bin[1]=6.25;}
        const auto label=std::to_string(version);const auto source=fixture.file("config"+label+".w3d"),progressed=fixture.file("config-progress"+label+".w3d");
        write_config(source,c,linked);std::set<std::string> phases;normal_with_progress([&]{write_config(progressed,c,linked);},phases);
        check(bytes(source)==bytes(progressed),"Configuration progress changed file bytes");
        Config restored;std::string restored_path;normal_with_progress([&]{restored=read_config(source,restored_path);},phases);
        check(restored_path==linked,"Configuration changed its quoted model path");
        const auto roundtrip=fixture.file("config-roundtrip"+label+".w3d");write_config(roundtrip,restored,restored_path);
        check(bytes(source)==bytes(roundtrip),"Configuration roundtrip changed v1/v2 field values");
        std::string retained="caller retains this path";
        cancelled([&]{(void)read_config(source,retained);},during("Read configuration fields"));
        check(retained=="caller retains this path","Cancelled configuration read partially changed caller model path");
        cancelled([&]{(void)read_config(source,retained);},at("Validate configuration"));
        check(retained=="caller retains this path","Cancellation at configuration validation changed caller model path");
        const auto partial=fixture.file("config-cancel"+label+".w3d"),commit=fixture.file("config-commit"+label+".w3d"),existing=fixture.file("config-existing"+label+".w3d");
        cancelled_output(partial,[&]{write_config(partial,c,linked);},during("Write configuration"));
        cancelled_output(commit,[&]{write_config(commit,c,linked);},at("Commit output"));
        refuses_existing(existing,[&]{write_config(existing,c,linked);});
        check(phases.count("Write configuration")&&phases.count("Read configuration fields")&&phases.count("Commit output"),"Configuration omitted expected progress stages");
    }
}
template<class F>void rejected(F run,const char* message){bool threw=false;try{run();}catch(const std::exception&){threw=true;}check(threw,message);}
void composition_checks(Fixtures& fixture){
    Config c;c.nx=c.ny=c.nz=24;c.pml=6;c.custom_model=true;c.material={3000,1500,2200};
    MaterialRegion layer;layer.name="Layer with \"quotes\"";layer.lower={0,0,4};layer.upper={23,23,12};
    layer.top={4000,2000,2400};layer.bottom={6000,3000,2600};layer.gradient=true;c.regions={layer};
    const auto sample=[](const Model& m,int x,int y,int z){const auto& g=m.physical.grid;return m.physical.vp_m_s[x+g.nx*(y+g.ny*z)];};
    auto m=generate(c);check(sample(m,12,12,3)==3000&&sample(m,12,12,4)==4000&&sample(m,12,12,8)==5000&&sample(m,12,12,12)==6000,
        "Layer membership or gradient endpoint/midpoint values are wrong");
    MaterialRegion box;box.shape=RegionShape::Box;box.name="Rotated box";box.lower={8,9,6};box.upper={16,15,10};box.rotation_deg=90;box.top={4500,2250,2500};
    c.regions.push_back(box);m=generate(c);check(sample(m,12,15,8)==4500&&sample(m,16,12,8)==5000,"Rotated rectangular body bounds are wrong");
    MaterialRegion ellipsoid;ellipsoid.shape=RegionShape::Ellipsoid;ellipsoid.name="Lens";ellipsoid.lower={8,8,4};ellipsoid.upper={16,16,12};ellipsoid.top={7000,3500,2800};
    c.regions.push_back(ellipsoid);m=generate(c);check(sample(m,12,12,8)==7000&&sample(m,16,16,8)==5000,"Ellipsoid boundary or override order is wrong");
    std::swap(c.regions[1],c.regions[2]);m=generate(c);check(sample(m,12,12,8)==4500,"Reordering bodies did not change overlap priority");
    c.regions[2].enabled=false;m=generate(c);check(sample(m,12,12,8)==7000,"Disabled bodies still override material");
    MaterialRegion cylinder=ellipsoid;cylinder.name="Column";cylinder.shape=RegionShape::Cylinder;cylinder.top={6500,3200,2700};c.regions.push_back(cylinder);
    m=generate(c);check(sample(m,14,12,4)==6500&&sample(m,17,12,4)==4000,"Cylinder vertical cap or radial support is wrong");
    const auto path=fixture.file("composition.w3d");write_config(path,c,"");std::string linked;
    const auto restored=read_config(path,linked);const auto saved=fixture.file("composition-roundtrip.w3d");write_config(saved,restored,linked);
    check(bytes(path)==bytes(saved)&&fingerprint(generate(restored))==fingerprint(m),"Version-4 composition changed geometry/material bits on roundtrip");
    auto malformed=bytes(path);std::string text(malformed.begin(),malformed.end());const auto marker=text.find("region_count 4");check(marker!=std::string::npos,"Missing region fixture field");
    text.replace(marker,std::string("region_count 4").size(),"region_count 129");const auto bad=fixture.file("too-many-regions.w3d");{std::ofstream out(bad);out<<text;}
    linked="retain caller path";rejected([&]{(void)read_config(bad,linked);},"Unbounded region count accepted");check(linked=="retain caller path","Failed recipe read changed caller path");
    c.regions={layer};c.regions[0].gradient=false;c.regions[0].tilt[0]=1;m=generate(c);
    check(sample(m,20,12,10)==3000&&sample(m,4,12,2)==4000&&sample(m,20,12,20)==4000,"Tilted-layer coordinates do not reference the model centre");
    c.regions[0].tilt[0]=0;c.regions[0].lower[2]=4.5;c.regions[0].upper[2]=8.5;m=generate(c);
    check(sample(m,12,12,4)==3000&&sample(m,12,12,5)==4000&&sample(m,12,12,9)==3000,"Fractional region bounds were rounded before membership testing");
    cancelled([&]{(void)generate(c);},during("Compose material regions"));
    c.regions[0].top.vs_m_s=0;rejected([&]{(void)generate(c);},"Fluid/zero-Vs material accepted by the solid solver");
    c.regions[0].top=layer.top;c.regions[0].upper[2]=c.regions[0].lower[2];rejected([&]{(void)generate(c);},"Inverted/empty region accepted");
    std::cout<<"Composition checks passed: gradient endpoints, rotated boxes, ellipsoid/cylinder support, tilt, fractional bounds, precedence, v4 persistence and cancellation\n";
}
void raw_material_checks(Fixtures& fixture){
    Config c;c.nx=c.ny=c.nz=24;c.pml=6;c.preset=7;const auto model=generate(c);const auto expected=fingerprint(model);
    const std::vector<float>* fields[]{&model.physical.vp_m_s,&model.physical.vs_m_s,&model.physical.density_kg_m3};
    for(int big=0;big<2;++big){std::array<fs::path,3> paths;
        for(int component=0;component<3;++component){paths[component]=fixture.file("raw-"+std::to_string(big)+"-"+std::to_string(component)+".bin");
            std::ofstream out(paths[component],std::ios::binary);for(float value:*fields[component]){const auto word=bits(value);
                for(int b=0;b<4;++b)out.put(char(word>>(8*(big?3-b:b))));}}
        check(fingerprint(read_raw_materials(c,paths,big!=0))==expected,"Raw float32 import changed bits, byte order or X-fastest layout");
        cancelled([&]{(void)read_raw_materials(c,paths,big!=0);},during("Read raw model"));
        if(!big){std::ofstream out(paths[2],std::ios::binary|std::ios::in);const unsigned char nan[]{0,0,192,127};out.write(reinterpret_cast<const char*>(nan),4);out.close();
            rejected([&]{(void)read_raw_materials(c,paths);},"Non-finite raw density accepted");}
        else{std::ofstream out(paths[2],std::ios::binary|std::ios::app);out.put(0);out.close();
            rejected([&]{(void)read_raw_materials(c,paths,true);},"Trailing bytes in headerless raw model accepted");}
    }
    std::cout<<"Raw material checks passed: little/big-endian exact bits, layout, length, invalid density and cancellation\n";
}
void vti_checks(Fixtures& fixture){
    const auto model=generate(configuration());const auto before=fingerprint(model);const auto& g=model.physical.grid;
    const WavePlaneReader read=[&](int component,std::size_t z,std::vector<float>& plane){
        for(std::size_t i=0;i<plane.size();++i)plane[i]=float(double(component)*1000+double(z)*10+double(i)*.001);};
    for(const auto encoding:{VtiEncoding::Ascii,VtiEncoding::Appended})for(int wave=0;wave<2;++wave){
        const std::string tag=std::string(wave?"wave-":"model-")+(encoding==VtiEncoding::Ascii?"ascii":"appended");
        const auto source=fixture.file(tag+".vti"),progressed=fixture.file(tag+"-progress.vti");
        const auto write=[&](const fs::path& path){if(wave)write_wave_vti(path,g,read,.625,.624875,encoding);else write_vti(path,model,encoding);};
        write(source);std::set<std::string> phases;normal_with_progress([&]{write(progressed);},phases);
        check(bytes(source)==bytes(progressed),"VTI progress changed model/wave output bytes");
        const auto partial=fixture.file(tag+"-cancel.vti"),commit=fixture.file(tag+"-commit.vti"),existing=fixture.file(tag+"-existing.vti");
        cancelled_output(partial,[&]{write(partial);},during(encoding==VtiEncoding::Ascii?"Write VTI ASCII":"Write appended VTI"));
        cancelled_output(commit,[&]{write(commit);},at("Commit output"));
        refuses_existing(existing,[&]{write(existing);});
        check(phases.count(encoding==VtiEncoding::Ascii?"Write VTI ASCII":"Write appended VTI")&&phases.count("Commit output"),"VTI omitted streaming/commit progress");
    }
    check(fingerprint(model)==before,"VTI cancellation modified the model");
    const auto queued=fixture.file("already-cancelled.vti");OperationControl control;control.request_cancel();bool threw=false;
    try{OperationScope scope(control);write_vti(queued,model);}catch(const OperationCancelled&){threw=true;}
    auto part=queued;part+=L".part";check(threw&&!fs::exists(queued)&&!fs::exists(part),"Queued cancellation created VTI output");
}
}

int main(){try{Fixtures fixture;model_checks(fixture);config_checks(fixture);composition_checks(fixture);raw_material_checks(fixture);vti_checks(fixture);fixture.cleanup();check(!fs::exists(fixture.directory),"Fixture directory remained");
    std::cout<<"Model operation progress/cancellation checks passed\n";return 0;
}catch(const std::exception& error){std::cerr<<"Model operation test: "<<error.what()<<'\n';return 1;}}
