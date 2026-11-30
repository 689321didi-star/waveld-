#pragma once
#ifdef WAVE3D_ENABLE_CUDA
#include "view.hpp"
#include "volume_validation.hpp"
#include <cstring>
#include <cstdio>

namespace workbench {
// An independent CPU color/collocation oracle for the shared-resource display.
inline void validate_views(){
    const auto require=[](bool ok,const char* message){if(!ok)throw std::runtime_error(message);};
    const auto rejects=[&](auto action){bool rejected=false;try{action();}catch(const std::exception&){rejected=true;}require(rejected,"Invalid display parameter was accepted");};
    const auto read_texture=[](GLuint texture){std::vector<unsigned char> result(View::size*View::size*4);
        glBindTexture(GL_TEXTURE_2D,texture);glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,result.data());return result;};
    const auto alpha_sum=[](const std::vector<unsigned char>& pixels){std::uint64_t result=0;for(std::size_t i=3;i<pixels.size();i+=4)result+=pixels[i];return result;};
    Controller c;c.draft.nx=32;c.draft.ny=24;c.draft.nz=32;c.draft.pml=6;c.draft.steps=259;c.draft.batch=64;c.draft.automatic_dt=false;
    c.draft.source[0]=155;c.draft.source[1]=115;c.draft.source[2]=90;c.draft.rx=8;c.draft.receiver_origin[1]=115;
    c.initialize();c.running=true;while(c.running)c.tick();
    const auto raw_before=c.record.values;const auto raw_samples=c.record.samples;const auto raw_dt=c.record.dt;const auto raw_first=record_first_time(c.record);
    wave3d::ElasticWavefield before(c.solver()->grid()),after(c.solver()->grid());c.solver()->download_wavefield(before);
    const auto fields=[](const wave3d::ElasticWavefield& h){return std::array<const std::vector<float>*,9>{&h.vx_m_s,&h.vy_m_s,&h.vz_m_s,&h.sxx_pa,&h.syy_pa,&h.szz_pa,&h.sxy_pa,&h.sxz_pa,&h.syz_pa};};
    const auto f=fields(before);const auto& g=before.grid;
    const auto sample=[&](int component,int x,int y,int z){const auto i=g.linear_index(x+g.physical_origin_x(),y+g.physical_origin_y(),z+g.physical_origin_z());
        if(component==4)return float(-(double((*f[3])[i])+(*f[4])[i]+(*f[5])[i])/3);
        const float a=float(.5*(double((*f[0])[i])+(*f[0])[i-1])),b=float(.5*(double((*f[1])[i])+(*f[1])[i-g.allocated_nx()])),d=float(.5*(double((*f[2])[i])+(*f[2])[i-g.allocated_nx()*g.allocated_ny()]));
        return component==0?a:component==1?b:component==2?d:std::sqrt(a*a+b*b+d*d);};
    View image(true);std::vector<unsigned char> pixels(View::size*View::size*4);int checked=0;std::array<float,5> cpu_maxima{};
    for(int component=0;component<5;++component){float maximum=0;
        for(int z=0;z<int(g.nz);++z)for(int y=0;y<int(g.ny);++y)for(int x=0;x<int(g.nx);++x)maximum=std::max(maximum,std::abs(sample(component,x,y,z)));
        cpu_maxima[component]=maximum;
        for(int axis=0;axis<3;++axis)for(float fraction:{0.f,.5f,1.f}){wave3d::ViewOptions o;o.component=component;o.axis=axis;o.fraction=fraction;o.gain=1.3f;
            image.update(c,o);if(std::abs(image.maximum-maximum)>std::max(maximum*1e-5f,1e-20f))throw std::runtime_error("GPU display maximum differs from CPU oracle");
            glBindTexture(GL_TEXTURE_2D,image.wave_texture());glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
            for(int py:{0,11,192,383})for(int px:{0,11,192,383}){const float u=float(px)/(View::size-1),v=float(py)/(View::size-1);
                const int x=int((axis==2?fraction:u)*(g.nx-1)),y=int((axis==0?v:axis==1?fraction:u)*(g.ny-1)),z=int((axis==0?fraction:v)*(g.nz-1));
                const float value=sample(component,x,y,z)/std::max(maximum,1e-10f)*o.gain,t=std::clamp(value*.5f+.5f,0.f,1.f)*4;const int k=std::min(int(t),3);const float a=t-k;
                for(int channel=0;channel<4;++channel){const float expected=channel==3?(std::abs(value)<o.threshold?0:std::min(1.f,std::abs(value)*1.8f)*o.opacity):o.palette[k*3+channel]*(1-a)+o.palette[(k+1)*3+channel]*a;
                    if(std::abs(int(pixels[(py*View::size+px)*4+channel])-int(expected*255))>2)throw std::runtime_error("CUDA/GL slice color differs from CPU oracle");++checked;}
            }
        }
        wave3d::ViewOptions o;o.component=component;o.volume=true;image.update(c,o);glBindTexture(GL_TEXTURE_2D,image.wave_texture());glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
        bool visible=false;for(std::size_t i=3;i<pixels.size();i+=4)visible|=pixels[i]>0;if(!visible)throw std::runtime_error("Volume renderer produced no visible wavefield");
    }

