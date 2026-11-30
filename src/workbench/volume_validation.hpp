#pragma once
#ifdef WAVE3D_ENABLE_CUDA
#include "view.hpp"
#include <cuda_runtime_api.h>
#include <cstring>
#include <cstdio>
#include <new>

namespace workbench {
inline void validate_material_volume(const Controller& controller){
    const auto require=[](bool ok,const char* text){if(!ok)throw std::runtime_error(text);};
    const auto rejects=[&](auto action){bool rejected=false;try{action();}catch(const std::exception&){rejected=true;}require(rejected,"Invalid material-volume input was accepted");};
    const auto pixels=[](GLuint texture){std::vector<unsigned char> result(View::size*View::size*4);
        glBindTexture(GL_TEXTURE_2D,texture);glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,result.data());return result;};
    const auto model=[](std::size_t nx,std::size_t ny,std::size_t nz,float vp){auto result=std::make_shared<Model>();
        result->physical.grid={nx,ny,nz,10,10,10,0,{},{},{}};
        const auto count=nx*ny*nz;result->physical.vp_m_s.assign(count,vp);result->physical.vs_m_s.assign(count,1500);
        result->physical.density_kg_m3.assign(count,2200);return result;};
    const auto pixel_index=[](int x,int y){return std::size_t(y*View::size+x)*4;};
    const auto color_check=[&](const std::vector<unsigned char>& image,int x,int y,std::array<double,3> color){
        const auto at=pixel_index(x,y);for(int channel=0;channel<3;++channel)
            require(std::abs(int(image[at+channel])-int(255*color[channel]))<=2,"Material volume color differs from independent CPU oracle");};
    const auto alpha_check=[&](const std::vector<unsigned char>& image,double length,float opacity){
        const auto expected=int(255*(1-std::exp(-3*double(opacity)*length)));
        require(std::abs(int(image[pixel_index(192,192)+3])-expected)<=1,"Material volume alpha differs from analytic ray integral");};
    View image(true);auto uniform=model(12,12,12,3500);
    wave3d::ViewOptions options;options.volume=true;options.composition=2;options.material_enabled=true;
    options.yaw=options.pitch=0;options.zoom=1;options.model_opacity=.1f;options.material_min=options.material_max=3500;
    const auto render=[&](const std::shared_ptr<Model>& owner,int property,const wave3d::ViewOptions& settings){
        image.prepare_volume_material(owner,property);image.update_material_volume(owner,settings);return pixels(image.wave_texture());};
    auto baseline=render(uniform,0,options);
    require(image.volume_material_bytes()==12*12*12*sizeof(float)&&image.volume_material_uploads()==1,"Initial material cache allocation/upload metadata");
    alpha_check(baseline,1,options.model_opacity);require(baseline[pixel_index(192,192)+3]>0,"Grid-only uniform model preview is invisible");
    // Uniform q=.5 colors are independent, fixed V2 palette values, not calls to the implementation helper.
    const std::array<std::array<double,3>,5> midpoint{{{{.26,.33,.385}},{{.48,.65,.46}},{{.485,.485,.485}},{{.86,.86,.86}},{{.88,.9,.89}}}};
    for(int palette=0;palette<5;++palette){auto changed=options;changed.material_palette=palette;
        const auto value=render(uniform,0,changed);color_check(value,192,192,midpoint[palette]);alpha_check(value,1,options.model_opacity);}
    options.material_palette=2;baseline=render(uniform,0,options);
    for(int samples:{32,96,256}){auto changed=options;changed.ray_samples=samples;const auto value=render(uniform,0,changed);
        alpha_check(value,1,options.model_opacity);color_check(value,192,192,midpoint[2]);}
    {auto changed=options;changed.component=3;changed.unipolar_magnitude=true;changed.gain=20;changed.threshold=.8f;changed.gamma=.35f;changed.opacity=0;
        changed.volume_gain=25;changed.volume_opacity=7;changed.volume_threshold=.9f;changed.reference_max=0;
        require(render(uniform,0,changed)==baseline,"Material-only preview depends on wave amplitude/transfer controls");}
    {auto changed=options;changed.material_min=1000;changed.material_max=5000;const auto ranged=render(uniform,0,changed);
        color_check(ranged,192,192,{.57625,.57625,.57625});require(ranged!=baseline,"Material volume range was ignored");
        changed.material_brightness=.5f;const auto dimmed=render(uniform,0,changed);color_check(dimmed,192,192,{.288125,.288125,.288125});
        changed=options;changed.yaw=.35f;changed.pitch=.2f;changed.pan_x=.1f;changed.pan_y=-.1f;
        require(render(uniform,0,changed)!=baseline,"Material volume camera was ignored");}
    require(image.volume_material_uploads()==1,"Palette/range/brightness/camera changes uploaded material again");
    {auto changed=options;changed.material_min=1000;changed.material_max=5000;
        const auto vp=render(uniform,0,changed);const auto vs=render(uniform,1,changed);
        color_check(vs,192,192,{.21125,.21125,.21125});require(vp!=vs&&image.volume_material_uploads()==2,"Property switch did not replace selected material cache");
        auto other=model(12,12,12,4500);const auto next=render(other,0,changed);
        color_check(next,192,192,{.75875,.75875,.75875});require(image.volume_material_uploads()==3,"Model switch did not replace material cache");}
    image.release_volume_material();require(image.volume_material_bytes()==0,"Closing material volume retained GPU cache bytes");

