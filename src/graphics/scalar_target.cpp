#include "scalar_target.hpp"
#include "scalar_shaders.hpp"
#include "wave3d/core/coordinates.hpp"
#include <algorithm>
#include <cmath>
#include <exception>
#include <optional>
#include <limits>
#include <stdexcept>
#include <vector>

namespace wave3d::graphics {
namespace {
thread_local std::size_t live_bytes=0;
void gl_check(const char* operation){if(const auto error=glGetError();error!=GL_NO_ERROR)
    throw std::runtime_error(std::string(operation)+": OpenGL error "+std::to_string(error));}
void clear_output(GLuint framebuffer){
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER,framebuffer);
    if(glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("Resized scalar output framebuffer is incomplete; resizing can be retried");
    constexpr GLfloat clear[4]{};glClearBufferfv(GL_COLOR,0,clear);
    gl_check("Clear resized scalar output before presentation");
}
struct DrawState {
    GLint program=0,vao=0,draw_fbo=0,read_fbo=0,viewport[4]{},active=0,unpack=0;
    GLint texture2d[2]{},texture3d[2]{},sampler[2]{},alignment=0,row_length=0,image_height=0,skip_pixels=0,skip_rows=0,skip_images=0,polygon[2]{};
    GLboolean blend=0,depth=0,scissor=0,cull=0,stencil=0,srgb=0,dither=0,discard=0,color_mask[4]{};
    DrawState(){
        glGetIntegerv(GL_CURRENT_PROGRAM,&program);glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&draw_fbo);glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&read_fbo);
        glGetIntegerv(GL_VIEWPORT,viewport);glGetIntegerv(GL_ACTIVE_TEXTURE,&active);
        for(int unit=0;unit<2;++unit){glActiveTexture(GL_TEXTURE0+unit);glGetIntegerv(GL_TEXTURE_BINDING_2D,&texture2d[unit]);
            glGetIntegerv(GL_TEXTURE_BINDING_3D,&texture3d[unit]);glGetIntegeri_v(GL_SAMPLER_BINDING,GLuint(unit),&sampler[unit]);glBindSampler(GLuint(unit),0);}
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&unpack);glGetIntegerv(GL_UNPACK_ALIGNMENT,&alignment);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH,&row_length);glGetIntegerv(GL_UNPACK_IMAGE_HEIGHT,&image_height);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS,&skip_pixels);glGetIntegerv(GL_UNPACK_SKIP_ROWS,&skip_rows);glGetIntegerv(GL_UNPACK_SKIP_IMAGES,&skip_images);
        glGetIntegerv(GL_POLYGON_MODE,polygon);glGetBooleanv(GL_COLOR_WRITEMASK,color_mask);
        blend=glIsEnabled(GL_BLEND);depth=glIsEnabled(GL_DEPTH_TEST);scissor=glIsEnabled(GL_SCISSOR_TEST);cull=glIsEnabled(GL_CULL_FACE);
        stencil=glIsEnabled(GL_STENCIL_TEST);srgb=glIsEnabled(GL_FRAMEBUFFER_SRGB);dither=glIsEnabled(GL_DITHER);discard=glIsEnabled(GL_RASTERIZER_DISCARD);
        for(const auto flag:{GL_BLEND,GL_DEPTH_TEST,GL_SCISSOR_TEST,GL_CULL_FACE,GL_STENCIL_TEST,GL_FRAMEBUFFER_SRGB,GL_DITHER,GL_RASTERIZER_DISCARD})glDisable(GLenum(flag));
        glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);glPolygonMode(GL_FRONT_AND_BACK,GL_FILL);
        glPixelStorei(GL_UNPACK_ALIGNMENT,1);glPixelStorei(GL_UNPACK_ROW_LENGTH,0);glPixelStorei(GL_UNPACK_IMAGE_HEIGHT,0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS,0);glPixelStorei(GL_UNPACK_SKIP_ROWS,0);glPixelStorei(GL_UNPACK_SKIP_IMAGES,0);
    }
    void restore()const noexcept{
        glUseProgram(GLuint(program));glBindVertexArray(GLuint(vao));glBindFramebuffer(GL_DRAW_FRAMEBUFFER,GLuint(draw_fbo));glBindFramebuffer(GL_READ_FRAMEBUFFER,GLuint(read_fbo));
        glViewport(viewport[0],viewport[1],viewport[2],viewport[3]);
        for(int unit=0;unit<2;++unit){glActiveTexture(GL_TEXTURE0+unit);glBindTexture(GL_TEXTURE_2D,GLuint(texture2d[unit]));glBindTexture(GL_TEXTURE_3D,GLuint(texture3d[unit]));glBindSampler(GLuint(unit),GLuint(sampler[unit]));}
        glActiveTexture(GLenum(active));glBindBuffer(GL_PIXEL_UNPACK_BUFFER,GLuint(unpack));
        glPixelStorei(GL_UNPACK_ALIGNMENT,alignment);glPixelStorei(GL_UNPACK_ROW_LENGTH,row_length);glPixelStorei(GL_UNPACK_IMAGE_HEIGHT,image_height);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS,skip_pixels);glPixelStorei(GL_UNPACK_SKIP_ROWS,skip_rows);glPixelStorei(GL_UNPACK_SKIP_IMAGES,skip_images);
        glColorMask(color_mask[0],color_mask[1],color_mask[2],color_mask[3]);glPolygonMode(GL_FRONT_AND_BACK,GLenum(polygon[0]));
        const GLenum flags[]{GL_BLEND,GL_DEPTH_TEST,GL_SCISSOR_TEST,GL_CULL_FACE,GL_STENCIL_TEST,GL_FRAMEBUFFER_SRGB,GL_DITHER,GL_RASTERIZER_DISCARD};
        const GLboolean values[]{blend,depth,scissor,cull,stencil,srgb,dither,discard};
        for(int i=0;i<8;++i)if(values[i])glEnable(flags[i]);else glDisable(flags[i]);
    }
};
GLuint compile(GLenum type,const char* source){
    const auto shader=glCreateShader(type);if(!shader)throw std::runtime_error("Cannot create scalar display shader");
    glShaderSource(shader,1,&source,nullptr);glCompileShader(shader);GLint ok=0;glGetShaderiv(shader,GL_COMPILE_STATUS,&ok);
    if(!ok){GLint length=0;glGetShaderiv(shader,GL_INFO_LOG_LENGTH,&length);std::string log(std::size_t(std::max(length,1)),0);
        glGetShaderInfoLog(shader,GLsizei(log.size()),nullptr,log.data());glDeleteShader(shader);throw std::runtime_error("Scalar GLSL compilation: "+log);}
    return shader;
}
GLuint link(bool volume){
    GLuint vertex=0,fragment=0,program=0;
    try{vertex=compile(GL_VERTEX_SHADER,scalar_vertex_shader);fragment=compile(GL_FRAGMENT_SHADER,volume?scalar_volume_shader:scalar_slice_shader);
        program=glCreateProgram();glAttachShader(program,vertex);glAttachShader(program,fragment);glLinkProgram(program);GLint ok=0;glGetProgramiv(program,GL_LINK_STATUS,&ok);
        if(!ok){GLint length=0;glGetProgramiv(program,GL_INFO_LOG_LENGTH,&length);std::string log(std::size_t(std::max(length,1)),0);
            glGetProgramInfoLog(program,GLsizei(log.size()),nullptr,log.data());throw std::runtime_error("Scalar GLSL link: "+log);}
    }catch(...){if(program)glDeleteProgram(program);if(vertex)glDeleteShader(vertex);if(fragment)glDeleteShader(fragment);throw;}
    glDetachShader(program,vertex);glDetachShader(program,fragment);glDeleteShader(vertex);glDeleteShader(fragment);return program;
}
VolumeLayout bounded_layout(VolumeLayout source){
    constexpr auto float_budget=((scalar_volume_pair_budget-sizeof(unsigned int))/16)*sizeof(float);
    auto result=material_volume_layout(source.nx,source.ny,source.nz,float_budget);
    GLint maximum=0;glGetIntegerv(GL_MAX_3D_TEXTURE_SIZE,&maximum);
    if(maximum<2)throw std::runtime_error("OpenGL 3-D textures are unavailable");
    const auto longest=std::max({result.nx,result.ny,result.nz});
    if(longest>std::size_t(maximum)){const double ratio=double(maximum)/longest;
        const auto axis=[&](std::size_t count){return count<=2?count:std::max(std::size_t(2),std::size_t(std::floor(count*ratio)));};
        result={axis(result.nx),axis(result.ny),axis(result.nz)};}
    return result;
}
void validate(const ViewOptions& o,float maximum){
    if(o.component<0||o.component>4||o.axis<0||o.axis>2||o.composition<0||o.composition>2||o.material_palette<0||o.material_palette>4||
       !std::isfinite(o.fraction)||o.fraction<0||o.fraction>1||!std::isfinite(o.reference_max)||
       !std::isfinite(o.gain)||o.gain<=0||!std::isfinite(o.range)||o.range<=0||!std::isfinite(o.opacity)||o.opacity<0||o.opacity>1||
       !std::isfinite(o.threshold)||o.threshold<0||o.threshold>1||!std::isfinite(o.gamma)||o.gamma<=0||
       !std::isfinite(o.volume_gain)||o.volume_gain<=0||!std::isfinite(o.volume_opacity)||o.volume_opacity<0||o.volume_opacity>8||
       !std::isfinite(o.volume_threshold)||o.volume_threshold>.9f||o.ray_samples<32||o.ray_samples>256||
       !std::isfinite(o.yaw)||!std::isfinite(o.pitch)||!std::isfinite(o.zoom)||o.zoom<=0||!std::isfinite(o.pan_x)||!std::isfinite(o.pan_y)||
       !std::isfinite(o.camera_distance)||o.camera_distance<1||o.camera_distance>8||
       !std::isfinite(o.viewport_aspect)||o.viewport_aspect<0||
       !std::isfinite(o.volume_sampling)||o.volume_sampling<.5f||o.volume_sampling>2||
       !std::isfinite(o.volume_sharpness)||o.volume_sharpness<.5f||o.volume_sharpness>3||
       !std::isfinite(o.boundary_opacity)||o.boundary_opacity<0||o.boundary_opacity>.4f||
       (o.perspective&&std::abs(std::cos(o.pitch))<1e-6f)||
       !std::isfinite(o.held_scale)||o.held_scale<0||!std::isfinite(maximum)||maximum<0||
       !std::isfinite(o.material_min)||!std::isfinite(o.material_max)||o.material_max<o.material_min||
       !std::isfinite(o.material_brightness)||o.material_brightness<0||o.material_brightness>1||
       !std::isfinite(o.model_opacity)||o.model_opacity<0||o.model_opacity>1)
        throw std::invalid_argument("Invalid scalar display settings");
    for(const auto channel:o.palette)if(!std::isfinite(channel)||channel<0||channel>1)throw std::invalid_argument("Invalid scalar display palette");
}
}

