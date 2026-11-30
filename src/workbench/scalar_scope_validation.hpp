#pragma once
#include "graphics/scalar_target.hpp"
#include <array>
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace workbench::scalar_scope_validation_detail {
inline constexpr std::array<GLenum,8> flags{GL_BLEND,GL_DEPTH_TEST,GL_SCISSOR_TEST,GL_CULL_FACE,
    GL_STENCIL_TEST,GL_FRAMEBUFFER_SRGB,GL_DITHER,GL_RASTERIZER_DISCARD};
inline constexpr std::array<GLenum,6> unpack_names{GL_UNPACK_ALIGNMENT,GL_UNPACK_ROW_LENGTH,
    GL_UNPACK_IMAGE_HEIGHT,GL_UNPACK_SKIP_PIXELS,GL_UNPACK_SKIP_ROWS,GL_UNPACK_SKIP_IMAGES};
inline constexpr std::array<GLenum,6> pack_names{GL_PACK_ALIGNMENT,GL_PACK_ROW_LENGTH,
    GL_PACK_IMAGE_HEIGHT,GL_PACK_SKIP_PIXELS,GL_PACK_SKIP_ROWS,GL_PACK_SKIP_IMAGES};
struct State {
    GLint program=0,vao=0,draw_fbo=0,read_fbo=0,active=0,unpack_buffer=0,pack_buffer=0;
    std::array<GLint,4> viewport{},scissor{};
    std::array<GLint,2> texture2d{},texture3d{},samplers{},polygon{};
    std::array<GLint,6> unpack{},pack{};
    std::array<GLboolean,4> mask{};
    std::array<GLboolean,8> enabled{};
    State(){
        glGetIntegerv(GL_CURRENT_PROGRAM,&program);glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&draw_fbo);glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&read_fbo);
        glGetIntegerv(GL_ACTIVE_TEXTURE,&active);glGetIntegerv(GL_VIEWPORT,viewport.data());glGetIntegerv(GL_SCISSOR_BOX,scissor.data());
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&unpack_buffer);glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING,&pack_buffer);
        glGetIntegerv(GL_POLYGON_MODE,polygon.data());glGetBooleanv(GL_COLOR_WRITEMASK,mask.data());
        for(std::size_t i=0;i<2;++i){glActiveTexture(GL_TEXTURE0+GLenum(i));
            glGetIntegerv(GL_TEXTURE_BINDING_2D,&texture2d[i]);glGetIntegerv(GL_TEXTURE_BINDING_3D,&texture3d[i]);
            glGetIntegeri_v(GL_SAMPLER_BINDING,GLuint(i),&samplers[i]);}
        glActiveTexture(GLenum(active));
        for(std::size_t i=0;i<unpack.size();++i){glGetIntegerv(unpack_names[i],&unpack[i]);glGetIntegerv(pack_names[i],&pack[i]);}
        for(std::size_t i=0;i<flags.size();++i)enabled[i]=glIsEnabled(flags[i]);
    }
    bool operator==(const State& other)const{
        return program==other.program&&vao==other.vao&&draw_fbo==other.draw_fbo&&read_fbo==other.read_fbo&&active==other.active&&
            unpack_buffer==other.unpack_buffer&&pack_buffer==other.pack_buffer&&viewport==other.viewport&&scissor==other.scissor&&
            texture2d==other.texture2d&&texture3d==other.texture3d&&samplers==other.samplers&&polygon==other.polygon&&
            unpack==other.unpack&&pack==other.pack&&mask==other.mask&&enabled==other.enabled;
    }
    void restore()const noexcept{
        glUseProgram(GLuint(program));glBindVertexArray(GLuint(vao));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,GLuint(draw_fbo));glBindFramebuffer(GL_READ_FRAMEBUFFER,GLuint(read_fbo));
        glViewport(viewport[0],viewport[1],viewport[2],viewport[3]);glScissor(scissor[0],scissor[1],scissor[2],scissor[3]);
        for(std::size_t i=0;i<2;++i){glActiveTexture(GL_TEXTURE0+GLenum(i));
            glBindTexture(GL_TEXTURE_2D,GLuint(texture2d[i]));glBindTexture(GL_TEXTURE_3D,GLuint(texture3d[i]));glBindSampler(GLuint(i),GLuint(samplers[i]));}
        glActiveTexture(GLenum(active));glBindBuffer(GL_PIXEL_UNPACK_BUFFER,GLuint(unpack_buffer));glBindBuffer(GL_PIXEL_PACK_BUFFER,GLuint(pack_buffer));
        for(std::size_t i=0;i<unpack.size();++i){glPixelStorei(unpack_names[i],unpack[i]);glPixelStorei(pack_names[i],pack[i]);}
        glColorMask(mask[0],mask[1],mask[2],mask[3]);glPolygonMode(GL_FRONT_AND_BACK,GLenum(polygon[0]));
        for(std::size_t i=0;i<flags.size();++i)if(enabled[i])glEnable(flags[i]);else glDisable(flags[i]);
    }
};
struct Restore {
    State saved;
    ~Restore(){saved.restore();}
};
inline void check_gl(const char* message){if(glGetError()!=GL_NO_ERROR)throw std::runtime_error(message);}
struct Sentinels {
    GLuint program=0,vertex=0,fragment=0,vao=0,unpack=0,pack=0;
    std::array<GLuint,2> framebuffers{},textures2d{},textures3d{},samplers{};
    ~Sentinels(){
        glDeleteSamplers(2,samplers.data());glDeleteTextures(2,textures2d.data());glDeleteTextures(2,textures3d.data());
        glDeleteFramebuffers(2,framebuffers.data());if(vao)glDeleteVertexArrays(1,&vao);
        if(unpack)glDeleteBuffers(1,&unpack);if(pack)glDeleteBuffers(1,&pack);
        if(program)glDeleteProgram(program);if(vertex)glDeleteShader(vertex);if(fragment)glDeleteShader(fragment);
    }
    void create(){
        constexpr const char* vertex_source="#version 330 core\nvoid main(){gl_Position=vec4(0,0,0,1);}";
        constexpr const char* fragment_source="#version 330 core\nout vec4 color;void main(){color=vec4(1);}";
        vertex=glCreateShader(GL_VERTEX_SHADER);fragment=glCreateShader(GL_FRAGMENT_SHADER);
        const auto compile=[](GLuint shader,const char* source){glShaderSource(shader,1,&source,nullptr);glCompileShader(shader);
            GLint ok=0;glGetShaderiv(shader,GL_COMPILE_STATUS,&ok);if(!ok)throw std::runtime_error("Scalar scope sentinel shader compilation failed");};
        compile(vertex,vertex_source);compile(fragment,fragment_source);program=glCreateProgram();
        glAttachShader(program,vertex);glAttachShader(program,fragment);glLinkProgram(program);GLint linked=0;glGetProgramiv(program,GL_LINK_STATUS,&linked);
        if(!linked)throw std::runtime_error("Scalar scope sentinel program link failed");
        glGenVertexArrays(1,&vao);glGenFramebuffers(2,framebuffers.data());glGenTextures(2,textures2d.data());
        glGenTextures(2,textures3d.data());glGenSamplers(2,samplers.data());glGenBuffers(1,&unpack);glGenBuffers(1,&pack);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER,unpack);glBufferData(GL_PIXEL_UNPACK_BUFFER,4096,nullptr,GL_STREAM_DRAW);
        glBindBuffer(GL_PIXEL_PACK_BUFFER,pack);glBufferData(GL_PIXEL_PACK_BUFFER,4096,nullptr,GL_STREAM_READ);
        install();check_gl("Scalar scope sentinel setup failed");
    }
    void install()const{
        glUseProgram(program);glBindVertexArray(vao);glBindFramebuffer(GL_DRAW_FRAMEBUFFER,framebuffers[0]);glBindFramebuffer(GL_READ_FRAMEBUFFER,framebuffers[1]);
        glViewport(13,17,29,31);glScissor(3,5,11,13);glColorMask(GL_FALSE,GL_TRUE,GL_FALSE,GL_TRUE);glPolygonMode(GL_FRONT_AND_BACK,GL_LINE);
        for(const auto flag:flags)glEnable(flag);
        for(std::size_t i=0;i<2;++i){glActiveTexture(GL_TEXTURE0+GLenum(i));glBindTexture(GL_TEXTURE_2D,textures2d[i]);
            glBindTexture(GL_TEXTURE_3D,textures3d[i]);glBindSampler(GLuint(i),samplers[i]);}
        glActiveTexture(GL_TEXTURE3);glBindBuffer(GL_PIXEL_UNPACK_BUFFER,unpack);glBindBuffer(GL_PIXEL_PACK_BUFFER,pack);
        constexpr GLint values[]{8,23,19,2,3,1};
        for(std::size_t i=0;i<unpack_names.size();++i){glPixelStorei(unpack_names[i],values[i]);glPixelStorei(pack_names[i],values[i]);}
    }
};
inline std::vector<unsigned char> read_pixels(const wave3d::graphics::ScalarTarget& target,int width,int height){
    Restore restore;std::vector<unsigned char> result(std::size_t(width)*std::size_t(height)*4);
    glBindBuffer(GL_PIXEL_PACK_BUFFER,0);for(std::size_t i=0;i<pack_names.size();++i)glPixelStorei(pack_names[i],i==0?1:0);
    glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,target.output());glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,result.data());
    check_gl("Scalar scope pixel readback failed");return result;
}
struct ExpectedFailure {};
} // namespace workbench::scalar_scope_validation_detail

