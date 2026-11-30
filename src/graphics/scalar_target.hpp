#pragma once
#include "gl.hpp"
#include "cuda_interop.hpp"
#include "wave3d/core/grid.hpp"
#include <array>
#include <memory>

namespace wave3d::graphics {
inline constexpr std::size_t scalar_display_budget=128ull*1024*1024;
inline constexpr std::size_t scalar_volume_pair_budget=wave3d::scalar_volume_pair_budget;
inline constexpr int scalar_volume_max_output=1536;
inline constexpr std::size_t scalar_volume_output_budget=std::size_t(scalar_volume_max_output)*scalar_volume_max_output*4;

// One scalar source and one FBO output. CUDA registration belongs to View and
// must be released before reset/reconfigure destroys this object's PBO.
class ScalarTarget {
public:
    // Batch only ScalarTarget operations inside this scope. The outermost
    // scope for each current context preserves/restores its complete GL state;
    // nested scopes reuse that snapshot, including on exception unwinding.
    // Keep the context alive until the scope exits. Context switches are
    // supported and the context current at destruction remains current.
    class FrameScope {
    public:
        FrameScope();
        ~FrameScope()noexcept;
        FrameScope(const FrameScope&)=delete;
        FrameScope& operator=(const FrameScope&)=delete;
    private:
        struct State;
        std::unique_ptr<State> state_;
    };
    ScalarTarget()=default;
    ~ScalarTarget(){reset();}
    ScalarTarget(const ScalarTarget&)=delete;
    ScalarTarget& operator=(const ScalarTarget&)=delete;
    bool matches(bool volume,VolumeLayout source,int width,int height)const noexcept;
    void allocate(bool volume,VolumeLayout source,int width,int height);
    // Volume output only: retain the texture ID, scalar/PBO allocation and
    // CUDA registration. A successful resize invalidates rendered pixels;
    // draw() must succeed before an image is submitted for presentation.
    void resize_output(int width,int height);
    void reset()noexcept;
    void upload();
    void upload_material_host(const float* host,VolumeLayout source,int axis,float fraction,const Grid3D* boundary_grid=nullptr);
    void draw(const ViewOptions& options,float measured_maximum,const Grid3D& original_grid);
    const PixelBuffer& pbo()const noexcept{return pbo_;}
    GLuint output()const noexcept{return output_.id();}
    bool output_valid()const noexcept{return output_valid_;}
    int output_width()const noexcept{return width_;}
    int output_height()const noexcept{return height_;}
    const VolumeLayout& layout()const noexcept{return layout_;}
    bool volume()const noexcept{return volume_;}
    std::size_t bytes()const noexcept{return bytes_;}
    static std::size_t all_bytes()noexcept;
    static std::size_t required_bytes(bool volume,VolumeLayout source,int width,int height);
private:
    enum UniformSlot : std::size_t {
        U_Scalar2D,U_Scalar3D,U_Component,U_Composition,U_MaterialPalette,
        U_MaterialEnabled,U_UnipolarMagnitude,U_DensityTransfer,U_RaySamples,
        U_Palette,U_MaterialRange,U_Resolution,U_Pan,U_ScalarDims,U_Extent,
        U_MaterialBrightness,U_Gamma,U_Gain,U_Opacity,U_Threshold,U_Scale,
        U_VolumeGain,U_VolumeOpacity,U_VolumeThreshold,U_ModelOpacity,U_Yaw,
        U_Pitch,U_Zoom,U_Perspective,U_CameraDistance,U_Aspect,
        U_VolumeSampling,U_VolumeSharpness,U_OpticalScale,U_ShowBoundaries,U_BoundaryOpacity,U_PhysicalLow,U_PhysicalHigh,U_Count
    };
    void cache_uniforms();
    std::array<GLint,U_Count> uniforms_{};
    PixelBuffer pbo_;
    RgbaTexture output_;
    GLuint scalar_=0,fbo_=0,vao_=0,program_=0;
    VolumeLayout source_{},layout_{};
    int width_=0,height_=0;
    bool volume_=false;
    bool output_valid_=false;
    std::size_t bytes_=0,output_bytes_=0;
};
} // namespace wave3d::graphics