struct ScalarTarget::FrameScope::State {
    static thread_local State* active;
    GLFWwindow* context=glfwGetCurrentContext();
    State* previous=active;
    DrawState saved;
    State(){active=this;}
    ~State()noexcept{
        // A caller may have switched contexts within a batch. Restore the
        // owning context's snapshot without writing it into another context.
        auto* current=glfwGetCurrentContext();
        if(current!=context)glfwMakeContextCurrent(context);
        saved.restore();active=previous;
        if(current!=context)glfwMakeContextCurrent(current);
    }
};
thread_local ScalarTarget::FrameScope::State* ScalarTarget::FrameScope::State::active=nullptr;
ScalarTarget::FrameScope::FrameScope(){
    require_gl_context();const auto* context=glfwGetCurrentContext();
    for(auto* scope=State::active;scope;scope=scope->previous)if(scope->context==context)return;
    state_=std::make_unique<State>();
}
ScalarTarget::FrameScope::~FrameScope()noexcept=default;

void ScalarTarget::cache_uniforms(){
    constexpr const char* names[]{"uScalar2D","uScalar3D","uComponent","uComposition","uMaterialPalette",
        "uMaterialEnabled","uUnipolarMagnitude","uDensityTransfer","uRaySamples","uPalette","uMaterialRange",
        "uResolution","uPan","uScalarDims","uExtent","uMaterialBrightness","uGamma","uGain","uOpacity",
        "uThreshold","uScale","uVolumeGain","uVolumeOpacity","uVolumeThreshold","uModelOpacity","uYaw","uPitch","uZoom",
        "uPerspective","uCameraDistance","uAspect","uVolumeSampling","uVolumeSharpness","uOpticalScale",
        "uShowBoundaries","uBoundaryOpacity","uPhysicalLow","uPhysicalHigh"};
    static_assert(sizeof(names)/sizeof(names[0])==U_Count,"Scalar uniform names must match their cached slots");
    for(std::size_t slot=0;slot<U_Count;++slot)uniforms_[slot]=glGetUniformLocation(program_,names[slot]);
}