    // Reconstruct two distinct Model owners at exactly the same address.
    alignas(Model) unsigned char storage[sizeof(Model)];
    const auto same_address=[&](float vp){auto* value=new(static_cast<void*>(storage)) Model(*uniform);
        std::fill(value->physical.vp_m_s.begin(),value->physical.vp_m_s.end(),vp);
        return std::shared_ptr<Model>(value,[](Model* p){p->~Model();});};
    {auto first=same_address(3500);auto settings=options;settings.material_min=1000;settings.material_max=5000;
        const auto old=render(first,0,settings);const auto uploads=image.volume_material_uploads();const auto address=first.get();first.reset();
        auto replacement=same_address(4500);require(replacement.get()==address,"Same-address model test did not reuse storage");
        const auto current=render(replacement,0,settings);
        require(current!=old&&image.volume_material_uploads()==uploads+1,"Same-address model reconstruction reused stale cache");}
    image.release_volume_material();

    // 18:3:18 has exactly the 300:50:300 aspect, without allocating that model.
    auto gradient=model(18,3,18,3500);const auto& g=gradient->physical.grid;
    for(std::size_t z=0;z<g.nz;++z)for(std::size_t y=0;y<g.ny;++y)for(std::size_t x=0;x<g.nx;++x){const auto at=x+g.nx*(y+g.ny*z);
        gradient->physical.vp_m_s[at]=float(3000+800*double(x)/double(g.nx-1)+400*double(z)/double(g.nz-1));
        gradient->physical.density_kg_m3[at]=float(2000+1000*double(y)/double(g.ny-1));}
    auto front_options=options;front_options.material_min=3000;front_options.material_max=4200;
    const auto front=render(gradient,0,front_options);alpha_check(front,1.0/6,options.model_opacity);
    for(const auto point:{std::array<int,2>{140,160},std::array<int,2>{244,224}}){
        const double x=.5+2*(double(point[0])/(View::size-1)-.5),z=.5+2*(double(point[1])/(View::size-1)-.5);
        const double q=(2*x+z)/3,color=.12+.73*q;color_check(front,point[0],point[1],{color,color,color});}
    auto side_options=options;side_options.material_min=2000;side_options.material_max=3000;side_options.yaw=1.5707963267948966f;
    const auto side=render(gradient,2,side_options);alpha_check(side,1,options.model_opacity);
    for(int px:{184,199}){const double y=.5-12*(double(px)/(View::size-1)-.5),color=.12+.73*y;
        color_check(side,px,192,{color,color,color});}
    require(front[pixel_index(150,192)+3]>0&&side[pixel_index(150,192)+3]==0,"Thin physical aspect was replaced by a cubic cache box");
    require(image.volume_material_layout().nx==18&&image.volume_material_layout().ny==3&&image.volume_material_layout().nz==18,
        "Native thin material layout changed");

