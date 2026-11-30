#pragma once
#ifdef WAVE3D_ENABLE_CUDA
#include "graphics/camera.hpp"
#include "graphics/scalar_target.hpp"
#include "scalar_scope_validation.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

namespace workbench::volume_perspective_validation_detail {
using Target=wave3d::graphics::ScalarTarget;
namespace G=wave3d::graphics;
namespace S=scalar_scope_validation_detail;
struct Checks {
    std::size_t count=0,pixels=0,hits=0,misses=0;
    void require(bool condition,const char* message){++count;if(!condition)throw std::runtime_error(message);}
    template<class F>void rejects(F function,const char* message){bool failed=false;try{function();}catch(const std::exception&){failed=true;}require(failed,message);}
};
inline bool same_layout(wave3d::VolumeLayout first,wave3d::VolumeLayout second){return first.nx==second.nx&&first.ny==second.ny&&first.nz==second.nz;}
struct Fixture {
    wave3d::Grid3D grid;
    Target target;
    std::vector<float> packed;
    Fixture(wave3d::VolumeLayout shape,int width,int height):grid{shape.nx,shape.ny,shape.nz,10,10,10,0,{},{},{}},packed(shape.cells()*2){
        target.allocate(true,shape,width,height);
    }
    template<class Fill>void upload(Fill fill){
        const auto shape=target.layout();
        for(std::size_t z=0;z<shape.nz;++z)for(std::size_t y=0;y<shape.ny;++y)for(std::size_t x=0;x<shape.nx;++x){
            const glm::dvec3 q{shape.nx>1?double(x)/double(shape.nx-1):0,shape.ny>1?double(y)/double(shape.ny-1):0,shape.nz>1?double(z)/double(shape.nz-1):0};
            const auto sample=fill(q);const auto index=(x+shape.nx*(y+shape.ny*z))*2;packed[index]=sample[0];packed[index+1]=sample[1];}
        S::Restore restore;glBindBuffer(GL_PIXEL_UNPACK_BUFFER,target.pbo().id());
        glBufferSubData(GL_PIXEL_UNPACK_BUFFER,0,GLsizeiptr(packed.size()*sizeof(float)),packed.data());
        constexpr std::uint32_t sentinel=0x45ab93cdu;
        glBufferSubData(GL_PIXEL_UNPACK_BUFFER,GLintptr(packed.size()*sizeof(float)),sizeof(sentinel),&sentinel);
        S::check_gl("Perspective fixture scalar upload failed");target.upload();
    }
};
inline std::vector<unsigned char> payload(const Target& target){
    S::Restore restore;std::vector<unsigned char> result(target.pbo().bytes());glBindBuffer(GL_PIXEL_UNPACK_BUFFER,target.pbo().id());
    glGetBufferSubData(GL_PIXEL_UNPACK_BUFFER,0,GLsizeiptr(result.size()),result.data());S::check_gl("Perspective fixture PBO readback failed");return result;
}
inline std::vector<unsigned char> pixels(const Target& target){return S::read_pixels(target,target.output_width(),target.output_height());}
inline wave3d::ViewOptions options(){
    wave3d::ViewOptions result;result.volume=true;result.perspective=true;result.size_consistent_opacity=false;
    result.yaw=.65f;result.pitch=.35f;result.camera_distance=1.65f;result.automatic=false;result.range=1;result.reference_max=0;
    result.material_enabled=true;result.material_palette=2;result.material_min=0;result.material_max=1;result.material_brightness=1;
    result.model_opacity=.1f;result.gamma=.7f;result.volume_sharpness=1.15f;result.opacity=.45f;result.volume_opacity=.12f;
    result.threshold=.01f;result.volume_threshold=.015f;result.unipolar_magnitude=true;result.density_transfer=true;return result;
}
struct Segment {
    wave3d::graphics::OrbitRay ray{};
    glm::dvec3 extent{};
    double first=0,length=0;
    glm::dvec3 physical(double distance)const{const auto world=ray.origin+(first+distance)*ray.direction;
        return {world.x/extent.x+.5,world.z/extent.z+.5,.5-world.y/extent.y};}
};
inline Segment segment(const wave3d::Grid3D& grid,const wave3d::ViewOptions& view,int width,int height,int x,int y){
    const double maximum=double(std::max({grid.nx,grid.ny,grid.nz}));Segment result;
    result.extent={double(grid.nx)/maximum,double(grid.nz)/maximum,double(grid.ny)/maximum};
    const G::PerspectiveOrbitCamera camera{view.yaw,view.pitch,view.camera_distance,view.pan_x,view.pan_y};
    // GL texture rows start at the bottom. The camera API uses the exact UI
    // top-left pixel center; the image is displayed with vertically flipped UV.
    result.ray=camera.ray({(double(x)+.5)/width,1-(double(y)+.5)/height},view.viewport_aspect>0?view.viewport_aspect:double(width)/height);
    double first=0,last=std::numeric_limits<double>::infinity();
    for(int axis=0;axis<3;++axis){const double origin=result.ray.origin[axis],direction=result.ray.direction[axis],half=result.extent[axis]*.5;
        if(std::abs(direction)<1e-14){if(std::abs(origin)>half)return result;}
        else{const double a=(-half-origin)/direction,b=(half-origin)/direction;first=std::max(first,std::min(a,b));last=std::min(last,std::max(a,b));}}
    if(last>first){result.first=first;result.length=last-first;}return result;
}
inline std::array<double,3> palette(const wave3d::ViewOptions& view,double normalized_value){
    const double q=std::clamp(view.component==3&&view.unipolar_magnitude?normalized_value:normalized_value*.5+.5,0.0,1.0)*4;
    const int index=std::min(int(q),3);const double weight=q-index;std::array<double,3> result{};
    for(int channel=0;channel<3;++channel)result[std::size_t(channel)]=view.palette[index*3+channel]*(1-weight)+view.palette[(index+1)*3+channel]*weight;
    return result;
}
inline std::array<double,4> uniform(const Segment& line,const wave3d::Grid3D& grid,const wave3d::ViewOptions& view,float raw,float measured){
    if(line.length<=0)return {};
    const double scale=std::max(view.automatic?std::max(double(measured),double(view.held_scale)):double(view.range),double(1e-10f));
    const double value=double(raw)/scale*view.gain*view.volume_gain,magnitude=std::abs(value);
    const double cutoff=view.volume_threshold<0?view.threshold:view.volume_threshold;
    const double visible=std::clamp((magnitude-view.threshold)/(1-view.threshold),0.0,1.0);
    const double optical=view.size_consistent_opacity?std::max(1.0,double(std::max({grid.nx,grid.ny,grid.nz}))/96):1;
    const double wave=view.composition==2||magnitude<=cutoff?0:std::pow(std::pow(visible,view.gamma),view.volume_sharpness)*view.volume_opacity*view.opacity*28*optical;
    const double material=view.material_enabled&&view.composition!=1?double(view.model_opacity)*3:0,density=wave+material;
    if(density<=0)return {};
    const auto color=palette(view,value);std::array<double,4> result{};
    for(std::size_t channel=0;channel<3;++channel)result[channel]=(color[channel]*wave+.485*view.material_brightness*material)/density;
    result[3]=-std::expm1(-density*line.length);return result;
}
inline std::array<double,4> gradient(const Segment& line,const wave3d::ViewOptions& view,int axis){
    if(line.length<=0)return {};
    const double density=double(view.model_opacity)*3,alpha=-std::expm1(-density*line.length);
    if(density<=0)return {};
    // Exact exponential-weighted affine line integral. This does not reproduce
    // the shader's midpoint grid or its 192..1024 adaptive integration loop.
    const double mean_distance=1/density-line.length/std::expm1(density*line.length);
    const auto first=line.physical(0),last=line.physical(line.length);
    const double q=first[axis]+(last[axis]-first[axis])*mean_distance/line.length;
    const double gray=(.12+.73*q)*view.material_brightness;return {gray,gray,gray,alpha};
}
inline void pixel(Checks& checks,const std::vector<unsigned char>& image,int width,int x,int y,const std::array<double,4>& expected,const char* label){
    const auto index=std::size_t(y*width+x)*4;++checks.pixels;
    // Two RGBA8 code values include quantization and float ray/integration
    // roundoff. RGB of a fully transparent pixel has no displayed meaning.
    for(std::size_t channel=0;channel<4;++channel){if(channel<3&&expected[3]<=2.0/255)continue;
        const int wanted=int(std::lround(std::clamp(expected[channel],0.0,1.0)*255));const int actual=int(image[index+channel]);
        if(std::abs(actual-wanted)>2){char message[256];std::snprintf(message,sizeof(message),"Perspective %s pixel=(%d,%d) channel=%zu actual=%d expected=%d: independent ray/integral differs by more than 2/255",label,x,y,channel,actual,wanted);checks.require(false,message);}
        checks.require(true,"Perspective pixel oracle failed");}
    if(expected[3]>.02)++checks.hits;else if(expected[3]==0)++checks.misses;
}
template<class Oracle>void image(Checks& checks,const Fixture& fixture,const wave3d::Grid3D& grid,const wave3d::ViewOptions& view,Oracle oracle,const char* label){
    const auto data=pixels(fixture.target);const auto previous_hits=checks.hits,previous_misses=checks.misses;
    const int width=fixture.target.output_width(),height=fixture.target.output_height();
    for(int y=0;y<height;++y)for(int x=0;x<width;++x)pixel(checks,data,width,x,y,oracle(segment(grid,view,width,height,x,y)),label);
    checks.require(checks.hits>previous_hits+2&&checks.misses>previous_misses,"Perspective fixture did not include both interior and missed rays");
}
inline void dimensions(Checks& checks,const Target& target,int width,int height){
    S::Restore restore;GLint actual_width=0,actual_height=0;glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,target.output());
    glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_WIDTH,&actual_width);glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_HEIGHT,&actual_height);
    checks.require(target.output_width()==width&&target.output_height()==height&&actual_width==width&&actual_height==height,"Dynamic volume dimensions disagree with real level-zero texture storage");
}
inline void resize_cases(Checks& checks,Fixture& fixture,const wave3d::ViewOptions& view){
    auto& target=fixture.target;const auto texture=target.output(),buffer=target.pbo().id();const auto layout=target.layout();const auto pbo_bytes=target.pbo().bytes();
    const auto data=payload(target);const auto fixed=target.bytes()-std::size_t(target.output_width())*std::size_t(target.output_height())*4;
    const auto baseline=Target::all_bytes()-target.bytes();
    for(const auto size:{std::array<int,2>{31,19},std::array<int,2>{19,31},std::array<int,2>{2,2},std::array<int,2>{45,31}}){
        target.resize_output(size[0],size[1]);checks.require(!target.output_valid(),"Resized volume output was presented as already rendered");dimensions(checks,target,size[0],size[1]);
        checks.require(target.output()==texture&&target.pbo().id()==buffer&&target.pbo().bytes()==pbo_bytes&&same_layout(target.layout(),layout),"Resizing recreated a registered scalar/PBO/output identity");
        checks.require(target.bytes()==fixed+std::size_t(size[0])*std::size_t(size[1])*4&&Target::all_bytes()==baseline+target.bytes(),"Volume resize RGBA byte delta is wrong");
        checks.require(payload(target)==data,"Volume output resize changed immutable scalar/material bytes");
        target.draw(view,0,fixture.grid);checks.require(target.output_valid(),"A resized output did not become valid after drawing");
        const auto rendered=pixels(target);target.resize_output(size[0],size[1]);
        checks.require(target.output_valid()&&pixels(target)==rendered,"An unchanged output size invalidated or erased its existing frame");
    }
    const auto rendered=pixels(target);const auto bytes=target.bytes();
    for(const auto invalid:{std::array<int,2>{0,13},std::array<int,2>{17,1},std::array<int,2>{-1,13},std::array<int,2>{G::scalar_volume_max_output+1,13}}){
        checks.rejects([&]{target.resize_output(invalid[0],invalid[1]);},"Invalid dynamic volume dimensions were accepted");
        checks.require(target.output()==texture&&target.pbo().id()==buffer&&target.bytes()==bytes&&target.output_valid(),"Invalid resize changed a valid existing output");
        dimensions(checks,target,45,31);target.draw(view,0,fixture.grid);checks.require(pixels(target)==rendered,"Drawing did not recover unchanged pixels after invalid resize");
    }
    // Fill the actual shared display quota with uninitialized GL-only cache
    // objects. No CPU volume or CUDA session is created for this budget check.
    {
        Target large;large.allocate(true,{201,201,201},17,13);std::vector<std::unique_ptr<Target>> fillers;
        const auto growth=std::size_t(G::scalar_volume_max_output)*G::scalar_volume_max_output*4-45u*31u*4;
        while(Target::all_bytes()+growth<=G::scalar_display_budget){auto filler=std::make_unique<Target>();filler->allocate(false,{2,2,2},512,512);fillers.push_back(std::move(filler));
            checks.require(fillers.size()<24,"Shared-quota fixture failed to reach its bounded allocation limit");}
        const auto before=Target::all_bytes();checks.rejects([&]{target.resize_output(G::scalar_volume_max_output,G::scalar_volume_max_output);},"Shared-budget-exceeding output resize was accepted");
        checks.require(Target::all_bytes()==before&&target.bytes()==bytes&&target.output()==texture&&target.pbo().id()==buffer&&payload(target)==data,"Budget rejection changed live output/scalar storage or its accounting");
        dimensions(checks,target,45,31);target.draw(view,0,fixture.grid);checks.require(target.output_valid()&&pixels(target)==rendered,"Existing volume did not redraw after a shared-budget resize refusal");
    }
    checks.require(Target::all_bytes()==baseline+target.bytes(),"Temporary resize quota fixtures leaked display resources");
}
} // namespace workbench::volume_perspective_validation_detail