bool ScalarTarget::matches(bool volume,VolumeLayout source,int width,int height)const noexcept{
    return scalar_&&volume_==volume&&source.nx==source_.nx&&source.ny==source_.ny&&source.nz==source_.nz&&width_==width&&height_==height;
}
std::size_t ScalarTarget::required_bytes(bool volume,VolumeLayout source,int width,int height){
    require_gl_context();(void)source.bytes();
    if(width<2||height<2||width>2048||height>2048)throw std::invalid_argument("Invalid scalar image dimensions");
    if(volume&&(width>scalar_volume_max_output||height>scalar_volume_max_output))
        throw std::invalid_argument("Volume output dimensions exceed the 1536-pixel limit");
    const auto shape=volume?bounded_layout(source):VolumeLayout{std::size_t(width),std::size_t(height),1};
    return shape.cells()*16+sizeof(unsigned int)+std::size_t(width)*height*4;
}
void ScalarTarget::allocate(bool volume,VolumeLayout source,int width,int height){
    require_gl_context();(void)source.bytes();
    if(width<2||height<2||width>2048||height>2048)throw std::invalid_argument("Invalid scalar image dimensions");
    if(volume&&(width>scalar_volume_max_output||height>scalar_volume_max_output))
        throw std::invalid_argument("Volume output dimensions exceed the 1536-pixel limit");
    reset();FrameScope saved;
    const auto shape=volume?bounded_layout(source):VolumeLayout{std::size_t(width),std::size_t(height),1};
    const auto requested=shape.cells()*16+sizeof(unsigned int)+std::size_t(width)*height*4;
    if(requested>scalar_display_budget||live_bytes>scalar_display_budget-requested)
        throw std::length_error("Scalar displays exceed the shared 128 MiB budget");
    if(GLEW_NVX_gpu_memory_info){GLint available_kib=0;glGetIntegerv(GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX,&available_kib);
        constexpr std::size_t reserve=512ull*1024*1024;
        if(available_kib<=0||std::size_t(available_kib)*1024<reserve+requested)
            throw std::runtime_error("Scalar display would consume the 512 MiB GPU reserve");}
    try{
        output_.allocate(width,height);pbo_.allocate(shape.cells()*8+sizeof(unsigned int));
        glActiveTexture(volume?GL_TEXTURE1:GL_TEXTURE0);glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);glGenTextures(1,&scalar_);
        const GLenum target=volume?GL_TEXTURE_3D:GL_TEXTURE_2D;glBindTexture(target,scalar_);
        glTexParameteri(target,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(target,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        glTexParameteri(target,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(target,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        if(volume){glTexParameteri(target,GL_TEXTURE_WRAP_R,GL_CLAMP_TO_EDGE);
            glTexImage3D(target,0,GL_RG32F,GLsizei(shape.nx),GLsizei(shape.ny),GLsizei(shape.nz),0,GL_RG,GL_FLOAT,nullptr);}
        else glTexImage2D(target,0,GL_RG32F,width,height,0,GL_RG,GL_FLOAT,nullptr);
        glGenFramebuffers(1,&fbo_);glBindFramebuffer(GL_FRAMEBUFFER,fbo_);glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,output_.id(),0);
        if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE)throw std::runtime_error("Scalar display framebuffer is incomplete");
        glGenVertexArrays(1,&vao_);program_=link(volume);cache_uniforms();gl_check("Allocate scalar display resources");
        if(GLEW_NVX_gpu_memory_info){GLint available_kib=0;glGetIntegerv(GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX,&available_kib);
            constexpr std::size_t reserve=512ull*1024*1024;
            if(available_kib<=0||std::size_t(available_kib)*1024<reserve)
                throw std::runtime_error("Scalar display allocation leaves less than the 512 MiB GPU reserve; display resources released");}
        source_=source;layout_=shape;width_=width;height_=height;volume_=volume;bytes_=requested;
        output_bytes_=std::size_t(width)*height*4;live_bytes+=bytes_;
    }catch(...){reset();throw;}
}
void ScalarTarget::resize_output(int width,int height){
    require_gl_context();
    if(!scalar_||!fbo_||!output_.id()||!volume_)
        throw std::logic_error("Only an allocated scalar volume output can be resized");
    if(width<2||height<2||width>scalar_volume_max_output||height>scalar_volume_max_output)
        throw std::invalid_argument("Volume output dimensions must be within 2..1536");
    if(width==width_&&height==height_&&output_.width()==width&&output_.height()==height)return;
    const auto next_output=std::size_t(width)*height*4;
    const auto fixed_bytes=bytes_-output_bytes_,requested=fixed_bytes+next_output;
    if(requested>scalar_display_budget||live_bytes<bytes_||live_bytes-bytes_>scalar_display_budget-requested)
        throw std::length_error("Resized scalar outputs exceed the shared 128 MiB budget");
    FrameScope saved;
    constexpr std::size_t reserve=512ull*1024*1024;
    if(GLEW_NVX_gpu_memory_info){
        GLint available_kib=0;glGetIntegerv(GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX,&available_kib);
        gl_check("Read GPU reserve before resizing scalar output");
        const auto growth=next_output>output_bytes_?next_output-output_bytes_:0;
        if(available_kib<=0||std::size_t(available_kib)*1024<reserve+growth)
            throw std::runtime_error("Scalar output resize would consume the 512 MiB GPU reserve");
    }
    const int previous_width=width_,previous_height=height_;
    const auto previous_output=output_bytes_;
    output_valid_=false;
    try{
        output_.resize_storage(width,height);clear_output(fbo_);
        if(GLEW_NVX_gpu_memory_info){
            GLint available_kib=0;glGetIntegerv(GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX,&available_kib);
            gl_check("Read actual GPU reserve after resizing scalar output");
            if(available_kib<=0||std::size_t(available_kib)*1024<reserve)
                throw std::runtime_error("Scalar output resize leaves less than the 512 MiB GPU reserve; resizing can be retried");
        }
        // Publish dimensions and accounting only after allocation, attachment
        // validation, initialization and the actual GPU-reserve check succeed.
        live_bytes=live_bytes-bytes_+requested;bytes_=requested;output_bytes_=next_output;width_=width;height_=height;
    }catch(...){
        const auto failure=std::current_exception();
        try{
            if(previous_width>=2&&previous_height>=2){
                output_.resize_storage(previous_width,previous_height);clear_output(fbo_);
                if(GLEW_NVX_gpu_memory_info){
                    GLint available_kib=0;glGetIntegerv(GL_GPU_MEMORY_INFO_CURRENT_AVAILABLE_VIDMEM_NVX,&available_kib);
                    gl_check("Read GPU reserve after restoring scalar output");
                    if(available_kib<=0||std::size_t(available_kib)*1024<reserve)
                        throw std::runtime_error("Restored scalar output still consumes the 512 MiB GPU reserve");
                }
            }else{
                output_.release_storage();live_bytes=live_bytes-bytes_+fixed_bytes;bytes_=fixed_bytes;output_bytes_=0;
            }
        }catch(...){
            // Keep every scalar/PBO/program object and the texture name. If
            // restoring old storage also fails, discard only the RGBA image.
            // A lost/broken GL context can reject even that release; retain a
            // conservative charge until a successful resize or reset.
            bool released=false;try{output_.release_storage();released=true;}catch(...){}
            output_bytes_=released?0:std::max(previous_output,next_output);
            const auto retained=fixed_bytes+output_bytes_;
            live_bytes=live_bytes-bytes_+retained;bytes_=retained;width_=height_=0;
            throw std::runtime_error("Scalar output resize and restoration failed; the output is invalid, scalar resources are retained, and resizing can be retried");
        }
        std::rethrow_exception(failure);
    }
}
void ScalarTarget::reset()noexcept{
    if(program_)glDeleteProgram(program_);if(vao_)glDeleteVertexArrays(1,&vao_);if(fbo_)glDeleteFramebuffers(1,&fbo_);if(scalar_)glDeleteTextures(1,&scalar_);
    program_=vao_=fbo_=scalar_=0;uniforms_.fill(-1);pbo_.reset();output_.reset();
    if(bytes_)live_bytes-=bytes_;bytes_=output_bytes_=0;source_={};layout_={};width_=height_=0;volume_=false;output_valid_=false;
}
std::size_t ScalarTarget::all_bytes()noexcept{return live_bytes;}
void ScalarTarget::upload(){
    require_gl_context();if(!scalar_)throw std::runtime_error("Scalar display is not allocated");FrameScope saved;
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER,pbo_.id());glActiveTexture(volume_?GL_TEXTURE1:GL_TEXTURE0);
    glBindTexture(volume_?GL_TEXTURE_3D:GL_TEXTURE_2D,scalar_);
    if(volume_)glTexSubImage3D(GL_TEXTURE_3D,0,0,0,0,GLsizei(layout_.nx),GLsizei(layout_.ny),GLsizei(layout_.nz),GL_RG,GL_FLOAT,nullptr);
    else glTexSubImage2D(GL_TEXTURE_2D,0,0,0,width_,height_,GL_RG,GL_FLOAT,nullptr);
    gl_check("Upload scalar PBO into GL texture");
}
void ScalarTarget::upload_material_host(const float* host,VolumeLayout source,int axis,float fraction,const Grid3D* boundary_grid){
    (void)source.bytes();if(!host||axis<0||axis>2||!std::isfinite(fraction)||fraction<0||fraction>1)throw std::invalid_argument("Invalid host scalar material");
    if(boundary_grid&&(!volume_||source.nx!=boundary_grid->nx||source.ny!=boundary_grid->ny||source.nz!=boundary_grid->nz))
        throw std::invalid_argument("CPML material source must match the physical grid");
    require_gl_context();FrameScope saved;glBindBuffer(GL_PIXEL_UNPACK_BUFFER,pbo_.id());
    constexpr std::size_t block_samples=(1024*1024)/(2*sizeof(float));
    std::optional<MaterialDomainSampler> domain_sampler;if(boundary_grid)domain_sampler.emplace(host,*boundary_grid,layout_);
    const auto count=layout_.cells();std::vector<float> block(std::min(block_samples,count)*2);
    for(std::size_t begin=0;begin<count;){const auto samples=std::min(block_samples,count-begin);
        for(std::size_t j=0;j<samples;++j){const auto i=begin+j;float value=0;
            if(volume_)value=domain_sampler?domain_sampler->sample_linear(i):
                sample_material_volume(host,source,i%layout_.nx,(i/layout_.nx)%layout_.ny,i/(layout_.nx*layout_.ny),layout_);
            else{const auto horizontal=axis==2?source.ny:source.nx,vertical=axis==0?source.ny:source.nz;
                const float u=std::size_t(width_)==horizontal?float(i%width_):float(i%width_)/(width_-1)*float(horizontal-1);
                const float v=std::size_t(height_)==vertical?float(i/width_):float(i/width_)/(height_-1)*float(vertical-1);
                const auto x=std::size_t(axis==2?fraction*(source.nx-1):u),y=std::size_t(axis==0?v:axis==1?fraction*(source.ny-1):u),z=std::size_t(axis==0?fraction*(source.nz-1):v);
                value=host[x+source.nx*(y+source.ny*z)];}
            if(!std::isfinite(value))throw std::invalid_argument("Material display sample is not finite");block[j*2]=0;block[j*2+1]=value;}
        glBufferSubData(GL_PIXEL_UNPACK_BUFFER,GLintptr(begin*8),GLsizeiptr(samples*8),block.data());begin+=samples;}
    gl_check("Upload bounded CPU material blocks");
}
void ScalarTarget::draw(const ViewOptions& o,float measured_maximum,const Grid3D& grid){
    require_gl_context();validate(o,measured_maximum);require_valid_grid_geometry(grid);
    if(!scalar_||o.volume!=volume_)throw std::invalid_argument("Scalar renderer and display geometry differ");
    if(width_<2||height_<2||output_.width()!=width_||output_.height()!=height_)
        throw std::runtime_error("Scalar output storage is invalid; retry resizing before drawing");
    if(o.composition==2&&!o.material_enabled)throw std::invalid_argument("Material-only scalar display needs material data");
    output_valid_=false;
    FrameScope saved;glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo_);glViewport(0,0,width_,height_);glUseProgram(program_);glBindVertexArray(vao_);
    glActiveTexture(volume_?GL_TEXTURE1:GL_TEXTURE0);glBindTexture(volume_?GL_TEXTURE_3D:GL_TEXTURE_2D,scalar_);
    const auto integer=[&](UniformSlot slot,int value){glUniform1i(uniforms_[slot],value);};
    const auto scalar=[&](UniformSlot slot,float value){glUniform1f(uniforms_[slot],value);};
    integer(U_Scalar2D,0);integer(U_Scalar3D,1);integer(U_Component,o.component);integer(U_Composition,o.composition);integer(U_MaterialPalette,o.material_palette);
    integer(U_MaterialEnabled,o.material_enabled);integer(U_UnipolarMagnitude,o.unipolar_magnitude);integer(U_DensityTransfer,o.density_transfer);integer(U_RaySamples,o.ray_samples);
    glUniform3fv(uniforms_[U_Palette],5,o.palette);glUniform2f(uniforms_[U_MaterialRange],o.material_min,o.material_max);
    glUniform2f(uniforms_[U_Resolution],float(width_),float(height_));glUniform2f(uniforms_[U_Pan],o.pan_x,o.pan_y);
    glUniform3f(uniforms_[U_ScalarDims],float(layout_.nx),float(layout_.ny),float(layout_.nz));
    const auto domain=volume_display_domain(grid,volume_&&o.show_boundaries);
    if(volume_&&(domain.layout.nx!=source_.nx||domain.layout.ny!=source_.ny||domain.layout.nz!=source_.nz))
        throw std::invalid_argument("Scalar volume cache and selected physical/CPML domain differ");
    const float extent=float(std::max({domain.layout.nx,domain.layout.ny,domain.layout.nz}));
    if(o.physical_aspect){const double x=(domain.layout.nx-1)*double(grid.dx_m),y=(domain.layout.ny-1)*double(grid.dy_m),z=(domain.layout.nz-1)*double(grid.dz_m),maximum=std::max({x,y,z});
        glUniform3f(uniforms_[U_Extent],float(x/maximum),float(z/maximum),float(y/maximum));}
    else glUniform3f(uniforms_[U_Extent],float(domain.layout.nx)/extent,float(domain.layout.nz)/extent,float(domain.layout.ny)/extent);
    integer(U_ShowBoundaries,volume_&&o.show_boundaries);scalar(U_BoundaryOpacity,o.boundary_opacity);
    glUniform3f(uniforms_[U_PhysicalLow],float(domain.physical_low[0]),float(domain.physical_low[1]),float(domain.physical_low[2]));
    glUniform3f(uniforms_[U_PhysicalHigh],float(domain.physical_high[0]),float(domain.physical_high[1]),float(domain.physical_high[2]));
    scalar(U_MaterialBrightness,o.material_brightness);scalar(U_Gamma,o.gamma);scalar(U_Gain,o.gain);scalar(U_Opacity,o.opacity);scalar(U_Threshold,o.threshold);
    scalar(U_Scale,std::max(o.automatic?std::max(measured_maximum,o.held_scale):o.range,1e-10f));
    scalar(U_VolumeGain,o.volume_gain);scalar(U_VolumeOpacity,o.volume_opacity);scalar(U_VolumeThreshold,o.volume_threshold<0?o.threshold:o.volume_threshold);
    scalar(U_ModelOpacity,o.model_opacity);scalar(U_Yaw,o.yaw);scalar(U_Pitch,o.pitch);scalar(U_Zoom,o.zoom);
    integer(U_Perspective,o.perspective);scalar(U_CameraDistance,o.camera_distance);
    scalar(U_Aspect,o.viewport_aspect>0?o.viewport_aspect:float(width_)/height_);
    scalar(U_VolumeSampling,o.volume_sampling);scalar(U_VolumeSharpness,o.volume_sharpness);
    scalar(U_OpticalScale,o.size_consistent_opacity?std::max(1.f,extent/96.f):1.f);
    glDrawArrays(GL_TRIANGLES,0,3);gl_check("Draw scalar GLSL display");output_valid_=true;
}
} // namespace wave3d::graphics