    // The same material preview must be independent of whether solver pointers exist.
    auto connected=options;connected.material_palette=4;connected.material_min=3000;connected.material_max=4200;
    image.prepare_volume_material(controller.active_model,0);image.update(controller,connected);const auto with_solver=pixels(image.wave_texture());
    image.update_material_volume(controller.active_model,connected);
    require(pixels(image.wave_texture())==with_solver,"Material-only preview read solver fields or changed time semantics");
    // Removing only the model density must preserve the wave transfer exactly.
    {auto mixed=connected;mixed.composition=0;mixed.model_opacity=0;mixed.density_transfer=true;
        mixed.component=3;mixed.unipolar_magnitude=true;mixed.threshold=0;mixed.volume_threshold=0;
        mixed.gain=1.3f;mixed.gamma=.6f;mixed.opacity=.8f;mixed.volume_opacity=1.2f;
        image.update(controller,mixed);const auto without_model_density=pixels(image.wave_texture());
        bool visible=false;for(std::size_t at=3;at<without_model_density.size();at+=4)visible|=without_model_density[at]>0;
        require(visible,"Density-transfer composition regression has no visible wave");
        auto wave=mixed;wave.material_enabled=false;wave.composition=1;image.update(controller,wave);
        require(pixels(image.wave_texture())==without_model_density,"Zero model density and wave-only used different wave opacity paths");
        require(image.volume_material_bytes()==0,"Wave-only mode retained the selected-property GPU cache");}
    image.release_volume_material();require(image.volume_material_bytes()==0,"Released material preview cache retained bytes");
    {auto invalid=options;invalid.material_max=3499;rejects([&]{image.update_material_volume(uniform,invalid);});
        rejects([&]{image.prepare_volume_material(uniform,3);});}

    // Exercise the real 64 MiB cap using one 64 MiB+4 source, not a 400^3 CPU model.
    {const std::size_t count=wave3d::material_volume_budget/sizeof(float)+1;
        std::vector<float> source(count);const float step=1.f/float(count-1);
        for(std::size_t i=0;i<count;++i)source[i]=float(i)*step;
        wave3d::CudaMaterialVolume cache;cache.upload(source.data(),{count,1,1});const auto shape=cache.layout();
        require(cache.bytes()<=wave3d::material_volume_budget&&shape.nx<count&&shape.ny==1&&shape.nz==1,"Real material upload exceeded its 64 MiB cap");
        for(const auto at:{std::size_t(0),shape.nx/2,shape.nx-1}){float actual=0;
            wave3d::cuda::check(cudaMemcpy(&actual,cache.device_view().values+at,sizeof(float),cudaMemcpyDeviceToHost),"validate bounded material cache sample");
            const float expected=float(double(at)/double(shape.nx-1));
            require(std::abs(actual-expected)<=2*std::numeric_limits<float>::epsilon(),"Bounded GPU cache lost linear field/endpoints");
            if(at==0||at==shape.nx-1)require(std::memcmp(&actual,&expected,sizeof(float))==0,"Bounded GPU cache changed an exact endpoint");}
        require(source.front()==0&&source.back()==1,"GPU cache upload modified original material samples");
        cache.reset();require(cache.bytes()==0&&cache.device_view().values==nullptr,"Material cache reset retained device allocation");
        const std::uint32_t patterns[]{0x80000000u,0x3f800001u,0x00000001u,0x7f7fffffu};float native[4]{},restored[4]{};
        std::memcpy(native,patterns,sizeof(native));cache.upload(native,{4,1,1});
        wave3d::cuda::check(cudaMemcpy(restored,cache.device_view().values,sizeof(restored),cudaMemcpyDeviceToHost),"validate native material cache bits");
        require(std::memcmp(native,restored,sizeof(native))==0,"Native GPU material cache changed float bits");
        rejects([&]{cache.upload(nullptr,{4,1,1});});require(cache.bytes()==0,"Failed material upload retained stale cache");
        const float constant[]{37.125f,37.125f};cache.upload(constant,{2,1,1});float first=0,last=0;
        wave3d::cuda::check(cudaMemcpy(&first,cache.device_view().values,sizeof(float),cudaMemcpyDeviceToHost),"validate material recovery first");
        wave3d::cuda::check(cudaMemcpy(&last,cache.device_view().values+1,sizeof(float),cudaMemcpyDeviceToHost),"validate material recovery last");
        require(first==37.125f&&last==37.125f,"Material cache recovery changed constant endpoints");}
    std::printf("Material volume validation passed: solver-free rays, five palettes, XYZ mapping/aspect, immutable material-only transfer, upload lifecycle, real 64 MiB cap\n");
}
}
#endif
