#pragma once

// Include this before any platform GL header. ImGui's renderer keeps its private
// loader in a separate translation unit and never includes this header.
#include <GL/glew.h>
#include <GLFW/glfw3.h>
#include <cstddef>
#include <string>

namespace wave3d::graphics {
struct ContextInfo {
    int major=0,minor=0;
    std::string version,vendor,renderer;
};

// Call once after glfwMakeContextCurrent, on the context's owning thread.
// Does not create a context, change its version, or select a CUDA device.
ContextInfo initialize_gl();
void require_gl_context();

class PixelBuffer {
public:
    PixelBuffer()=default;
    ~PixelBuffer(){reset();}
    PixelBuffer(const PixelBuffer&)=delete;
    PixelBuffer& operator=(const PixelBuffer&)=delete;
    void allocate(std::size_t bytes);
    void reset() noexcept;
    GLuint id()const noexcept{return id_;}
    std::size_t bytes()const noexcept{return bytes_;}
private:
    GLuint id_=0;
    std::size_t bytes_=0;
};

class RgbaTexture {
public:
    RgbaTexture()=default;
    ~RgbaTexture(){reset();}
    RgbaTexture(const RgbaTexture&)=delete;
    RgbaTexture& operator=(const RgbaTexture&)=delete;
    void allocate(int width,int height);
    // Replace only level-zero RGBA8 storage; keep the texture ID and sampling
    // state. Dynamic volume outputs are bounded to 2..1536 pixels per axis.
    void resize_storage(int width,int height);
    // Release level-zero storage without deleting the texture name. This is
    // the recovery path if replacing/restoring an output allocation fails.
    void release_storage();
    void upload(const unsigned char* pixels);
    void upload(const PixelBuffer& pixels);
    void reset() noexcept;
    GLuint id()const noexcept{return id_;}
    int width()const noexcept{return width_;}
    int height()const noexcept{return height_;}
private:
    GLuint id_=0;
    int width_=0,height_=0;
};
} // namespace wave3d::graphics
