#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include "volume_layout.hpp"

struct cudaGraphicsResource;

namespace wave3d {
struct Grid3D;
namespace cuda { struct DeviceElasticWavefieldConstView; }
class CudaInterop;
struct ScalarExtractionRequest {
    CudaInterop* interop=nullptr;
    int width=384,height=384;
    VolumeLayout layout{};
    int axis=1;
    float fraction=.5f;
    int component=2;
    bool volume=false;
    // A mapped target can supply its trailing diagnostics word without
    // rewriting its scalar channel when only statistics are needed.
    bool extract=true;
    // Only volume extraction may select the actual CPML domain (halo excluded).
    bool include_boundaries=false;
};
struct CudaInteropBatchCounters {
    std::uint64_t batches=0,map_calls=0,unmap_calls=0,mapped_targets=0;
    std::uint64_t diagnostic_reads=0,stream_syncs=0,statistics_scans=0,extractions=0;
    // Actual fused kernel launch attempts; extractions counts logical targets.
    std::uint64_t scalar_kernel_launches=0;
};
struct DeviceMaterialView {
    const float* values=nullptr;
    int nx=0, ny=0, nz=0;
};

// One selected physical property only; the linear allocation has an exact byte count.
class CudaMaterialVolume {
public:
    CudaMaterialVolume()=default;
    ~CudaMaterialVolume();
    CudaMaterialVolume(const CudaMaterialVolume&)=delete;
    CudaMaterialVolume& operator=(const CudaMaterialVolume&)=delete;
    void upload(const float* host,VolumeLayout source);
    void reset() noexcept;
    DeviceMaterialView device_view() const noexcept;
    const VolumeLayout& layout() const noexcept{return layout_;}
    std::size_t bytes() const noexcept{return values_?layout_.bytes():0;}
private:
    float* values_=nullptr;
    VolumeLayout layout_{};
};

struct ViewOptions {
    int component=2, axis=1;
    float fraction=.5f, gain=1, range=.001f, opacity=1, threshold=.015f;
    bool automatic=true, volume=false;
    float yaw=.6f, pitch=.3f, zoom=1, held_scale=0;
    float gamma=1, volume_gain=1, volume_opacity=1, volume_threshold=-1;
    // Camera translation as a fraction of image width/height; positive is right/down.
    float pan_x=0, pan_y=0;
    int ray_samples=96;
    // Formal volume views use a V2-style perspective camera and voxel-based
    // integration. The orthographic path remains available for diagnostics.
    bool perspective=false,size_consistent_opacity=true;
    bool show_boundaries=false;
    float boundary_opacity=.12f;
    float camera_distance=1.65f,viewport_aspect=0;
    float volume_sampling=1.25f,volume_sharpness=1.15f;
    // A nonnegative maximum (including zero) was measured for this field generation.
    float reference_max=-1;
    bool common_velocity_scale=false;
    bool unipolar_magnitude=false;
    bool density_transfer=false;
    // Composition applies to volume rendering only: model+wave, wave, material.
    int composition=0, material_palette=4;
    float material_min=0, material_max=5000, material_brightness=1, model_opacity=.12f;
    bool material_enabled=false;
    float palette[15]{.23f,.3f,.75f,.55f,.69f,.99f,.86f,.86f,.86f,.96f,.6f,.48f,.71f,.02f,.15f};
    // Opt-in physical node spans for the new workspace; legacy views retain
    // their original voxel-count projection and numerical results.
    bool physical_aspect=false;
};

// Call only on the thread owning the current GL context, before allocations.
std::string select_cuda_gl_device();

// Owns CUDA registration only. GL buffer storage must outlive this object and
// must not be resized while registered; its logical byte count is captured once.
class CudaInterop {
public:
    explicit CudaInterop(unsigned int gl_buffer,bool preserve_contents=false);
    ~CudaInterop();
    CudaInterop(const CudaInterop&) = delete;
    CudaInterop& operator=(const CudaInterop&) = delete;
    void write(int width, int height, float phase, bool diagnostic);
    void write_slice(int width, int height, const cuda::DeviceElasticWavefieldConstView& field,
                     int axis, float fraction, float gain);
    float write_view(int width,int height,const cuda::DeviceElasticWavefieldConstView&,const ViewOptions&,
                     DeviceMaterialView material={});
    // Reuses four bytes of the registered PBO; no volume-sized display allocation.
    float measure_max(const cuda::DeviceElasticWavefieldConstView&,int component);
    // Scalar display keeps RG=(wave,material) between mappings. These methods
    // require registration with preserve_contents=true and a trailing status word.
    void write_scalar_slice(int width,int height,const cuda::DeviceElasticWavefieldConstView&,
                            int axis,float fraction,int component);
    void write_scalar_volume(const cuda::DeviceElasticWavefieldConstView&,VolumeLayout target,int component,bool include_boundaries=false);
    // Map up to four distinct preserved RG PBOs together and issue one fused
    // kernel for all requested extractions and the optional exact full-domain
    // maximum. Each output retains its material channel. The first target's
    // existing trailing four bytes encode the exact full-domain maximum and
    // any non-finite extraction flag; no extra device storage is allocated.
    // measure=false returns zero after checking extraction diagnostics.
    static float write_scalar_batch(const cuda::DeviceElasticWavefieldConstView&,
                                    const ScalarExtractionRequest*,std::size_t count,
                                    int statistics_component=3,bool measure=true);
    // Owner-thread diagnostics count actual batch API calls, including failed
    // attempts. Legacy single-target operations do not change these counters.
    static CudaInteropBatchCounters batch_counters() noexcept;
    static void reset_batch_counters() noexcept;
    void upload_scalar_material_slice(const float* host,VolumeLayout source,int width,int height,int axis,float fraction);
    void upload_scalar_material_volume(const float* host,VolumeLayout source,VolumeLayout target,const Grid3D* boundary_grid=nullptr);
    void clear_scalar_wave(std::size_t samples);
    float probe_scalar_point(const cuda::DeviceElasticWavefieldConstView&,int component,int x,int y,int z);
private:
    cudaGraphicsResource* resource_ = nullptr;
    bool preserve_contents_=false;
    unsigned int gl_buffer_=0;
    std::size_t gl_bytes_=0;
};

} // namespace wave3d