namespace workbench {
inline void validate_volume_perspective(){
    namespace P=volume_perspective_validation_detail;using Target=P::Target;
    wave3d::graphics::require_gl_context();P::Checks checks;const auto baseline=Target::all_bytes();P::S::Restore restore_caller;
    checks.require(baseline==0,"Perspective validation requires its independent empty display-cache baseline");
    {
        P::Fixture fixture({9,7,11},45,31);auto view=P::options();
        for(const float value:{-.4f,.4f})for(const int composition:{0,1,2}){
            fixture.upload([&](glm::dvec3){return std::array<float,2>{value,.5f};});view.composition=composition;view.material_enabled=composition!=1;
            fixture.target.draw(view,0,fixture.grid);checks.require(fixture.target.output_valid(),"Perspective draw did not publish a valid image");
            P::image(checks,fixture,fixture.grid,view,[&](const auto& ray){return P::uniform(ray,fixture.grid,view,value,0);},"uniform signed wave/material");
        }
        view=P::options();view.component=3;view.composition=1;view.material_enabled=false;view.viewport_aspect=1.83f;view.pan_x=.07f;view.pan_y=-.04f;
        fixture.upload([](glm::dvec3){return std::array<float,2>{.4f,std::numeric_limits<float>::quiet_NaN()};});fixture.target.draw(view,0,fixture.grid);
        P::image(checks,fixture,fixture.grid,view,[&](const auto& ray){return P::uniform(ray,fixture.grid,view,.4f,0);},"unipolar explicit aspect/pan");
        view=P::options();view.component=4;view.range=1000;view.composition=1;view.material_enabled=false;view.size_consistent_opacity=true;
        {
            // The cache and original domain are exactly the same legal shape.
            // A long singleton-axis fixture reaches optical scale 192/96=2
            // without allocating a large three-dimensional model.
            P::Fixture pressure({192,1,1},17,13);view.yaw=1.5707963267948966f;view.pitch=0;
            pressure.upload([](glm::dvec3){return std::array<float,2>{-400,.5f};});pressure.target.draw(view,0,pressure.grid);
            const auto ray=P::segment(pressure.grid,view,17,13,8,6);checks.require(ray.length>.9,"Pressure size-compensation fixture missed its central physical box");
            P::pixel(checks,P::pixels(pressure.target),17,8,6,P::uniform(ray,pressure.grid,view,-400,0),"Pa and exact optical scale 2");
        }
        view=P::options();view.automatic=true;view.held_scale=.5f;view.composition=1;view.material_enabled=false;
        fixture.upload([](glm::dvec3){return std::array<float,2>{.2f,.5f};});fixture.target.draw(view,.25f,fixture.grid);
        P::image(checks,fixture,fixture.grid,view,[&](const auto& ray){return P::uniform(ray,fixture.grid,view,.2f,.25f);},"held common scale");
        view=P::options();view.composition=2;fixture.upload([](glm::dvec3){return std::array<float,2>{std::numeric_limits<float>::quiet_NaN(),.5f};});fixture.target.draw(view,0,fixture.grid);
        const auto model_only=P::pixels(fixture.target);view.gain=20;view.gamma=.35f;view.opacity=0;view.volume_sharpness=3;
        fixture.target.draw(view,0,fixture.grid);checks.require(P::pixels(fixture.target)==model_only,"Perspective material-only mode consumed NaN wave data or wave transfer controls");
        view=P::options();view.composition=2;fixture.upload([](glm::dvec3){return std::array<float,2>{0,.5f};});fixture.target.draw(view,0,fixture.grid);
        P::resize_cases(checks,fixture,view);
        {
            P::S::Restore restore_fixture;P::S::Sentinels sentinels;sentinels.create();const P::S::State sentinel;
            {Target::FrameScope batch;fixture.target.resize_output(31,19);{Target::FrameScope nested;fixture.target.draw(view,0,fixture.grid);}}
            checks.require(P::S::State()==sentinel,"Perspective resize/batch leaked caller GL state");
            bool caught=false;try{Target::FrameScope batch;fixture.target.resize_output(19,31);fixture.target.draw(view,0,fixture.grid);throw P::S::ExpectedFailure{};}
            catch(const P::S::ExpectedFailure&){caught=true;}
            checks.require(caught&&P::S::State()==sentinel,"Perspective resize exception leaked the active GL frame scope");
            for(int invalid=0;invalid<6;++invalid){auto bad=view;
                switch(invalid){case 0:bad.camera_distance=.5f;break;case 1:bad.camera_distance=std::numeric_limits<float>::quiet_NaN();break;
                case 2:bad.viewport_aspect=-1;break;case 3:bad.volume_sampling=.49f;break;case 4:bad.volume_sampling=2.01f;break;default:bad.volume_sharpness=3.01f;break;}
                checks.rejects([&]{fixture.target.draw(bad,0,fixture.grid);},"Invalid perspective transfer/camera input was accepted");
                checks.require(P::S::State()==sentinel,"Rejected perspective input changed caller GL state");
            }
            fixture.target.draw(view,0,fixture.grid);checks.require(fixture.target.output_valid(),"A valid perspective draw did not recover after input rejection");
        }
    }
    {
        P::Fixture thin({18,3,18},45,31);auto view=P::options();view.composition=2;
        for(int axis=0;axis<3;++axis){view.yaw=axis==1?1.5707963267948966f:0.f;view.pitch=0;
            thin.upload([&](glm::dvec3 q){return std::array<float,2>{0,float(q[axis])};});
            for(const auto size:{std::array<int,2>{45,31},std::array<int,2>{31,45}}){thin.target.resize_output(size[0],size[1]);thin.target.draw(view,0,thin.grid);
                P::image(checks,thin,thin.grid,view,[&](const auto& ray){return P::gradient(ray,view,axis);},"XYZ affine thin-box integral/UV/depth");}
        }
    }
    {
        P::Fixture line({600,1,1},17,13);auto view=P::options();view.composition=2;view.yaw=1.5707963267948966f;view.pitch=0;
        line.upload([](glm::dvec3 q){return std::array<float,2>{0,float(q.x)};});
        for(const float sampling:{.5f,1.25f,2.f}){view.volume_sampling=sampling;line.target.draw(view,0,line.grid);
            const auto ray=P::segment(line.grid,view,17,13,8,6);checks.require(ray.length>.9,"Adaptive long-axis fixture missed its central physical box");
            P::pixel(checks,P::pixels(line.target),17,8,6,P::gradient(ray,view,0),"adaptive 300..1024 samples, singleton axes");}
    }
    checks.require(Target::all_bytes()==baseline,"Perspective validation leaked explicit display resources");
    checks.require(P::S::State()==restore_caller.saved,"Perspective validation did not restore its complete caller GL state");
    P::S::check_gl("Perspective volume validation left an OpenGL error");
    std::printf("Perspective volume passed: %zu checks / %zu pixels; exact signed/held/Pa Beer-Lambert and XYZ affine integrals (RGBA8 tolerance 2/255), thin aspect/depth/UV, adaptive long axis, same-ID output resize and PBO preservation, invalid/shared-budget recovery, GL state and resource cleanup\n",checks.count,checks.pixels);
}
} // namespace workbench
#endif
