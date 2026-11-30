#include "gl.hpp"
#include <limits>
#include <stdexcept>

namespace wave3d::graphics {
namespace {
thread_local GLFWwindow* initialized_context=nullptr;
void check_gl(const char* operation){
    if(const auto error=glGetError();error!=GL_NO_ERROR)
        throw std::runtime_error(std::string(operation)+": OpenGL error "+std::to_string(error));
}
struct UploadState {
    GLint texture=0,buffer=0,alignment=0,row_length=0,skip_pixels=0,skip_rows=0;
    UploadState(){
        glGetIntegerv(GL_TEXTURE_BINDING_2D,&texture);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&buffer);
        glGetIntegerv(GL_UNPACK_ALIGNMENT,&alignment);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH,&row_length);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS,&skip_pixels);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS,&skip_rows);
        glPixelStorei(GL_UNPACK_ALIGNMENT,1);glPixelStorei(GL_UNPACK_ROW_LENGTH,0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS,0);glPixelStorei(GL_UNPACK_SKIP_ROWS,0);
    }
    ~UploadState(){
        glBindTexture(GL_TEXTURE_2D,GLuint(texture));glBindBuffer(GL_PIXEL_UNPACK_BUFFER,GLuint(buffer));
        glPixelStorei(GL_UNPACK_ALIGNMENT,alignment);glPixelStorei(GL_UNPACK_ROW_LENGTH,row_length);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS,skip_pixels);glPixelStorei(GL_UNPACK_SKIP_ROWS,skip_rows);
    }
};
std::size_t image_bytes(int width,int height){
    if(width<=0||height<=0)throw std::invalid_argument("Texture dimensions must be positive");
    const auto w=std::size_t(width),h=std::size_t(height);
    if(w>std::numeric_limits<std::size_t>::max()/h/4)throw std::length_error("Texture dimensions overflow");
    return w*h*4;
}
}

ContextInfo initialize_gl(){
    auto* current=glfwGetCurrentContext();
    if(!current)throw std::runtime_error("GLEW initialization requires a current OpenGL context");
    if(initialized_context!=current){
        glewExperimental=GL_TRUE;
        const auto result=glewInit();
        if(result!=GLEW_OK)throw std::runtime_error(std::string("GLEW initialization: ")+
            reinterpret_cast<const char*>(glewGetErrorString(result)));
        // GLEW 2.1 probes extensions with glGetString(GL_EXTENSIONS) on core GL.
        // Initialization is the first GL operation, so discard only that known error.
        for(auto error=glGetError();error!=GL_NO_ERROR;error=glGetError())
            if(error!=GL_INVALID_ENUM)throw std::runtime_error("OpenGL error during GLEW initialization");
        if(!GLEW_VERSION_3_3||!glGenBuffers||!glBindBuffer||!glBufferData||!glDeleteBuffers)
            throw std::runtime_error("OpenGL 3.3 buffer entry points are unavailable");
        initialized_context=current;
    }
    ContextInfo info;
    glGetIntegerv(GL_MAJOR_VERSION,&info.major);glGetIntegerv(GL_MINOR_VERSION,&info.minor);
    const auto read=[](GLenum name){const auto* value=glGetString(name);return value?reinterpret_cast<const char*>(value):"";};
    info.version=read(GL_VERSION);info.vendor=read(GL_VENDOR);info.renderer=read(GL_RENDERER);
    check_gl("Read OpenGL context metadata");
    return info;
}

void require_gl_context(){
    if(!initialized_context||glfwGetCurrentContext()!=initialized_context)
        throw std::runtime_error("Graphics operation requires the initialized OpenGL context on its owning thread");
}

void PixelBuffer::allocate(std::size_t bytes){
    require_gl_context();
    if(!bytes||bytes>std::size_t(std::numeric_limits<GLsizeiptr>::max()))throw std::length_error("Invalid pixel buffer capacity");
    reset();GLint previous=0;glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING,&previous);
    glGenBuffers(1,&id_);glBindBuffer(GL_PIXEL_UNPACK_BUFFER,id_);
    glBufferData(GL_PIXEL_UNPACK_BUFFER,GLsizeiptr(bytes),nullptr,GL_STREAM_DRAW);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER,GLuint(previous));
    try{check_gl("Allocate shared RGBA pixel buffer");bytes_=bytes;}catch(...){reset();throw;}
}
void PixelBuffer::reset() noexcept{if(id_)glDeleteBuffers(1,&id_);id_=0;bytes_=0;}

void RgbaTexture::allocate(int width,int height){
    require_gl_context();(void)image_bytes(width,height);reset();
    UploadState saved;glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);glGenTextures(1,&id_);glBindTexture(GL_TEXTURE_2D,id_);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,width,height,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    try{check_gl("Allocate RGBA display texture");width_=width;height_=height;}catch(...){reset();throw;}
}
void RgbaTexture::resize_storage(int width,int height){
    require_gl_context();
    if(!id_)throw std::logic_error("RGBA output resize needs an existing texture");
    if(width<2||height<2||width>1536||height>1536)
        throw std::invalid_argument("Dynamic RGBA output dimensions must be within 2..1536");
    (void)image_bytes(width,height);check_gl("OpenGL state before RGBA output resize");
    UploadState saved;glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);glBindTexture(GL_TEXTURE_2D,id_);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,width,height,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    check_gl("Resize RGBA display storage; the existing texture ID is retained and resizing can be retried");
    width_=width;height_=height;
}
void RgbaTexture::release_storage(){
    require_gl_context();if(!id_)return;
    UploadState saved;glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);glBindTexture(GL_TEXTURE_2D,id_);
    glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,0,0,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
    check_gl("Release RGBA display storage while retaining its texture ID");width_=height_=0;
}
void RgbaTexture::upload(const unsigned char* pixels){
    require_gl_context();if(!id_||width_<=0||height_<=0||!pixels)throw std::invalid_argument("RGBA upload needs an allocated texture and pixels");
    UploadState saved;glBindBuffer(GL_PIXEL_UNPACK_BUFFER,0);glBindTexture(GL_TEXTURE_2D,id_);
    glTexSubImage2D(GL_TEXTURE_2D,0,0,0,width_,height_,GL_RGBA,GL_UNSIGNED_BYTE,pixels);check_gl("Upload material RGBA texture");
}
void RgbaTexture::upload(const PixelBuffer& pixels){
    require_gl_context();
    if(!id_||!pixels.id()||pixels.bytes()<image_bytes(width_,height_))throw std::invalid_argument("RGBA upload needs a sufficiently large pixel buffer");
    UploadState saved;glBindBuffer(GL_PIXEL_UNPACK_BUFFER,pixels.id());glBindTexture(GL_TEXTURE_2D,id_);
    glTexSubImage2D(GL_TEXTURE_2D,0,0,0,width_,height_,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);check_gl("Upload CUDA PBO to RGBA texture");
}
void RgbaTexture::reset() noexcept{if(id_)glDeleteTextures(1,&id_);id_=0;width_=height_=0;}
} // namespace wave3d::graphics
