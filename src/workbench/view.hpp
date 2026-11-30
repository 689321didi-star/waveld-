#pragma once
#include "controller.hpp"
#include "WavePalettes.h"
#include "material_display.hpp"
#include "graphics/gl.hpp"
#include "graphics/scalar_target.hpp"
#include "graphics/slice_layout.hpp"
#ifdef WAVE3D_ENABLE_CUDA
#include "cuda_interop.hpp"
#endif
#include <memory>

namespace workbench {
class View {
    wave3d::graphics::PixelBuffer pbo_;
    wave3d::graphics::RgbaTexture texture_,material_;
    std::unique_ptr<wave3d::graphics::ScalarTarget> scalar_;
    bool cuda_enabled_=false,scalar_dirty_=false,scalar_material_valid_=false,scalar_wave_valid_=false;
    bool scalar_material_boundaries_=false,scalar_wave_boundaries_=false;
    std::weak_ptr<Model> scalar_material_model_;
    int scalar_material_component_=0,scalar_material_axis_=-1,scalar_material_position_=-1;
    std::uint64_t scalar_generation_=0,scalar_wave_revision_=0;
    std::size_t scalar_uploads_=0,scalar_wave_step_=0,scalar_extractions_=0;
    int scalar_wave_component_=-1,scalar_wave_axis_=-1;
    float scalar_wave_fraction_=-1;
    std::array<float,56> scalar_draw_key_{};
    int volume_width_=384,volume_height_=384;
    std::uint64_t scalar_draw_generation_=0;
    bool scalar_draw_valid_=false;
    std::size_t scalar_draws_=0;
#ifdef WAVE3D_ENABLE_CUDA
    std::unique_ptr<wave3d::CudaInterop> interop_;
    std::array<float,46> cached_key_{};
    std::uint64_t cached_revision_=0;
    std::size_t cached_step_=0;
    std::unique_ptr<wave3d::CudaMaterialVolume> volume_material_;
    std::weak_ptr<Model> volume_model_;
    int volume_component_=-1;
    std::uint64_t volume_generation_=0,cached_volume_generation_=0;
    std::size_t volume_uploads_=0;
#endif
    std::weak_ptr<Model> cached_model_;
    int cached_axis_=-1,cached_position_=-1;
    std::array<float,8> cached_material_key_{};
    std::weak_ptr<Model> range_model_;
    std::array<std::array<float,2>,3> cached_ranges_{};
    std::array<bool,3> ranges_valid_{};
    std::vector<unsigned char> material_pixels_;
    void scalar_shape(bool volume,const wave3d::Grid3D& grid,bool boundaries=false,int axis=1){
        const auto source=wave3d::volume_display_domain(grid,volume&&boundaries).layout;
        const auto slice=volume?wave3d::VolumeLayout{}:wave3d::graphics::bounded_slice_layout(source,axis);
        const int width=volume?volume_width_:int(slice.nx),height=volume?volume_height_:int(slice.ny);
        if(scalar_->matches(volume,source,width,height))return;
        if(volume&&scalar_->matches(true,source,scalar_->output_width(),scalar_->output_height())){
            // A failed RGBA resize must not turn a reusable volume source into
            // a full PBO/registration/material rebuild on the next frame.
            set_volume_output(width,height);return;
        }
#ifdef WAVE3D_ENABLE_CUDA
        interop_.reset();
#endif
        scalar_->reset();scalar_dirty_=scalar_material_valid_=scalar_wave_valid_=scalar_draw_valid_=false;scalar_material_model_.reset();
#ifdef WAVE3D_ENABLE_CUDA
        constexpr std::size_t reserve=512ull*1024*1024;
        if(cuda_enabled_){std::size_t available=0,total=0;
            wave3d::cuda::check(cudaMemGetInfo(&available,&total),"scalar display memory budget");
            const auto requested=wave3d::graphics::ScalarTarget::required_bytes(volume,source,width,height);
            if(available<reserve||requested>available-reserve)throw std::runtime_error("Scalar display would consume the 512 MiB CUDA reserve");}
#endif
        try{
            scalar_->allocate(volume,source,width,height);
#ifdef WAVE3D_ENABLE_CUDA
            if(cuda_enabled_){
                interop_=std::make_unique<wave3d::CudaInterop>(scalar_->pbo().id(),true);
                interop_->clear_scalar_wave(scalar_->layout().cells());
                // Logical resource bytes exclude driver pages and allocation
                // padding. Check the actual reserve after the shared resource
                // is registered and touched, before publishing valid caches.
                std::size_t available=0,total=0;
                wave3d::cuda::check(cudaMemGetInfo(&available,&total),"scalar display actual memory budget");
                if(available<reserve)throw std::runtime_error("Scalar display allocation leaves less than the 512 MiB CUDA reserve; display resources released");
            }
#endif
        }catch(...){
#ifdef WAVE3D_ENABLE_CUDA
            interop_.reset();
#endif
            scalar_->reset();scalar_dirty_=scalar_material_valid_=scalar_wave_valid_=scalar_draw_valid_=false;scalar_material_model_.reset();
            throw;
        }
        scalar_dirty_=true;++scalar_generation_;
    }
    void scalar_material(const std::shared_ptr<Model>& owner,int component,bool volume,int axis,float fraction,bool boundaries=false,const wave3d::Grid3D* display_grid=nullptr){
        if(!owner||component<0||component>2||axis<0||axis>2||!std::isfinite(fraction)||fraction<0||fraction>1)
            throw std::invalid_argument("Scalar material needs a model and valid component/slice");
        const auto& grid=display_grid?*display_grid:owner->physical.grid;scalar_shape(volume,grid,boundaries,axis);
        const int position=int(fraction*(axis==0?grid.nz-1:axis==1?grid.ny-1:grid.nx-1));
        if(scalar_material_valid_&&scalar_material_model_.lock()==owner&&scalar_material_component_==component&&scalar_material_boundaries_==boundaries&&
           (volume||(scalar_material_axis_==axis&&scalar_material_position_==position)))return;
        const auto& values=component==0?owner->physical.vp_m_s:component==1?owner->physical.vs_m_s:owner->physical.density_kg_m3;
        const wave3d::VolumeLayout source{grid.nx,grid.ny,grid.nz};
        if(values.size()!=source.cells())throw std::invalid_argument("Scalar material dimensions and data do not match");
        scalar_material_valid_=false;scalar_material_model_.reset();
#ifdef WAVE3D_ENABLE_CUDA
        if(interop_){if(volume)interop_->upload_scalar_material_volume(values.data(),source,scalar_->layout(),boundaries?&grid:nullptr);
            else interop_->upload_scalar_material_slice(values.data(),source,scalar_->output_width(),scalar_->output_height(),axis,fraction);}
        else
#endif
            scalar_->upload_material_host(values.data(),source,axis,fraction,volume&&boundaries?&grid:nullptr);
        scalar_material_model_=owner;scalar_material_component_=component;scalar_material_axis_=axis;scalar_material_position_=position;
        // The registered CUDA path updates only G, preserving the cached wave
        // lane so a paused material edit does not re-extract the wavefield.
        scalar_material_valid_=true;scalar_material_boundaries_=boundaries;scalar_dirty_=true;++scalar_generation_;++scalar_uploads_;
    }
    void scalar_draw(const wave3d::Grid3D& grid,const wave3d::ViewOptions& options,float measured){
        if(options.material_enabled&&!scalar_material_valid_)throw std::runtime_error("Scalar material cache has not been prepared");
        if(scalar_dirty_){scalar_->upload();scalar_dirty_=false;}
        std::array<float,56> key{float(options.component),float(options.axis),options.fraction,options.gain,options.range,options.opacity,options.threshold,
            float(options.automatic),float(options.volume),options.yaw,options.pitch,options.zoom,options.held_scale};
        std::copy(std::begin(options.palette),std::end(options.palette),key.begin()+13);
        const std::array<float,9> extra{options.gamma,options.volume_gain,options.volume_opacity,options.pan_x,options.pan_y,
            float(options.ray_samples),options.reference_max,float(options.common_velocity_scale),options.volume_threshold};
        std::copy(extra.begin(),extra.end(),key.begin()+28);
        const std::array<float,9> material{float(options.composition),float(options.material_palette),options.material_min,options.material_max,
            options.material_brightness,options.model_opacity,float(options.material_enabled),float(options.unipolar_magnitude),float(options.density_transfer)};
        std::copy(material.begin(),material.end(),key.begin()+37);key[46]=measured;
        const std::array<float,6> perspective{float(options.perspective),options.camera_distance,options.viewport_aspect,
            options.volume_sampling,options.volume_sharpness,float(options.size_consistent_opacity)};
        std::copy(perspective.begin(),perspective.end(),key.begin()+47);
        key[53]=float(options.show_boundaries);key[54]=options.boundary_opacity;key[55]=float(options.physical_aspect);
        if(scalar_draw_valid_&&scalar_->output_valid()&&scalar_draw_generation_==scalar_generation_&&key==scalar_draw_key_)return;
        scalar_->draw(options,measured,grid);maximum=measured;scalar_draw_valid_=true;scalar_draw_generation_=scalar_generation_;scalar_draw_key_=key;++scalar_draws_;
    }
public:
    static constexpr int size=384;
    float maximum=0;
    float material_min=0,material_max=0;
    explicit View(bool cuda,bool scalar_backend=false):cuda_enabled_(cuda){
        try{if(scalar_backend){scalar_=std::make_unique<wave3d::graphics::ScalarTarget>();return;}
            texture_.allocate(size,size);material_.allocate(size,size);
#ifdef WAVE3D_ENABLE_CUDA
            if(cuda){pbo_.allocate(size*size*4+4);
                interop_=std::make_unique<wave3d::CudaInterop>(pbo_.id());}
#else
            (void)cuda;
#endif
        }catch(...){release();throw;}
    }
    ~View(){release();}
    void release(){
#ifdef WAVE3D_ENABLE_CUDA
        interop_.reset();
        release_volume_material();
#endif
        pbo_.reset();texture_.reset();material_.reset();
        scalar_.reset();
    }
    View(const View&)=delete;View& operator=(const View&)=delete;
    bool scalar_backend()const{return bool(scalar_);}
    std::size_t scalar_extractions()const{return scalar_extractions_;}
    std::size_t scalar_draws()const{return scalar_draws_;}
    std::size_t display_bytes()const{return scalar_?scalar_->bytes():(pbo_.bytes()+(texture_.id()?size*size*4:0)+(material_.id()?size*size*4:0));}
    GLuint wave_texture()const{return scalar_?(scalar_->output_valid()?scalar_->output():0):texture_.id();}GLuint model_texture()const{return scalar_?(scalar_->output_valid()?scalar_->output():0):material_.id();}
    int volume_output_width()const noexcept{return scalar_&&scalar_->volume()?scalar_->output_width():volume_width_;}
    int volume_output_height()const noexcept{return scalar_&&scalar_->volume()?scalar_->output_height():volume_height_;}
    bool set_volume_output(int width,int height){
        if(width<2||height<2||width>1536||height>1536)throw std::invalid_argument("Invalid volume output dimensions");
        if(width==volume_width_&&height==volume_height_&&(!scalar_||!scalar_->volume()||
           (scalar_->output_width()==width&&scalar_->output_height()==height)))return false;
        scalar_draw_valid_=false;
        if(scalar_&&scalar_->volume()){
#ifdef WAVE3D_ENABLE_CUDA
            constexpr std::size_t reserve=512ull*1024*1024;
            if(cuda_enabled_){std::size_t available=0,total=0;
                wave3d::cuda::check(cudaMemGetInfo(&available,&total),"volume output memory preflight");
                const auto old_pixels=std::size_t(scalar_->output_width())*scalar_->output_height();
                const auto new_pixels=std::size_t(width)*height;
                const auto extra=new_pixels>old_pixels?(new_pixels-old_pixels)*4:0;
                if(available<reserve||extra>available-reserve)throw std::runtime_error("Volume output would consume the 512 MiB CUDA reserve");}
#endif
            scalar_->resize_output(width,height);
#ifdef WAVE3D_ENABLE_CUDA
            if(cuda_enabled_){std::size_t available=0,total=0;
                wave3d::cuda::check(cudaMemGetInfo(&available,&total),"volume output actual CUDA reserve");
                if(available<reserve){scalar_->resize_output(volume_width_,volume_height_);
                    throw std::runtime_error("Volume output leaves less than the 512 MiB CUDA reserve");}}
#endif
        }
        volume_width_=width;volume_height_=height;return true;
    }
    void update_material_slice(const std::shared_ptr<Model>& owner,int axis,float fraction,const wave3d::ViewOptions& settings){
        if(!scalar_)throw std::runtime_error("Material-only GLSL slices need the scalar backend");
        scalar_material(owner,scalar_material_component_,false,axis,fraction);
        auto options=settings;options.volume=false;options.composition=2;options.material_enabled=true;
        scalar_draw(owner->physical.grid,options,0);
    }
    void render_model_volume(const std::shared_ptr<Model>& owner,int component,const wave3d::ViewOptions& settings){
        if(!scalar_)throw std::logic_error("Model volume requires the scalar renderer");
        scalar_material(owner,component,true,1,.5f,settings.show_boundaries);auto o=settings;o.volume=true;o.composition=2;o.material_enabled=true;
        scalar_draw(owner->physical.grid,o,0);
    }
#ifdef WAVE3D_ENABLE_CUDA
    void release_volume_material(){
        if(scalar_&&scalar_->volume()&&scalar_material_valid_){scalar_material_valid_=false;scalar_material_model_.reset();++scalar_generation_;}
        if(volume_material_){volume_material_.reset();++volume_generation_;}
        volume_model_.reset();volume_component_=-1;
    }
    bool volume_model_matches(const std::shared_ptr<Model>& owner)const{return scalar_?scalar_material_model_.lock()==owner:volume_model_.lock()==owner;}
    std::size_t volume_material_bytes()const{return scalar_?(scalar_material_valid_?scalar_->layout().cells()*8:0):(volume_material_?volume_material_->bytes():0);}
    std::size_t volume_material_uploads()const{return scalar_?scalar_uploads_:volume_uploads_;}
    wave3d::VolumeLayout volume_material_layout()const{return scalar_?scalar_->layout():(volume_material_?volume_material_->layout():wave3d::VolumeLayout{});}
    void prepare_volume_material(const std::shared_ptr<Model>& owner,int component,bool boundaries=false,const wave3d::Grid3D* display_grid=nullptr){
        if(scalar_){scalar_material(owner,component,true,1,.5f,boundaries,display_grid);return;}
        if(!interop_)throw std::runtime_error("Material volume requires CUDA/OpenGL interoperability");
        if(!owner||component<0||component>2)throw std::invalid_argument("Material volume needs a model and valid component");
        if(volume_material_&&volume_model_.lock()==owner&&volume_component_==component)return;
        const auto& g=owner->physical.grid;
        const wave3d::VolumeLayout source{g.nx,g.ny,g.nz};
        const auto& values=component==0?owner->physical.vp_m_s:component==1?owner->physical.vs_m_s:owner->physical.density_kg_m3;
        if(values.size()!=source.cells())throw std::invalid_argument("Material volume dimensions and data do not match");
        if(!volume_material_)volume_material_=std::make_unique<wave3d::CudaMaterialVolume>();
        ++volume_generation_;volume_model_.reset();volume_component_=-1;
        try{volume_material_->upload(values.data(),source);}catch(...){release_volume_material();throw;}
        volume_model_=owner;volume_component_=component;++volume_uploads_;
    }
    float measure_max(const Controller& c,int component){
        if(scalar_&&!interop_&&c.solver())scalar_shape(false,c.solver()->device_wavefield_view().grid);
        if(!interop_||!c.solver())return 0;
        return interop_->measure_max(c.solver()->device_wavefield_view(),component);
    }
    void update(const Controller& c,const wave3d::ViewOptions& options){
        if(scalar_){if(!c.solver())return;scalar_render(c.solver()->device_wavefield_view(),options,c.revision,c.steps_done);return;}
        if(!interop_||!c.solver())return;
        render(c.solver()->device_wavefield_view(),options,c.revision,c.steps_done);
    }
    // Prepare all visible targets before mapping any of them. CPU material
    // uploads retain their existing owner/component cache and budget checks.
    wave3d::ScalarExtractionRequest prepare_scalar_batch(const Controller& c,const wave3d::ViewOptions& options){
        if(!scalar_||!c.solver())throw std::logic_error("A scalar batch requires an active CUDA scalar view");
        scalar_shape(options.volume,c.solver()->device_wavefield_view().grid,options.show_boundaries,options.axis);
        if(!interop_)throw std::logic_error("Scalar batch has no registered resource");
        wave3d::ScalarExtractionRequest request;request.interop=interop_.get();request.width=scalar_->output_width();request.height=scalar_->output_height();
        request.layout=scalar_->layout();request.axis=options.axis;request.fraction=options.fraction;
        request.component=options.component;request.volume=options.volume;
        request.include_boundaries=options.volume&&options.show_boundaries;
        request.extract=options.composition!=2&&(!scalar_wave_valid_||scalar_wave_revision_!=c.revision||scalar_wave_step_!=c.steps_done||
            scalar_wave_component_!=options.component||scalar_wave_boundaries_!=(options.volume&&options.show_boundaries)||(!options.volume&&(scalar_wave_axis_!=options.axis||scalar_wave_fraction_!=options.fraction)));
        return request;
    }
    void commit_scalar_batch(const Controller& c,const wave3d::ViewOptions& options,bool extracted){
        if(!extracted)return;
        ++scalar_extractions_;++scalar_generation_;scalar_wave_valid_=true;scalar_wave_revision_=c.revision;scalar_wave_step_=c.steps_done;
        scalar_wave_component_=options.component;scalar_wave_axis_=options.axis;scalar_wave_fraction_=options.fraction;scalar_wave_boundaries_=options.volume&&options.show_boundaries;scalar_dirty_=true;
    }
    void draw_scalar_batch(const Controller& c,const wave3d::ViewOptions& options,float measured){
        if(!scalar_||!c.solver())throw std::logic_error("A scalar batch requires an active CUDA scalar view");
        scalar_draw(c.solver()->device_wavefield_view().grid,options,measured);
    }
    float probe(const Controller& c,int component,int x,int y,int z){if(!interop_||!c.solver())throw std::logic_error("No scalar source for probe");return interop_->probe_scalar_point(c.solver()->device_wavefield_view(),component,x,y,z);}
    void update_material_volume(const std::shared_ptr<Model>& owner,const wave3d::ViewOptions& options){
        if(scalar_){if(!owner||!options.volume||options.composition!=2)throw std::invalid_argument("Invalid scalar material volume preview");
            scalar_shape(true,owner->physical.grid,options.show_boundaries);scalar_draw(owner->physical.grid,options,0);return;}
        if(!interop_||!owner)throw std::runtime_error("Material preview requires an interoperable view and model");
        if(!options.volume||!options.material_enabled||options.composition!=2)throw std::invalid_argument("Material preview requires material-only volume options");
        wave3d::cuda::DeviceElasticWavefieldConstView field{};field.grid=owner->physical.grid;
        render(field,options,0,0);
    }
private:
    void scalar_render(const wave3d::cuda::DeviceElasticWavefieldConstView& field,const wave3d::ViewOptions& options,std::uint64_t revision,std::size_t step){
        scalar_shape(options.volume,field.grid,options.show_boundaries,options.axis);
        if(!interop_)throw std::runtime_error("Scalar wave rendering requires CUDA interoperability");
        const bool material_only=options.composition==2;
        if(!material_only&&(!scalar_wave_valid_||scalar_wave_revision_!=revision||scalar_wave_step_!=step||scalar_wave_component_!=options.component||scalar_wave_boundaries_!=(options.volume&&options.show_boundaries)||
            (!options.volume&&(scalar_wave_axis_!=options.axis||scalar_wave_fraction_!=options.fraction)))){
            if(options.volume)interop_->write_scalar_volume(field,scalar_->layout(),options.component,options.show_boundaries);
            else interop_->write_scalar_slice(scalar_->output_width(),scalar_->output_height(),field,options.axis,options.fraction,options.component);
            ++scalar_extractions_;++scalar_generation_;
            scalar_wave_valid_=true;scalar_wave_revision_=revision;scalar_wave_step_=step;scalar_wave_component_=options.component;
            scalar_wave_axis_=options.axis;scalar_wave_fraction_=options.fraction;scalar_wave_boundaries_=options.volume&&options.show_boundaries;scalar_dirty_=true;
        }
        const float measured=material_only?0:options.reference_max>=0?options.reference_max:
            interop_->measure_max(field,options.common_velocity_scale&&options.component<4?3:options.component);
        scalar_draw(field.grid,options,measured);
    }
    void render(const wave3d::cuda::DeviceElasticWavefieldConstView& field,const wave3d::ViewOptions& options,std::uint64_t revision,std::size_t step){
        if(options.volume&&!options.material_enabled)release_volume_material();
        std::array<float,46> key{float(options.component),float(options.axis),options.fraction,options.gain,options.range,options.opacity,options.threshold,float(options.automatic),float(options.volume),options.yaw,options.pitch,options.zoom,options.held_scale};
        std::copy(std::begin(options.palette),std::end(options.palette),key.begin()+13);
        const std::array<float,9> extra{options.gamma,options.volume_gain,options.volume_opacity,options.pan_x,options.pan_y,
            float(options.ray_samples),options.reference_max,float(options.common_velocity_scale),options.volume_threshold};
        std::copy(extra.begin(),extra.end(),key.begin()+28);
        const std::array<float,9> material{float(options.composition),float(options.material_palette),options.material_min,options.material_max,
            options.material_brightness,options.model_opacity,float(options.material_enabled),float(options.unipolar_magnitude),float(options.density_transfer)};
        std::copy(material.begin(),material.end(),key.begin()+37);
        if(revision==cached_revision_&&step==cached_step_&&key==cached_key_&&volume_generation_==cached_volume_generation_)return;
        maximum=interop_->write_view(size,size,field,options,volume_material_?volume_material_->device_view():wave3d::DeviceMaterialView{});
        texture_.upload(pbo_);
        cached_revision_=revision;cached_step_=step;cached_key_=key;cached_volume_generation_=volume_generation_;
    }
public:
#endif
    std::array<float,2> material_range(const std::shared_ptr<Model>& owner,int component){
        if(!owner||component<0||component>2)throw std::invalid_argument("Material range needs a model and valid component");
        if(range_model_.lock()!=owner){range_model_=owner;ranges_valid_.fill(false);}
        if(!ranges_valid_[component]){
            const auto& values=component==0?owner->physical.vp_m_s:component==1?owner->physical.vs_m_s:owner->physical.density_kg_m3;
            if(values.empty())throw std::invalid_argument("Material model is empty");
            float minimum=values.front(),upper=minimum;
            for(const float value:values){
                if(!std::isfinite(value))throw std::invalid_argument("Material model contains non-finite properties");
                minimum=std::min(minimum,value);upper=std::max(upper,value);
            }
            cached_ranges_[component]={minimum,upper};ranges_valid_[component]=true;
        }
        return cached_ranges_[component];
    }
    void material(const std::shared_ptr<Model>& owner,int axis,float fraction,const MaterialDisplayOptions& options){
        validate_material_options(options);
        if(!owner||axis<0||axis>2||!std::isfinite(fraction)||fraction<0||fraction>1)
            throw std::invalid_argument("Material view needs a model, valid axis and slice position");
        const auto& g=owner->physical.grid;
        const auto& values=options.component==0?owner->physical.vp_m_s:options.component==1?owner->physical.vs_m_s:owner->physical.density_kg_m3;
        const auto cells=g.nx*g.ny*g.nz;
        if(!g.nx||!g.ny||!g.nz||values.size()!=cells)throw std::invalid_argument("Material model dimensions and properties do not match");
        const auto range=options.automatic_range?material_range(owner,options.component):std::array<float,2>{options.min,options.max};
        material_min=range[0];material_max=range[1];
        if(scalar_){scalar_material(owner,options.component,false,axis,fraction);return;}
        const int pos=int(fraction*(axis==0?g.nz-1:axis==1?g.ny-1:g.nx-1));
        const std::array<float,8> key{float(options.component),float(options.palette),float(options.wave_palette),options.brightness,
            float(options.automatic_range),material_min,material_max,0};
        if(cached_model_.lock()==owner&&cached_axis_==axis&&cached_position_==pos&&cached_material_key_==key)return;
        material_pixels_.resize(size*size*4);
        for(int y=0;y<size;++y)for(int x=0;x<size;++x){const float u=float(x)/(size-1),v=float(y)/(size-1);
            const auto ix=std::size_t((axis==2?fraction:u)*(g.nx-1));const auto iy=std::size_t((axis==0?v:axis==1?fraction:u)*(g.ny-1));const auto iz=std::size_t((axis==0?fraction:v)*(g.nz-1));
            const auto t=material_normalized(values[ix+g.nx*(iy+g.ny*iz)],material_min,material_max);
            const auto color=material_color(t,options.palette,options.wave_palette,options.brightness);
            const auto i=(y*size+x)*4;for(int channel=0;channel<3;++channel)material_pixels_[i+channel]=static_cast<unsigned char>(255*color[channel]);material_pixels_[i+3]=255;
        }
        material_.upload(material_pixels_.data());
        cached_model_=owner;cached_axis_=axis;cached_position_=pos;cached_material_key_=key;
    }
    void material(const std::shared_ptr<Model>& owner,int axis,float fraction,int component){
        MaterialDisplayOptions options;options.component=component;material(owner,axis,fraction,options);
    }
};
}