namespace workbench {
inline void validate_scalar_frame_scope(){
    namespace D=scalar_scope_validation_detail;using Target=wave3d::graphics::ScalarTarget;
    wave3d::graphics::require_gl_context();const auto baseline=Target::all_bytes();const D::State caller;
    std::size_t checks=0;
    const auto require=[&](bool condition,const char* message){++checks;if(!condition)throw std::runtime_error(message);};
    {
        D::Restore restore_caller;D::Sentinels sentinels;sentinels.create();const D::State sentinel;
        const wave3d::Grid3D grid{9,7,11,10,10,10,2,{},{},{}};
        const wave3d::VolumeLayout shape{grid.nx,grid.ny,grid.nz};constexpr int width=17,height=13;
        std::vector<float> property(shape.cells());
        for(std::size_t z=0;z<shape.nz;++z)for(std::size_t y=0;y<shape.ny;++y)for(std::size_t x=0;x<shape.nx;++x)
            property[x+shape.nx*(y+shape.ny*z)]=3000+40*float(x)+50*float(y)+60*float(z);
        Target slice,volume;slice.allocate(false,shape,width,height);
        require(D::State()==sentinel,"Standalone scalar allocation changed caller GL state");
        volume.allocate(true,shape,width,height);require(D::State()==sentinel,"Standalone scalar volume allocation changed caller GL state");
        wave3d::ViewOptions options;options.composition=2;options.material_enabled=true;options.material_min=3000;options.material_max=4300;
        options.material_brightness=.75f;options.model_opacity=.35f;options.reference_max=0;options.automatic=false;options.range=1;
        options.yaw=.4f;options.pitch=.25f;options.zoom=1.35f;options.ray_samples=48;
        for(const bool spatial:{false,true}){
            auto& target=spatial?volume:slice;options.volume=spatial;
            for(const int palette:{0,1,2,3,4}){options.material_palette=palette;
                target.upload_material_host(property.data(),shape,1,.375f);
                require(D::State()==sentinel,"Standalone material upload leaked GL state");
                target.upload();require(D::State()==sentinel,"Standalone scalar texture upload leaked GL state");
                target.draw(options,0,grid);require(D::State()==sentinel,"Standalone scalar draw leaked GL state");
                const auto expected=D::read_pixels(target,width,height);bool visible=false;
                for(std::size_t i=3;i<expected.size();i+=4)visible|=expected[i]!=0;
                require(visible,"Scalar scope pixel equivalence fixture rendered no visible material");
                {
                    Target::FrameScope batch;target.upload_material_host(property.data(),shape,1,.375f);
                    {Target::FrameScope nested;target.upload();target.draw(options,0,grid);}
                    target.draw(options,0,grid);
                }
                require(D::State()==sentinel,"Nested scalar batch did not restore complete entry GL state");
                require(D::read_pixels(target,width,height)==expected,"Batched scalar pixels differ from standalone upload/draw");
                require(D::State()==sentinel,"Scalar scope validation readback changed caller GL state");
            }
        }
        bool caught=false;
        try{
            Target::FrameScope batch;slice.upload_material_host(property.data(),shape,1,.375f);slice.upload();
            {Target::FrameScope nested;options.volume=false;slice.draw(options,0,grid);}
            throw D::ExpectedFailure{};
        }catch(const D::ExpectedFailure&){caught=true;}
        require(caught&&D::State()==sentinel,"Scalar batch exception did not unwind its GL state snapshot");
        slice.draw(options,0,grid);require(D::State()==sentinel,"An unwound batch left a dangling active scalar scope");
        D::check_gl("Scalar frame-scope validation left an OpenGL error");
    }
    require(Target::all_bytes()==baseline,"Scalar scope validation retained display resources");
    require(D::State()==caller,"Scalar scope validation changed its caller GL state");
    std::printf("Scalar frame scope passed: %zu checks; standalone/nested/exception GL state, linked-program uniform cache, identical slice/volume pixels, resource cleanup\n",checks);
}
} // namespace workbench