    // The statistics API and the shared speed reference are checked against the independent CPU field scan.
    for(int component:{3,4})require(std::abs(image.measure_max(c,component)-cpu_maxima[component])<=std::max(cpu_maxima[component]*1e-5f,1e-20f),
        "Shared speed/pressure maximum differs from CPU oracle");
    for(int component=0;component<3;++component){wave3d::ViewOptions options;options.component=component;options.common_velocity_scale=true;
        image.update(c,options);const auto measured=read_texture(image.wave_texture());
        require(std::abs(image.maximum-cpu_maxima[3])<=std::max(cpu_maxima[3]*1e-5f,1e-20f),"Velocity component did not use shared speed scale");
        options.reference_max=image.maximum;image.update(c,options);
        require(read_texture(image.wave_texture())==measured,"Reusing the measured velocity maximum changed colors");
    }
    {wave3d::ViewOptions options;options.reference_max=0;image.update(c,options);
        require(image.maximum==0,"A valid zero reference maximum was rescanned");}
    {wave3d::ViewOptions options;options.component=3;options.unipolar_magnitude=true;options.automatic=false;
        options.range=1e10f;options.reference_max=0;image.update(c,options);const auto magnitude=read_texture(image.wave_texture());
        for(int channel=0;channel<3;++channel)require(std::abs(int(magnitude[channel])-int(255*options.palette[channel]))<=1,
            "Unipolar velocity-magnitude slice mapped zero to the palette midpoint");}
    // Gamma changes only the transfer opacity; volume-specific controls must leave slice pixels alone.
    {wave3d::ViewOptions options;options.component=4;options.reference_max=cpu_maxima[4];options.gain=.6f;options.threshold=0;options.opacity=.6f;
        image.update(c,options);const auto linear=read_texture(image.wave_texture());
        options.gamma=2;image.update(c,options);const auto gamma=read_texture(image.wave_texture());
        require(alpha_sum(gamma)>0&&alpha_sum(gamma)<alpha_sum(linear),"Gamma did not change slice transfer opacity");
        for(std::size_t i=0;i<linear.size();++i)if(i%4!=3)require(linear[i]==gamma[i],"Gamma changed the slice color lookup");
        options.volume_gain=3;options.volume_opacity=.2f;options.volume_threshold=.8f;options.ray_samples=32;options.pan_x=.2f;options.pan_y=-.1f;
        image.update(c,options);require(read_texture(image.wave_texture())==gamma,"Volume controls changed slice pixels");
    }
    {wave3d::ViewOptions options;options.component=4;options.volume=true;options.reference_max=cpu_maxima[4];
        options.gain=.8f;options.opacity=.65f;options.threshold=0;options.volume_threshold=0;options.volume_gain=.75f;options.volume_opacity=.8f;
        image.update(c,options);const auto base=read_texture(image.wave_texture());const auto base_alpha=alpha_sum(base);
        require(base_alpha>0,"Volume control baseline is empty");
        auto changed=options;changed.volume_gain=.25f;image.update(c,changed);const auto lower_gain=read_texture(image.wave_texture());
        require(alpha_sum(lower_gain)>0&&alpha_sum(lower_gain)<base_alpha,"Independent volume gain did not affect rendering");
        image.update(c,options);
        changed=options;changed.volume_opacity=.2f;image.update(c,changed);const auto lower_opacity=read_texture(image.wave_texture());
        require(alpha_sum(lower_opacity)>0&&alpha_sum(lower_opacity)<base_alpha,"Independent volume opacity did not affect rendering");
        image.update(c,options);
        changed=options;changed.volume_threshold=.9f;image.update(c,changed);
        require(alpha_sum(read_texture(image.wave_texture()))==0,"Volume threshold change was ignored or stale in the cache");
        changed=options;changed.gamma=2;image.update(c,changed);const auto gamma=read_texture(image.wave_texture());
        require(alpha_sum(gamma)>0&&alpha_sum(gamma)<base_alpha,"Gamma did not change volume transfer opacity");
        for(int samples:{32,256}){changed=options;changed.ray_samples=samples;image.update(c,changed);
            require(alpha_sum(read_texture(image.wave_texture()))>0,"Supported ray sampling quality produced an empty volume");}
        image.update(c,options);
        changed=options;changed.pan_x=.15f;changed.pan_y=-.125f;image.update(c,changed);const auto panned=read_texture(image.wave_texture());
        const auto centroid=[&](const std::vector<unsigned char>& value){double x=0,y=0,total=0;
            for(int py=0;py<View::size;++py)for(int px=0;px<View::size;++px){const double a=value[(py*View::size+px)*4+3];x+=a*px;y+=a*py;total+=a;}
            require(total>0,"Panned volume disappeared");return std::array<double,2>{x/total,y/total};};
        const auto old_center=centroid(base),new_center=centroid(panned);
        require(new_center[0]>old_center[0]+20&&new_center[1]<old_center[1]-20,"Volume pan did not follow right/down image coordinates");
    }
    // Rejection runs before mapping CUDA/GL resources; a valid render afterwards checks ownership recovery.
    for(int test=0;test<14;++test){wave3d::ViewOptions options;
        switch(test){case 0:options.gamma=0;break;case 1:options.gamma=std::numeric_limits<float>::quiet_NaN();break;
        case 2:options.volume_gain=0;break;case 3:options.volume_opacity=-.1f;break;case 4:options.volume_opacity=8.1f;break;
        case 5:options.volume_threshold=1;break;case 6:options.volume_threshold=std::numeric_limits<float>::infinity();break;
        case 7:options.ray_samples=31;break;case 8:options.ray_samples=257;break;case 9:options.pan_x=std::numeric_limits<float>::quiet_NaN();break;
        case 10:options.pan_y=std::numeric_limits<float>::infinity();break;case 11:options.reference_max=std::numeric_limits<float>::quiet_NaN();break;
        case 12:options.component=5;break;default:options.palette[0]=-1;break;}
        rejects([&]{image.update(c,options);});
    }
    rejects([&]{(void)image.measure_max(c,5);});image.update(c,wave3d::ViewOptions{});

