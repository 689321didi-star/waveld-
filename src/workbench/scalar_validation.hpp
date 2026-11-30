#pragma once
#ifdef WAVE3D_ENABLE_CUDA
#include "view.hpp"
#include <cuda_runtime_api.h>
#include <cstring>
#include <cstdio>

namespace workbench {
inline void validate_scalar_views(){
    const auto require=[](bool condition,const char* message){if(!condition)throw std::runtime_error(message);};
    const auto rejects=[&](auto action){bool rejected=false;try{action();}catch(const std::exception&){rejected=true;}require(rejected,"Invalid scalar display request was accepted");};
    const auto read_pixels=[](GLuint texture){std::vector<unsigned char> pixels(View::size*View::size*4);GLint saved=0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D,&saved);glBindTexture(GL_TEXTURE_2D,texture);glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        glBindTexture(GL_TEXTURE_2D,GLuint(saved));return pixels;};
    const auto pair_at=[](const wave3d::graphics::ScalarTarget& target,std::size_t index){std::array<float,2> value{};GLint saved=0;
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&saved);glBindBuffer(GL_PIXEL_UNPACK_BUFFER,target.pbo().id());
        glGetBufferSubData(GL_PIXEL_UNPACK_BUFFER,GLintptr(index*8),sizeof(value),value.data());glBindBuffer(GL_PIXEL_UNPACK_BUFFER,GLuint(saved));return value;};
    const auto palette=[](const wave3d::ViewOptions& options,float value){const float q=std::clamp(options.component==3&&options.unipolar_magnitude?value:value*.5f+.5f,0.f,1.f)*4;
        const int index=std::min(int(q),3);const float weight=q-index;std::array<double,3> result{};
        for(int channel=0;channel<3;++channel)result[channel]=double(options.palette[index*3+channel])*(1-weight)+double(options.palette[(index+1)*3+channel])*weight;return result;};
    const auto check_pixel=[&](const std::vector<unsigned char>& pixels,int x,int y,const std::array<double,4>& expected){const auto at=std::size_t(y*View::size+x)*4;
        for(int channel=0;channel<4;++channel)require(std::abs(int(pixels[at+channel])-int(std::lround(std::clamp(expected[channel],0.0,1.0)*255)))<=2,"Scalar GLSL pixel differs from analytic oracle");};
    const auto baseline_bytes=wave3d::graphics::ScalarTarget::all_bytes();
    const wave3d::Grid3D grid{9,7,11,10,10,10,2,{},{},{}};
    const wave3d::VolumeLayout shape{grid.nx,grid.ny,grid.nz};
    wave3d::ElasticWavefield host(grid),restored(grid);
    const auto host_fields=[](auto& field){return std::array<std::vector<float>*,9>{&field.vx_m_s,&field.vy_m_s,&field.vz_m_s,
        &field.sxx_pa,&field.syy_pa,&field.szz_pa,&field.sxy_pa,&field.sxz_pa,&field.syz_pa};};
    for(std::size_t iz=0;iz<grid.allocated_nz();++iz)for(std::size_t iy=0;iy<grid.allocated_ny();++iy)for(std::size_t ix=0;ix<grid.allocated_nx();++ix){
        const auto at=grid.linear_index(ix,iy,iz);const float x=float(ix)-float(grid.physical_origin_x()),y=float(iy)-float(grid.physical_origin_y()),z=float(iz)-float(grid.physical_origin_z());
        host.vx_m_s[at]=10+2*x+.5f*y-.25f*z;host.vy_m_s[at]=-7+.25f*x+3*y+.5f*z;host.vz_m_s[at]=4-.5f*x+.25f*y+4*z;
        host.sxx_pa[at]=host.syy_pa[at]=host.szz_pa[at]=-(300+5*x+7*y+11*z);
        host.sxy_pa[at]=x-y;host.sxz_pa[at]=y-z;host.syz_pa[at]=z-x;
    }
    wave3d::cuda::DeviceElasticWavefield device(grid);device.upload(host);
    const auto analytic=[](int component,float x,float y,float z){
        const float vx=9+2*x+.5f*y-.25f*z,vy=-8.5f+.25f*x+3*y+.5f*z,vz=2-.5f*x+.25f*y+4*z;
        return component==0?vx:component==1?vy:component==2?vz:component==3?std::sqrt(vx*vx+vy*vy+vz*vz):300+5*x+7*y+11*z;
    };
    std::vector<float> property(shape.cells());
    for(std::size_t z=0;z<shape.nz;++z)for(std::size_t y=0;y<shape.ny;++y)for(std::size_t x=0;x<shape.nx;++x)
        property[x+shape.nx*(y+shape.ny*z)]=3000+40*float(x)+50*float(y)+60*float(z);
    int slice_checks=0;
    {
        wave3d::graphics::ScalarTarget target;target.allocate(false,shape,View::size,View::size);
        require(target.bytes()==std::size_t(View::size)*View::size*20+4,"Slice scalar resource accounting");
        wave3d::CudaInterop interop(target.pbo().id(),true);interop.clear_scalar_wave(target.layout().cells());
        for(int component=0;component<5;++component)for(int axis=0;axis<3;++axis){
            constexpr float fraction=.375f;
            interop.upload_scalar_material_slice(property.data(),shape,View::size,View::size,axis,fraction);
            interop.write_scalar_slice(View::size,View::size,device.const_view(),axis,fraction,component);
            const auto first_before=pair_at(target,0);(void)interop.measure_max(device.const_view(),component);
            require(pair_at(target,0)==first_before,"Statistics overwrote scalar PBO data instead of the trailing word");
            target.upload();
            wave3d::ViewOptions options;options.component=component;options.axis=axis;options.fraction=fraction;options.composition=1;
            options.automatic=false;options.range=component==4?700.f:100.f;options.gain=.7f;options.gamma=.6f;options.opacity=.7f;options.threshold=.01f;
            options.unipolar_magnitude=true;options.density_transfer=true;options.material_palette=2;options.material_min=3000;options.material_max=5000;options.material_brightness=.65f;
            for(int composition=0;composition<3;++composition){options.composition=composition;options.material_enabled=composition!=1;target.draw(options,0,grid);const auto pixels=read_pixels(target.output());
                for(int py:{0,31,192,383})for(int px:{0,31,192,383}){
                    const float u=float(px)/(View::size-1),v=float(py)/(View::size-1);
                    const int x=int((axis==2?fraction:u)*(grid.nx-1)),y=int((axis==0?v:axis==1?fraction:u)*(grid.ny-1)),z=int((axis==0?fraction:v)*(grid.nz-1));
                    const float expected_wave=analytic(component,float(x),float(y),float(z));
                    const float expected_material=3000+40*float(x)+50*float(y)+60*float(z);
                    const auto raw=pair_at(target,std::size_t(py*View::size+px));
                    require(std::abs(raw[0]-expected_wave)<=std::max(1e-6f,std::abs(expected_wave)*1e-6f)&&raw[1]==expected_material,"Analytic scalar collocation or material channel mapping");
                    const float value=expected_wave/options.range*options.gain;
                    const double alpha=std::abs(value)<options.threshold?0:std::min(1.f,std::pow(std::abs(value),options.gamma)*1.8f)*options.opacity;
                    const auto wave=palette(options,value);const double model=(.12+.73*std::clamp((double(expected_material)-3000)/2000,0.0,1.0))*.65;
                    std::array<double,4> expected{};
                    for(int channel=0;channel<3;++channel)expected[channel]=composition==2?model:composition==1?wave[channel]:model*(1-alpha)+wave[channel]*alpha;
                    expected[3]=composition==1?alpha:1;check_pixel(pixels,px,py,expected);++slice_checks;
                }
            }
        }
        // State restoration is checked with valid, deliberately non-default state.
        GLint original_active=0,original_vao=0,original_viewport[4]{},original_sampler=0,original_unpack=0;GLboolean original_mask[4]{},original_scissor=glIsEnabled(GL_SCISSOR_TEST);
        glGetIntegerv(GL_ACTIVE_TEXTURE,&original_active);glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&original_vao);glGetIntegerv(GL_VIEWPORT,original_viewport);
        glGetIntegeri_v(GL_SAMPLER_BINDING,0,&original_sampler);glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&original_unpack);glGetBooleanv(GL_COLOR_WRITEMASK,original_mask);
        GLuint sentinel_vao=0,sentinel_sampler=0;glGenVertexArrays(1,&sentinel_vao);glGenSamplers(1,&sentinel_sampler);glBindVertexArray(sentinel_vao);glBindSampler(0,sentinel_sampler);
        glViewport(13,17,29,31);glColorMask(GL_FALSE,GL_TRUE,GL_FALSE,GL_TRUE);glEnable(GL_SCISSOR_TEST);glActiveTexture(GL_TEXTURE3);glBindBuffer(GL_PIXEL_UNPACK_BUFFER,target.pbo().id());
        wave3d::ViewOptions options;options.composition=1;target.draw(options,100,grid);
        GLint active=0,vao=0,viewport[4]{},sampler=0,unpack=0;GLboolean mask[4]{};
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active);glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);glGetIntegerv(GL_VIEWPORT,viewport);glGetIntegeri_v(GL_SAMPLER_BINDING,0,&sampler);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&unpack);glGetBooleanv(GL_COLOR_WRITEMASK,mask);
        require(active==GL_TEXTURE3&&GLuint(vao)==sentinel_vao&&GLuint(sampler)==sentinel_sampler&&GLuint(unpack)==target.pbo().id()&&
            viewport[0]==13&&viewport[1]==17&&viewport[2]==29&&viewport[3]==31&&!mask[0]&&mask[1]&&!mask[2]&&mask[3]&&glIsEnabled(GL_SCISSOR_TEST),"Scalar renderer leaked GL state");
        glBindSampler(0,GLuint(original_sampler));glBindVertexArray(GLuint(original_vao));glActiveTexture(GLenum(original_active));glBindBuffer(GL_PIXEL_UNPACK_BUFFER,GLuint(original_unpack));
        glViewport(original_viewport[0],original_viewport[1],original_viewport[2],original_viewport[3]);glColorMask(original_mask[0],original_mask[1],original_mask[2],original_mask[3]);
        if(!original_scissor)glDisable(GL_SCISSOR_TEST);glDeleteSamplers(1,&sentinel_sampler);glDeleteVertexArrays(1,&sentinel_vao);
    }
    {
        wave3d::graphics::ScalarTarget target;target.allocate(true,shape,View::size,View::size);
        wave3d::CudaInterop interop(target.pbo().id(),true);std::vector<float> packed(shape.cells()*2);
        for(std::size_t i=0;i<shape.cells();++i){packed[i*2]=.5f;packed[i*2+1]=3500;}
        const auto upload_packed=[&]{GLint saved=0;glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&saved);glBindBuffer(GL_PIXEL_UNPACK_BUFFER,target.pbo().id());
            glBufferSubData(GL_PIXEL_UNPACK_BUFFER,0,GLsizeiptr(packed.size()*sizeof(float)),packed.data());glBindBuffer(GL_PIXEL_UNPACK_BUFFER,GLuint(saved));target.upload();};
        upload_packed();
        wave3d::ViewOptions options;options.volume=true;options.composition=2;options.material_enabled=true;options.material_min=options.material_max=3500;
        options.yaw=options.pitch=0;options.zoom=1;options.material_palette=2;options.model_opacity=.1f;options.automatic=false;options.range=1;
        options.gain=1;options.threshold=0;options.volume_threshold=0;options.opacity=.8f;options.volume_opacity=.2f;options.density_transfer=true;options.unipolar_magnitude=true;
        const double length=double(grid.ny)/std::max({grid.nx,grid.ny,grid.nz});
        const std::array<std::array<double,3>,5> midpoints{{{{.26,.33,.385}},{{.48,.65,.46}},{{.485,.485,.485}},{{.86,.86,.86}},{{.88,.9,.89}}}};
        for(int style=0;style<5;++style)for(int samples:{32,96,256}){options.material_palette=style;options.ray_samples=samples;target.draw(options,0,grid);
            auto expected=std::array<double,4>{midpoints[style][0],midpoints[style][1],midpoints[style][2],1-std::exp(-.3*length)};
            check_pixel(read_pixels(target.output()),192,192,expected);}
        options.material_palette=2;options.ray_samples=96;
        for(int composition=0;composition<3;++composition){options.composition=composition;options.material_enabled=composition!=1;target.draw(options,0,grid);
            const double wave_density=composition==2?0:.5*.2*.8*28,model_density=composition==1?0:.3,density=wave_density+model_density;
            const auto wave=palette(options,.5f);std::array<double,4> expected{};
            for(int channel=0;channel<3;++channel)expected[channel]=(wave[channel]*wave_density+.485*model_density)/density;
            expected[3]=1-std::exp(-density*length);check_pixel(read_pixels(target.output()),192,192,expected);}
        options.composition=0;options.material_enabled=true;options.model_opacity=0;target.draw(options,0,grid);const auto mixed=read_pixels(target.output());
        options.composition=1;options.material_enabled=false;target.draw(options,0,grid);require(read_pixels(target.output())==mixed,"Zero material opacity and wave-only scalar raymarch differ");
        for(std::size_t i=0;i<shape.cells();++i)packed[i*2]=std::numeric_limits<float>::quiet_NaN();upload_packed();
        options.composition=2;options.material_enabled=true;options.model_opacity=.1f;target.draw(options,0,grid);const auto model_only=read_pixels(target.output());
        options.gain=20;options.gamma=.2f;options.opacity=0;options.threshold=.9f;options.volume_gain=5;options.volume_opacity=8;options.volume_threshold=.9f;
        target.draw(options,0,grid);require(read_pixels(target.output())==model_only,"Material-only scalar preview reads wave samples or transfer settings");
        check_pixel(model_only,192,192,{.485,.485,.485,1-std::exp(-.3*length)});
    }
    // Preserve the thin physical box and endpoint-aligned XYZ values with linear GL sampling.
    {
        auto owner=std::make_shared<Model>();owner->physical.grid={18,3,18,10,10,10,0,{},{},{}};
        auto& values=owner->physical.vp_m_s;values.resize(18*3*18);owner->physical.vs_m_s.assign(values.size(),1500);owner->physical.density_kg_m3.assign(values.size(),2200);
        for(int z=0;z<18;++z)for(int y=0;y<3;++y)for(int x=0;x<18;++x)values[x+18*(y+3*z)]=3000+800.f*x/17+400.f*z/17;
        View image(true,true);image.prepare_volume_material(owner,0);wave3d::ViewOptions options;options.volume=true;options.composition=2;options.material_enabled=true;
        options.material_palette=2;options.material_min=3000;options.material_max=4200;options.yaw=options.pitch=0;options.zoom=1;options.model_opacity=.1f;
        image.update_material_volume(owner,options);const auto pixels=read_pixels(image.wave_texture());
        for(const auto point:{std::array<int,2>{140,160},std::array<int,2>{244,224}}){const double x=.5+2*(double(point[0])/(View::size-1)-.5),z=.5+2*(double(point[1])/(View::size-1)-.5);
            const double gray=.12+.73*(2*x+z)/3;check_pixel(pixels,point[0],point[1],{gray,gray,gray,1-std::exp(-.3/6)});}
        require(image.volume_material_layout().nx==18&&image.volume_material_layout().ny==3&&image.volume_material_layout().nz==18,"Native thin scalar layout changed");
        require(image.volume_material_bytes()==18*3*18*8,"Scalar selected-property byte accounting");
    }
    {
        wave3d::graphics::ScalarTarget target;const wave3d::VolumeLayout native{4,1,1};target.allocate(true,native,View::size,View::size);
        wave3d::CudaInterop interop(target.pbo().id(),true);const std::uint32_t patterns[]{0x80000000u,0x3f800001u,0x00000001u,0x7f7fffffu};float values[4]{};
        std::memcpy(values,patterns,sizeof(values));interop.upload_scalar_material_volume(values,native,native);interop.clear_scalar_wave(4);
        for(std::size_t i=0;i<4;++i){const auto pair=pair_at(target,i);require(std::memcmp(&pair[1],&values[i],sizeof(float))==0,"Native scalar material upload changed float bits");}
        rejects([&]{interop.upload_scalar_material_volume(nullptr,native,native);});interop.upload_scalar_material_volume(values,native,native);
        for(std::size_t i=0;i<4;++i){const auto pair=pair_at(target,i);require(std::memcmp(&pair[1],&values[i],sizeof(float))==0,"Scalar material upload failed to recover after rejection");}
    }
    // A real over-budget 201^3 source must use a <=109.5625 MiB pair, never two caches.
    {
        const wave3d::VolumeLayout source{201,201,201};wave3d::graphics::ScalarTarget target;target.allocate(true,source,View::size,View::size);
        const auto selected=target.layout();require(selected.nx<source.nx&&selected.nx==selected.ny&&selected.ny==selected.nz&&
            selected.cells()*16+4<=wave3d::graphics::scalar_volume_pair_budget,"Real scalar resource-pair cap or common-ratio layout");
        std::vector<float> values(source.cells());
        for(std::size_t z=0;z<source.nz;++z)for(std::size_t y=0;y<source.ny;++y)for(std::size_t x=0;x<source.nx;++x)values[x+source.nx*(y+source.ny*z)]=float(x+2*y+3*z);
        {wave3d::CudaInterop interop(target.pbo().id(),true);interop.clear_scalar_wave(selected.cells());interop.upload_scalar_material_volume(values.data(),source,selected);
            for(const auto index:{std::size_t(0),selected.cells()/2,selected.cells()-1}){const auto x=index%selected.nx,y=(index/selected.nx)%selected.ny,z=index/(selected.nx*selected.ny);
                const float expected=float(200*double(x)/double(selected.nx-1)+400*double(y)/double(selected.ny-1)+600*double(z)/double(selected.nz-1));
                const auto raw=pair_at(target,index);require(raw[0]==0&&std::abs(raw[1]-expected)<=std::max(1e-5f,expected*2e-7f),"Bounded scalar upload lost linear values/endpoints");}}
        wave3d::graphics::ScalarTarget second;rejects([&]{second.allocate(true,source,View::size,View::size);});require(second.bytes()==0,"Rejected scalar allocation retained partial resources");
        second.allocate(false,{4,4,4},View::size,View::size);require(second.bytes()>0,"Scalar allocation did not recover after budget rejection");
    }
    require(wave3d::graphics::ScalarTarget::all_bytes()==baseline_bytes,"Scalar allocation/release leaked explicit display resources");
    {
        Controller controller;controller.draft.nx=24;controller.draft.ny=20;controller.draft.nz=24;controller.draft.pml=6;controller.draft.steps=16;
        controller.draft.source[0]=115;controller.draft.source[1]=95;controller.draft.source[2]=90;controller.draft.rx=4;controller.draft.receiver_origin[1]=95;controller.initialize();
        for(int i=0;i<8;++i)controller.tick(true);
        wave3d::ElasticWavefield before(controller.solver()->grid()),after(controller.solver()->grid());controller.solver()->download_wavefield(before);
        std::array<std::vector<float>,3> records;for(int component=0;component<3;++component)records[component]=record_values(controller.record,component);
        const auto samples=controller.record.samples;const auto interval=controller.record.dt,first=record_first_time(controller.record);
        View image(true,true);MaterialDisplayOptions material;image.material(controller.active_model,1,.5f,material);
        wave3d::ViewOptions options;options.composition=0;options.material_enabled=true;options.material_min=image.material_min;options.material_max=image.material_max;
        options.reference_max=image.measure_max(controller,3);options.common_velocity_scale=true;image.update(controller,options);const auto extractions=image.scalar_extractions();
        const auto draws=image.scalar_draws();image.update(controller,options);require(image.scalar_draws()==draws,"Unchanged paused scalar frame was redrawn");
        options.gamma=.7f;options.gain=2;options.palette[0]=.5f;image.update(controller,options);
        require(image.scalar_extractions()==extractions&&image.scalar_draws()==draws+1,"Appearance-only change did not reuse scalar data/redraw GLSL");
        material.component=1;image.material(controller.active_model,1,.5f,material);image.update(controller,options);
        require(image.scalar_extractions()==extractions,"Material-only change re-extracted unchanged solver samples");
        controller.solver()->download_wavefield(after);const auto before_fields=host_fields(before),after_fields=host_fields(after);
        for(int component=0;component<9;++component)require(before_fields[component]->size()==after_fields[component]->size()&&
            std::memcmp(before_fields[component]->data(),after_fields[component]->data(),before_fields[component]->size()*sizeof(float))==0,"GLSL display modified a solver field");
        require(controller.record.samples==samples&&controller.record.dt==interval&&record_first_time(controller.record)==first,"GLSL display modified raw record clocks");
        for(int component=0;component<3;++component){const auto& current=record_values(controller.record,component);
            require(current.size()==records[component].size()&&std::memcmp(current.data(),records[component].data(),current.size()*sizeof(float))==0,"GLSL display modified raw receiver samples");}
        controller.tick(true);options.reference_max=image.measure_max(controller,3);image.update(controller,options);
        require(image.scalar_extractions()==extractions+1,"A new solver step reused stale scalar samples");
    }
    device.download(restored);const auto original=host_fields(host),current=host_fields(restored);
    for(int component=0;component<9;++component)require(std::memcmp(original[component]->data(),current[component]->data(),original[component]->size()*sizeof(float))==0,"Scalar extraction changed analytic source fields");
    require(wave3d::graphics::ScalarTarget::all_bytes()==baseline_bytes,"Scalar validation retained display resources");
    require(glGetError()==GL_NO_ERROR,"Scalar validation ended with an OpenGL error");
    std::printf("Scalar GLSL validation passed: %d analytic slice checks; constant/linear volume integrals, material-only NaN isolation, GL state, 109.5625/128 MiB limits, cache lifecycle; nine fields and raw records unchanged\n",slice_checks);
}
} // namespace workbench
#endif