    // Known material pixels independently verify refresh on range, brightness, manual/auto and palette changes.
    MaterialDisplayOptions material;material.palette=2;const auto owner=c.active_model;
    const auto check_material=[&](const std::shared_ptr<Model>& model,float minimum,float maximum,float brightness,int palette){
        const auto texture=read_texture(image.model_texture());
        for(int py:{0,192,383}){const auto z=std::size_t(float(py)/(View::size-1)*float(g.nz-1));
            const auto y=std::size_t(.5f*float(g.ny-1));const float value=model->physical.vp_m_s[g.nx*(g.ny*z)+g.nx*y];
            const float q=maximum==minimum?.5f:std::clamp((value-minimum)/(maximum-minimum),0.f,1.f);
            std::array<float,3> expected{};
            if(palette==2)expected.fill((.12f+(.85f-.12f)*q)*brightness);
            else if(palette==3)expected.fill(q*brightness); // Wave palette 3 is exactly grayscale.
            else {expected={.97f+(.79f-.97f)*q,.96f+(.84f-.96f)*q,.93f+(.85f-.93f)*q};for(auto& channel:expected)channel*=brightness;}
            for(int channel=0;channel<3;++channel)require(std::abs(int(texture[(py*View::size)*4+channel])-int(255*expected[channel]))<=1,
                "Material texture did not follow range/brightness/palette");
            require(texture[(py*View::size)*4+3]==255,"Material texture alpha changed");
        }
        return texture;
    };
    image.material(owner,1,.5f,material);const auto auto_material=check_material(owner,3000,4200,1,2);
    require(image.material_min==3000&&image.material_max==4200,"Automatic material range metadata");
    material.brightness=.5f;image.material(owner,1,.5f,material);
    require(check_material(owner,3000,4200,.5f,2)!=auto_material,"Material brightness did not refresh the texture");
    material.brightness=1;material.automatic_range=false;material.min=0;material.max=6000;image.material(owner,1,.5f,material);
    const auto manual=check_material(owner,0,6000,1,2);require(manual!=auto_material,"Manual material range did not refresh the texture");
    material.min=2500;material.max=4500;image.material(owner,1,.5f,material);
    require(check_material(owner,2500,4500,1,2)!=manual,"Changed manual endpoints did not refresh the texture");
    material.automatic_range=true;image.material(owner,1,.5f,material);
    require(check_material(owner,3000,4200,1,2)==auto_material,"Returning to automatic material range reused stale pixels");
    material.palette=4;image.material(owner,1,.5f,material);const auto scientific=check_material(owner,3000,4200,1,4);
    require(scientific!=auto_material,"Material palette did not refresh the texture");
    material.palette=3;material.wave_palette=3;image.material(owner,1,.5f,material);
    const auto synced=check_material(owner,3000,4200,1,3);
    require(synced!=scientific,"Synced material palette did not refresh the texture");
    material.wave_palette=1;image.material(owner,1,.5f,material);const auto synced_coolwarm=read_texture(image.model_texture());
    require(synced_coolwarm!=synced,"Synced material wave-palette selection reused stale pixels");
    const float coolwarm_start[]{.23f,.3f,.75f};
    for(int channel=0;channel<3;++channel)require(std::abs(int(synced_coolwarm[channel])-int(255*coolwarm_start[channel]))<=1,"Synced material palette known pixel");
    auto uniform=std::make_shared<Model>(*owner);std::fill(uniform->physical.vp_m_s.begin(),uniform->physical.vp_m_s.end(),3500.f);
    material.palette=2;image.material(uniform,1,.5f,material);check_material(uniform,3500,3500,1,2);
    require(image.material_min==3500&&image.material_max==3500,"Uniform auto material range metadata");
    {auto invalid=material;invalid.automatic_range=false;invalid.min=invalid.max;rejects([&]{image.material(owner,1,.5f,invalid);});
        invalid=material;invalid.brightness=std::numeric_limits<float>::quiet_NaN();rejects([&]{image.material(owner,1,.5f,invalid);});}

    validate_material_volume(c);
    c.solver()->download_wavefield(after);const auto a=fields(after);
    for(int n=0;n<9;++n)if(std::memcmp(f[n]->data(),a[n]->data(),f[n]->size()*sizeof(float)))throw std::runtime_error("Display modified solver fields");
    require(c.record.samples==raw_samples&&c.record.dt==raw_dt&&record_first_time(c.record)==raw_first,"Display modified raw receiver timing");
    for(int component=0;component<3;++component)require(c.record.values[component].size()==raw_before[component].size()&&
        std::memcmp(c.record.values[component].data(),raw_before[component].data(),raw_before[component].size()*sizeof(float))==0,"Display modified raw receiver samples");
    std::printf("View validation passed: 45 slices, 5 component volumes, %d CPU/GL color checks; shared maxima, transfer/volume controls, material refresh and rejection; nine fields and raw records unchanged\n",checked);
}
}
#endif
