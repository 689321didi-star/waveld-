#include "cuda_interop.hpp"
#include "wave3d/cuda/elastic_propagator.hpp"
#include "workbench/wavefield_diagnostics.hpp"
#include "workbench/scientific_slice.hpp"

#include "graphics/gl.hpp"
#include <cuda_runtime.h>
#include <cuda_gl_interop.h>
#include <stdexcept>
#include <string>
#include <cstdio>
#include <limits>
#include <optional>
#include <cmath>
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace wave3d {
namespace {
CudaInteropBatchCounters scalar_batch_counters;
void check(cudaError_t status, const char* operation) {
    if (status != cudaSuccess)
        throw std::runtime_error(std::string(operation) + ": " + cudaGetErrorString(status));
}

__global__ void fill_pixels(uchar4* pixels, int width, int height, float phase, bool diagnostic) {
    const int x = blockIdx.x * blockDim.x + threadIdx.x;
    const int y = blockIdx.y * blockDim.y + threadIdx.y;
    if (x >= width || y >= height) return;
    if (diagnostic) {
        pixels[y * width + x] = make_uchar4(x % 251, y % 251, (x + y) % 251, 255);
        return;
    }
    const float u = float(x) / width - 0.5f;
    const float v = float(y) / height - 0.5f;
    const float r = sqrtf(u * u + v * v);
    const float a = sinf(60.0f * r - phase * 12.0f) * expf(-12.0f * r * r);
    const float p = fmaxf(a, 0.0f), n = fmaxf(-a, 0.0f);
    pixels[y * width + x] = make_uchar4(
        static_cast<unsigned char>(23 + 214 * p),
        static_cast<unsigned char>(43 + 148 * p + 92 * n),
        static_cast<unsigned char>(62 + 33 * p + 177 * n), 255);
}

__global__ void slice_pixels(uchar4* pixels, int width, int height, const float* vz,
    std::size_t ax, std::size_t ay, int nx, int ny, int nz,
    int ox, int oy, int oz, int axis, float fraction, float gain,
    unsigned int* maximum, bool reduce) {
    const int px = blockIdx.x * blockDim.x + threadIdx.x;
    const int py = blockIdx.y * blockDim.y + threadIdx.y;
    if (px >= width || py >= height) return;
    const float u = float(px) / (width - 1), v = float(py) / (height - 1);
    const int x = axis == 2 ? int(fraction * (nx - 1)) : int(u * (nx - 1));
    const int y = axis == 0 ? int(v * (ny - 1)) : axis == 1 ? int(fraction * (ny - 1)) : int(u * (ny - 1));
    const int z = axis == 0 ? int(fraction * (nz - 1)) : int(v * (nz - 1));
    const auto i = (x + ox) + ax * ((y + oy) + ay * (z + oz));
    // Match reference display collocation; numerical wavefields are read-only.
    float value = float(0.5 * (double(vz[i]) + double(vz[i - ax * ay])));
    if (reduce) { atomicMax(maximum, __float_as_uint(fabsf(value))); return; }
    value *= gain / fmaxf(__uint_as_float(*maximum), 1.0e-8f);
    const float p = fminf(fmaxf(value, 0.0f), 1.0f), n = fminf(fmaxf(-value, 0.0f), 1.0f);
    pixels[py * width + px] = make_uchar4(static_cast<unsigned char>(23 + 214*p),
        static_cast<unsigned char>(43 + 148*p + 92*n), static_cast<unsigned char>(62 + 33*p + 177*n), 255);
}

struct RenderGrid {std::size_t ax,ay;int nx,ny,nz,ox,oy,oz;};
struct RenderFields {const float* f[6];};
RenderGrid render_grid(const cuda::DeviceElasticWavefieldConstView& field,bool require_wave=true){
    if(require_wave)cuda::require_valid_device_elastic_wavefield_view(field);
    else require_valid_grid_geometry(field.grid);
    const auto& g=field.grid;
    for(const auto extent:{g.nx,g.ny,g.nz,g.physical_origin_x(),g.physical_origin_y(),g.physical_origin_z()})
        if(extent>std::size_t(std::numeric_limits<int>::max()))throw std::length_error("View grid exceeds integer limits");
    if(require_wave&&(g.physical_origin_x()<1||g.physical_origin_y()<1||g.physical_origin_z()<1))
        throw std::invalid_argument("View grid needs collocation neighbors");
    return {g.allocated_nx(),g.allocated_ny(),int(g.nx),int(g.ny),int(g.nz),
        int(g.physical_origin_x()),int(g.physical_origin_y()),int(g.physical_origin_z())};
}
RenderGrid render_volume_grid(const cuda::DeviceElasticWavefieldConstView& field,bool include_boundaries){
    auto result=render_grid(field);
    if(!include_boundaries)return result;
    const auto& grid=field.grid;
    if(grid.halo<1)throw std::invalid_argument("Boundary volume needs halo collocation neighbors");
    const auto domain=volume_display_domain(grid,true);
    for(const auto extent:{domain.layout.nx,domain.layout.ny,domain.layout.nz,grid.halo})
        if(extent>std::size_t(std::numeric_limits<int>::max()))throw std::length_error("Boundary volume exceeds integer limits");
    result.nx=int(domain.layout.nx);result.ny=int(domain.layout.ny);result.nz=int(domain.layout.nz);
    result.ox=result.oy=result.oz=int(grid.halo);
    return result;
}
RenderFields render_fields(const cuda::DeviceElasticWavefieldConstView& field){
    return {{field.vx_m_s.data(),field.vy_m_s.data(),field.vz_m_s.data(),
        field.sxx_pa.data(),field.syy_pa.data(),field.szz_pa.data()}};
}
__device__ float render_sample(RenderGrid g,RenderFields f,int component,float x,float y,float z){
    const int ix=max(0,min(g.nx-1,int(x))),iy=max(0,min(g.ny-1,int(y))),iz=max(0,min(g.nz-1,int(z)));
    const auto i=(ix+g.ox)+g.ax*((iy+g.oy)+g.ay*(iz+g.oz));
    if(component==4)return float(-(double(f.f[3][i])+f.f[4][i]+f.f[5][i])/3);
    const float vx=float(.5*(double(f.f[0][i])+f.f[0][i-1]));
    const float vy=float(.5*(double(f.f[1][i])+f.f[1][i-g.ax]));
    const float vz=float(.5*(double(f.f[2][i])+f.f[2][i-g.ax*g.ay]));
    return component==0?vx:component==1?vy:component==2?vz:sqrtf(vx*vx+vy*vy+vz*vz);
}
__global__ void scalar_probe(RenderGrid g,RenderFields f,int component,int x,int y,int z,float* result){
    *result=render_sample(g,f,component,float(x),float(y),float(z));
}
__global__ void scientific_slice(RenderGrid g,RenderFields f,int component,int axis,int layer,
                                 int width,int height,float* output){
    for(std::size_t i=std::size_t(blockIdx.x)*blockDim.x+threadIdx.x;
        i<std::size_t(width)*height;i+=std::size_t(blockDim.x)*gridDim.x){
        const int u=int(i%width),v=int(i/width);
        output[i]=render_sample(g,f,component,float(axis==2?layer:u),
            float(axis==0?v:axis==1?layer:u),float(axis==0?layer:v));
    }
}
__global__ void render_max(RenderGrid g,RenderFields f,int component,unsigned int* maximum){
    // Preserve the original float bit ordering, including subnormals and the
    // infinity error sentinel, while keeping global atomics independent of
    // the physical volume size. Every thread participates in both reductions.
    unsigned int local_maximum=0,invalid=0;
    for(std::size_t i=std::size_t(blockIdx.x)*blockDim.x+threadIdx.x;i<std::size_t(g.nx)*g.ny*g.nz;i+=std::size_t(blockDim.x)*gridDim.x){
        const auto x=i%g.nx,y=(i/g.nx)%g.ny,z=i/(std::size_t(g.nx)*g.ny);
        const float value=render_sample(g,f,component,float(x),float(y),float(z));
        if(isfinite(value)){const auto bits=__float_as_uint(fabsf(value));if(bits>local_maximum)local_maximum=bits;}
        else invalid=1;
    }
    // All launches use 256 threads, with no early return before this point.
    const unsigned mask=0xffffffffu;
    for(int offset=16;offset>0;offset/=2){
        const auto next=__shfl_down_sync(mask,local_maximum,offset);
        if(next>local_maximum)local_maximum=next;
        invalid|=__shfl_down_sync(mask,invalid,offset);
    }
    __shared__ unsigned int warp_maxima[32],warp_invalid[32];
    const auto lane=threadIdx.x&31u,warp=threadIdx.x>>5;
    if(lane==0){warp_maxima[warp]=local_maximum;warp_invalid[warp]=invalid;}
    __syncthreads();
    if(warp==0){
        const auto warps=(blockDim.x+31u)/32u;
        local_maximum=lane<warps?warp_maxima[lane]:0;
        invalid=lane<warps?warp_invalid[lane]:0;
        for(int offset=16;offset>0;offset/=2){
            const auto next=__shfl_down_sync(0xffffffffu,local_maximum,offset);
            if(next>local_maximum)local_maximum=next;
            invalid|=__shfl_down_sync(0xffffffffu,invalid,offset);
        }
        if(lane==0)atomicMax(maximum,invalid?0x7f800000u:local_maximum);
    }
}
__device__ float3 render_palette(const ViewOptions& o,float value){
    const float normalized=o.component==3&&o.unipolar_magnitude?value:value*.5f+.5f;
    const float t=fminf(fmaxf(normalized,0.0f),1.0f)*4;const int k=min(int(t),3);const float a=t-k;
    return make_float3(o.palette[k*3]*(1-a)+o.palette[(k+1)*3]*a,
        o.palette[k*3+1]*(1-a)+o.palette[(k+1)*3+1]*a,o.palette[k*3+2]*(1-a)+o.palette[(k+1)*3+2]*a);
}
__device__ float material_sample(DeviceMaterialView material,float x,float y,float z){
    const float fx=fminf(fmaxf(x,0.0f),1.0f)*(material.nx-1);
    const float fy=fminf(fmaxf(y,0.0f),1.0f)*(material.ny-1);
    const float fz=fminf(fmaxf(z,0.0f),1.0f)*(material.nz-1);
    const int ix=int(fx),iy=int(fy),iz=int(fz);
    const int jx=min(ix+1,material.nx-1),jy=min(iy+1,material.ny-1),jz=min(iz+1,material.nz-1);
    const double tx=double(fx)-ix,ty=double(fy)-iy,tz=double(fz)-iz;
    const auto i00=std::size_t(ix)+std::size_t(material.nx)*(std::size_t(iy)+std::size_t(material.ny)*iz);
    const auto i10=std::size_t(ix)+std::size_t(material.nx)*(std::size_t(jy)+std::size_t(material.ny)*iz);
    const auto i01=std::size_t(ix)+std::size_t(material.nx)*(std::size_t(iy)+std::size_t(material.ny)*jz);
    const auto i11=std::size_t(ix)+std::size_t(material.nx)*(std::size_t(jy)+std::size_t(material.ny)*jz);
    const auto dx=std::size_t(jx-ix);
    const double c00=double(material.values[i00])*(1-tx)+double(material.values[i00+dx])*tx;
    const double c10=double(material.values[i10])*(1-tx)+double(material.values[i10+dx])*tx;
    const double c01=double(material.values[i01])*(1-tx)+double(material.values[i01+dx])*tx;
    const double c11=double(material.values[i11])*(1-tx)+double(material.values[i11+dx])*tx;
    return float(((c00*(1-ty)+c10*ty)*(1-tz))+(c01*(1-ty)+c11*ty)*tz);
}
__device__ float3 material_color(const ViewOptions& o,float value){
    const double span=double(o.material_max)-o.material_min;
    const double tolerance=fmax(1e-6,fabs(double(o.material_max))*1e-6);
    const float q=span>tolerance?float(fmin(fmax((double(value)-o.material_min)/span,0.0),1.0)):.5f;
    float3 low,high;float t=q;
    if(o.material_palette==0){low=make_float3(.09f,.13f,.17f);high=make_float3(.43f,.53f,.6f);}
    else if(o.material_palette==1){if(q<.5f){low=make_float3(.13f,.28f,.33f);high=make_float3(.48f,.65f,.46f);t=q*2;}
        else{low=make_float3(.48f,.65f,.46f);high=make_float3(.78f,.52f,.31f);t=(q-.5f)*2;}}
    else if(o.material_palette==2){low=make_float3(.12f,.12f,.12f);high=make_float3(.85f,.85f,.85f);}
    else if(o.material_palette==3){const float p=q*4;const int k=min(int(p),3);t=p-k;
        low=make_float3(o.palette[k*3],o.palette[k*3+1],o.palette[k*3+2]);high=make_float3(o.palette[(k+1)*3],o.palette[(k+1)*3+1],o.palette[(k+1)*3+2]);}
    else{low=make_float3(.97f,.96f,.93f);high=make_float3(.79f,.84f,.85f);}
    return make_float3((low.x+(high.x-low.x)*t)*o.material_brightness,
        (low.y+(high.y-low.y)*t)*o.material_brightness,(low.z+(high.z-low.z)*t)*o.material_brightness);
}
__device__ float3 ray_rotate(float3 v,float yaw,float pitch){
    const float cp=cosf(pitch),sp=sinf(pitch),cy=cosf(yaw),sy=sinf(yaw);
    const float yy=cp*v.y-sp*v.z,zz=sp*v.y+cp*v.z;
    return make_float3(cy*v.x+sy*zz,yy,-sy*v.x+cy*zz);
}
__device__ float transfer_amplitude(float value,float gamma){
    const float amplitude=fabsf(value);
    return gamma==1?amplitude:powf(amplitude,gamma);
}
__global__ void render_view(uchar4* out,int width,int height,RenderGrid g,RenderFields f,ViewOptions o,unsigned int* maximum,DeviceMaterialView material){
    const int px=blockIdx.x*blockDim.x+threadIdx.x,py=blockIdx.y*blockDim.y+threadIdx.y;if(px>=width||py>=height)return;
    const bool material_only=o.volume&&o.composition==2;
    float scale=1;
    if(!material_only){scale=fmaxf(o.automatic?fmaxf(__uint_as_float(*maximum),o.held_scale):o.range,1e-10f);
        if(!isfinite(__uint_as_float(*maximum))){out[py*width+px]=make_uchar4(0,0,0,0);return;}}
    const float u=float(px)/(width-1),v=float(py)/(height-1);
    if(!o.volume){
        const float x=(o.axis==2?o.fraction:u)*(g.nx-1);
        const float y=(o.axis==0?v:o.axis==1?o.fraction:u)*(g.ny-1);
        const float z=(o.axis==0?o.fraction:v)*(g.nz-1);
        const float sample=render_sample(g,f,o.component,x,y,z);
        if(!isfinite(sample)){atomicExch(maximum,0x7f800000u);out[py*width+px]=make_uchar4(0,0,0,0);return;}
        const float value=sample/scale*o.gain;
        const auto color=render_palette(o,value);
        const float alpha=fabsf(value)<o.threshold?0:fminf(1.0f,transfer_amplitude(value,o.gamma)*1.8f)*o.opacity;
        out[py*width+px]=make_uchar4(static_cast<unsigned char>(255*color.x),static_cast<unsigned char>(255*color.y),static_cast<unsigned char>(255*color.z),static_cast<unsigned char>(255*alpha));return;
    }
    const float max_extent=fmaxf(g.nx,fmaxf(g.ny,g.nz));
    // Camera vertical is physical depth Z; X/Y remain horizontal.
    const float3 box=make_float3(g.nx/max_extent,g.nz/max_extent,g.ny/max_extent);
    const auto start=ray_rotate(make_float3((u-.5f-o.pan_x)*2/o.zoom,(v-.5f-o.pan_y)*2/o.zoom,-2),o.yaw,o.pitch);
    const auto dir=ray_rotate(make_float3(0,0,1),o.yaw,o.pitch);
    float near_t=-1e10f,far_t=1e10f;const float pos[]{start.x,start.y,start.z},d[]{dir.x,dir.y,dir.z},b[]{box.x,box.y,box.z};
    for(int a=0;a<3;++a){if(fabsf(d[a])<1e-7f){if(fabsf(pos[a])>b[a]*.5f){out[py*width+px]=make_uchar4(0,0,0,0);return;}}
        else{float t0=(-b[a]*.5f-pos[a])/d[a],t1=(b[a]*.5f-pos[a])/d[a];near_t=fmaxf(near_t,fminf(t0,t1));far_t=fminf(far_t,fmaxf(t0,t1));}}
    float3 color=make_float3(0,0,0);float alpha=0;
    const float cutoff=o.volume_threshold<0?o.threshold:o.volume_threshold;
    const float delta=(far_t-near_t)/o.ray_samples;
    if(near_t<far_t)for(int step=0;step<o.ray_samples&&alpha<.98f;++step){
        const float t=near_t+(step+.5f)*(far_t-near_t)/o.ray_samples;
        const float x=(start.x+t*dir.x)/box.x+.5f,y=(start.y+t*dir.y)/box.y+.5f,z=(start.z+t*dir.z)/box.z+.5f;
        float value=0;
        if(!material_only){const float sample=render_sample(g,f,o.component,x*(g.nx-1),z*(g.ny-1),y*(g.nz-1));
            if(!isfinite(sample)){atomicExch(maximum,0x7f800000u);out[py*width+px]=make_uchar4(0,0,0,0);return;}
            value=sample/scale*o.gain*o.volume_gain;}
        if(!o.material_enabled&&!o.density_transfer){
            if(fabsf(value)<cutoff)continue;const auto c=render_palette(o,value);
            const float a=fminf(.35f,transfer_amplitude(value,o.gamma)*.08f*o.opacity*o.volume_opacity*(96.0f/o.ray_samples))*(1-alpha);
            color.x+=a*c.x;color.y+=a*c.y;color.z+=a*c.z;alpha+=a;
        }else{
            const float magnitude=fabsf(value);
            const float visible=fminf(fmaxf((magnitude-o.threshold)/fmaxf(1-o.threshold,1e-6f),0.0f),1.0f);
            const float wave_density=material_only||magnitude<=cutoff?0:
                powf(visible,o.gamma)*o.volume_opacity*o.opacity*28;
            const float model_density=!o.material_enabled||o.composition==1?0:o.model_opacity*3;
            const float density=wave_density+model_density;
            if(density<=0)continue;
            float3 mixed=make_float3(0,0,0);
            if(wave_density>0){const auto c=render_palette(o,o.component==3&&!o.unipolar_magnitude?fabsf(value)*2-1:value);
                mixed.x=c.x*wave_density;mixed.y=c.y*wave_density;mixed.z=c.z*wave_density;}
            if(model_density>0){const float sample=material_sample(material,x,z,y);
                if(!isfinite(sample)){atomicExch(maximum,0x7f800000u);out[py*width+px]=make_uchar4(0,0,0,0);return;}
                const auto c=material_color(o,sample);mixed.x+=c.x*model_density;mixed.y+=c.y*model_density;mixed.z+=c.z*model_density;}
            const float a=(1-expf(-density*delta))*(1-alpha);
            color.x+=a*mixed.x/density;color.y+=a*mixed.y/density;color.z+=a*mixed.z/density;alpha+=a;
        }
    }
    if(alpha>0){color.x/=alpha;color.y/=alpha;color.z/=alpha;}
    out[py*width+px]=make_uchar4(static_cast<unsigned char>(255*color.x),static_cast<unsigned char>(255*color.y),static_cast<unsigned char>(255*color.z),static_cast<unsigned char>(255*alpha));
}
} // namespace

CudaMaterialVolume::~CudaMaterialVolume(){reset();}

void CudaMaterialVolume::reset() noexcept{
    if(values_){const auto result=cudaFree(values_);
        if(result!=cudaSuccess)std::fprintf(stderr,"CUDA material release: %s\n",cudaGetErrorString(result));}
    values_=nullptr;layout_={};
}

DeviceMaterialView CudaMaterialVolume::device_view() const noexcept{
    return {values_,int(layout_.nx),int(layout_.ny),int(layout_.nz)};
}

void CudaMaterialVolume::upload(const float* host,VolumeLayout source){
    // Release before preparing a replacement: two selected-property caches never coexist.
    auto* previous=values_;values_=nullptr;layout_={};
    if(previous)check(cudaFree(previous),"release previous material cache");
    try{
        const auto target=material_volume_layout(source.nx,source.ny,source.nz,material_volume_budget);
        if(!host)throw std::invalid_argument("Material source pointer is null");
        for(const auto extent:{target.nx,target.ny,target.nz})
            if(extent>std::size_t(std::numeric_limits<int>::max()))throw std::length_error("Material cache dimension exceeds integer limits");
        const auto source_count=source.cells(),target_count=target.cells(),target_bytes=target.bytes();
        for(std::size_t i=0;i<source_count;++i)
            if(!std::isfinite(host[i]))throw std::invalid_argument("Material source contains non-finite values");
        std::size_t available=0,total=0;
        check(cudaMemGetInfo(&available,&total),"material cache memory budget");
        constexpr std::size_t reserve=512ull*1024*1024;
        if(available<reserve||target_bytes>available-reserve)
            throw std::runtime_error("Material cache would consume the 512 MiB GPU reserve");
        check(cudaMalloc(reinterpret_cast<void**>(&values_),target_bytes),"allocate material cache");
        if(source.nx==target.nx&&source.ny==target.ny&&source.nz==target.nz){
            check(cudaMemcpy(values_,host,target_bytes,cudaMemcpyHostToDevice),"upload native material cache");
        }else{
            constexpr std::size_t block_samples=(1024*1024)/sizeof(float);
            std::vector<float> block(std::min(block_samples,target_count));
            for(std::size_t begin=0;begin<target_count;){
                const auto count=std::min(block.size(),target_count-begin);
                for(std::size_t j=0;j<count;++j){const auto i=begin+j;
                    block[j]=sample_material_volume(host,source,i%target.nx,(i/target.nx)%target.ny,i/(target.nx*target.ny),target);}
                check(cudaMemcpy(values_+begin,block.data(),count*sizeof(float),cudaMemcpyHostToDevice),"upload sampled material block");
                begin+=count;
            }
        }
        layout_=target;
    }catch(...){reset();throw;}
}

std::string select_cuda_gl_device() {
    unsigned int count = 0;
    int devices[16]{};
    check(cudaGLGetDevices(&count, devices, 16, cudaGLDeviceListAll),
          "cudaGLGetDevices (select NVIDIA high-performance graphics for this executable)");
    if (count != 1) throw std::runtime_error("Expected exactly one CUDA device for current GL context");
    check(cudaSetDevice(devices[0]), "cudaSetDevice for current GL context");
    cudaDeviceProp prop{};
    check(cudaGetDeviceProperties(&prop, devices[0]), "cudaGetDeviceProperties");
    std::size_t available = 0, total = 0;
    check(cudaMemGetInfo(&available, &total), "cudaMemGetInfo");
    std::printf("CUDA-GL matched: device=%d name=%s compute=%d.%d free=%zu total=%zu\n",
                devices[0], prop.name, prop.major, prop.minor, available, total);
    return std::string(prop.name);
}

CudaInterop::CudaInterop(unsigned int buffer,bool preserve_contents):preserve_contents_(preserve_contents),gl_buffer_(buffer) {
    graphics::require_gl_context();
    GLint saved=0;GLint64 bytes=0;
    glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,&saved);glBindBuffer(GL_COPY_READ_BUFFER,buffer);
    glGetBufferParameteri64v(GL_COPY_READ_BUFFER,GL_BUFFER_SIZE,&bytes);
    glBindBuffer(GL_COPY_READ_BUFFER,GLuint(saved));
    if(glGetError()!=GL_NO_ERROR||bytes<=0||std::uint64_t(bytes)>std::numeric_limits<std::size_t>::max())
        throw std::invalid_argument("Cannot register a GL buffer with an invalid logical byte count");
    gl_bytes_=std::size_t(bytes);
    check(cudaGraphicsGLRegisterBuffer(&resource_, buffer, preserve_contents?cudaGraphicsRegisterFlagsNone:cudaGraphicsRegisterFlagsWriteDiscard),
          "cudaGraphicsGLRegisterBuffer");
}

CudaInterop::~CudaInterop() {
    if (resource_) {
        const auto result = cudaGraphicsUnregisterResource(resource_);
        if (result != cudaSuccess) std::fprintf(stderr, "CUDA unregister: %s\n", cudaGetErrorString(result));
    }
}

void CudaInterop::write(int width, int height, float phase, bool diagnostic) {
    if (width <= 0 || height <= 0) throw std::runtime_error("Invalid interop dimensions");
    check(cudaGraphicsMapResources(1, &resource_, 0), "cudaGraphicsMapResources");
    try {
        uchar4* pixels = nullptr;
        std::size_t capacity = 0;
        check(cudaGraphicsResourceGetMappedPointer(reinterpret_cast<void**>(&pixels), &capacity, resource_),
              "cudaGraphicsResourceGetMappedPointer");
        capacity=std::min(capacity,gl_bytes_);
        if (capacity < std::size_t(width) * height * sizeof(uchar4))
            throw std::runtime_error("Mapped GL buffer is too small");
        fill_pixels<<<dim3((width + 15) / 16, (height + 15) / 16), dim3(16, 16)>>>(
            pixels, width, height, phase, diagnostic);
        check(cudaGetLastError(), "fill_pixels launch");
        // Detect execution faults before giving ownership back to GL.
        check(cudaStreamSynchronize(0), "fill_pixels execution");
    } catch (...) {
        cudaGraphicsUnmapResources(1, &resource_, 0);
        throw;
    }
    check(cudaGraphicsUnmapResources(1, &resource_, 0), "cudaGraphicsUnmapResources");
}

void CudaInterop::write_slice(int width, int height,
    const cuda::DeviceElasticWavefieldConstView& field, int axis, float fraction, float gain) {
    cuda::require_valid_device_elastic_wavefield_view(field);
    const auto& g = field.grid;
    for (const auto extent : {g.nx, g.ny, g.nz, g.physical_origin_x(), g.physical_origin_y(), g.physical_origin_z()})
        if (extent > std::size_t(std::numeric_limits<int>::max())) throw std::length_error("Slice grid exceeds integer limits");
    if (width < 2 || height < 2 || axis < 0 || axis > 2 || !std::isfinite(fraction) ||
        fraction < 0 || fraction > 1 || !std::isfinite(gain) || gain <= 0)
        throw std::invalid_argument("Invalid slice dimensions/axis/position/gain");
    check(cudaGraphicsMapResources(1, &resource_, 0), "map solver slice");
    try {
        uchar4* pixels = nullptr;
        std::size_t capacity = 0;
        check(cudaGraphicsResourceGetMappedPointer(reinterpret_cast<void**>(&pixels), &capacity, resource_), "slice pointer");
        capacity=std::min(capacity,gl_bytes_);
        const auto image_bytes = std::size_t(width) * height * sizeof(uchar4);
        if (capacity < image_bytes + sizeof(unsigned int)) throw std::runtime_error("Slice PBO too small");
        auto* maximum = reinterpret_cast<unsigned int*>(pixels + std::size_t(width) * height);
        check(cudaMemsetAsync(maximum, 0, sizeof(unsigned int), 0), "clear slice scale");
        for (const bool reduce : {true, false}) {
            slice_pixels<<<dim3((width+15)/16, (height+15)/16), dim3(16,16)>>>(pixels, width, height,
                field.vz_m_s.data(), g.allocated_nx(), g.allocated_ny(), int(g.nx), int(g.ny), int(g.nz),
                int(g.physical_origin_x()), int(g.physical_origin_y()), int(g.physical_origin_z()),
                axis, fraction, gain, maximum, reduce);
            check(cudaGetLastError(), "solver slice launch");
        }
        check(cudaStreamSynchronize(0), "solver slice execution");
    } catch (...) { cudaGraphicsUnmapResources(1, &resource_, 0); throw; }
    check(cudaGraphicsUnmapResources(1, &resource_, 0), "unmap solver slice");
}

float CudaInterop::write_view(int width,int height,const cuda::DeviceElasticWavefieldConstView& field,const ViewOptions& options,DeviceMaterialView material){
    const bool material_only=options.volume&&options.composition==2;
    const auto shape=render_grid(field,!material_only);
    if(width<2||height<2||width>2048||height>2048||
        options.component<0||options.component>4||options.axis<0||options.axis>2||!std::isfinite(options.fraction)||options.fraction<0||options.fraction>1||
        !std::isfinite(options.gain)||options.gain<=0||!std::isfinite(options.range)||options.range<=0||
        !std::isfinite(options.opacity)||options.opacity<0||options.opacity>1||!std::isfinite(options.threshold)||options.threshold<0||options.threshold>1||
        !std::isfinite(options.held_scale)||options.held_scale<0||!std::isfinite(options.yaw)||!std::isfinite(options.pitch)||!std::isfinite(options.zoom)||options.zoom<=0||
        !std::isfinite(options.gamma)||options.gamma<=0||!std::isfinite(options.volume_gain)||options.volume_gain<=0||
        !std::isfinite(options.volume_opacity)||options.volume_opacity<0||options.volume_opacity>8||
        !std::isfinite(options.volume_threshold)||options.volume_threshold>.9f||
        !std::isfinite(options.pan_x)||!std::isfinite(options.pan_y)||options.ray_samples<32||options.ray_samples>256||
        !std::isfinite(options.reference_max)||options.composition<0||options.composition>2||
        options.material_palette<0||options.material_palette>4||
        !std::isfinite(options.material_min)||!std::isfinite(options.material_max)||options.material_max<options.material_min||
        !std::isfinite(options.material_brightness)||options.material_brightness<0||options.material_brightness>1||
        !std::isfinite(options.model_opacity)||options.model_opacity<0||options.model_opacity>1)
        throw std::invalid_argument("Invalid view geometry/component");
    for(float channel:options.palette)if(!std::isfinite(channel)||channel<0||channel>1)throw std::invalid_argument("Invalid palette channel");
    if(material_only&&!options.material_enabled)throw std::invalid_argument("Material-only volume needs an enabled material cache");
    if(options.material_enabled){
        if(!material.values||material.nx<=0||material.ny<=0||material.nz<=0)
            throw std::invalid_argument("Enabled material volume has no valid cache");
        if(VolumeLayout{std::size_t(material.nx),std::size_t(material.ny),std::size_t(material.nz)}.bytes()>material_volume_budget)
            throw std::length_error("Material view exceeds the 64 MiB display budget");
    }
    check(cudaGraphicsMapResources(1,&resource_,0),"map view");float max_value=0;
    try{
        uchar4* pixels=nullptr;std::size_t capacity=0;
        check(cudaGraphicsResourceGetMappedPointer(reinterpret_cast<void**>(&pixels),&capacity,resource_),"view pointer");
        capacity=std::min(capacity,gl_bytes_);
        const auto count=std::size_t(width)*height;
        if(capacity<count*sizeof(uchar4)+4)throw std::runtime_error("View PBO too small");
        auto* maximum=reinterpret_cast<unsigned int*>(pixels+count);
        const auto fields=material_only?RenderFields{}:render_fields(field);
        if(material_only){
            check(cudaMemsetAsync(maximum,0,sizeof(unsigned int),0),"clear material view status");
        }else if(options.reference_max>=0){
            check(cudaMemcpyAsync(maximum,&options.reference_max,sizeof(float),cudaMemcpyHostToDevice,0),"reuse view maximum");
        }else{
            check(cudaMemsetAsync(maximum,0,sizeof(unsigned int),0),"clear view maximum");
            const int scale_component=options.common_velocity_scale&&options.component<4?3:options.component;
            render_max<<<256,256>>>(shape,fields,scale_component,maximum);check(cudaGetLastError(),"view maximum");
        }
        render_view<<<dim3((width+15)/16,(height+15)/16),dim3(16,16)>>>(pixels,width,height,shape,fields,options,maximum,material);check(cudaGetLastError(),"render view");
        check(cudaMemcpy(&max_value,maximum,4,cudaMemcpyDeviceToHost),"view scale metadata");
        check(cudaStreamSynchronize(0),"view execution");
    }catch(...){cudaGraphicsUnmapResources(1,&resource_,0);throw;}
    check(cudaGraphicsUnmapResources(1,&resource_,0),"unmap view");
    if(!std::isfinite(max_value))throw std::runtime_error("Non-finite wavefield detected; run stopped");
    return material_only?0:max_value;
}

float CudaInterop::measure_max(const cuda::DeviceElasticWavefieldConstView& field,int component){
    const auto shape=render_grid(field);
    if(component<0||component>4)throw std::invalid_argument("Invalid view statistics component");
    check(cudaGraphicsMapResources(1,&resource_,0),"map view statistics");
    float maximum_value=0;
    try{
        unsigned char* storage=nullptr;std::size_t capacity=0;
        check(cudaGraphicsResourceGetMappedPointer(reinterpret_cast<void**>(&storage),&capacity,resource_),"view statistics pointer");
        capacity=std::min(capacity,gl_bytes_);
        if(capacity<sizeof(unsigned int))throw std::runtime_error("Statistics PBO too small");
        if(capacity%alignof(unsigned int))throw std::runtime_error("Statistics PBO alignment is invalid");
        auto* maximum=reinterpret_cast<unsigned int*>(storage+capacity-sizeof(unsigned int));
        check(cudaMemsetAsync(maximum,0,sizeof(unsigned int),0),"clear view statistics");
        render_max<<<256,256>>>(shape,render_fields(field),component,maximum);
        check(cudaGetLastError(),"view statistics maximum");
        check(cudaMemcpy(&maximum_value,maximum,sizeof(float),cudaMemcpyDeviceToHost),"view statistics metadata");
        check(cudaStreamSynchronize(0),"view statistics execution");
    }catch(...){cudaGraphicsUnmapResources(1,&resource_,0);throw;}
    check(cudaGraphicsUnmapResources(1,&resource_,0),"unmap view statistics");
    if(!std::isfinite(maximum_value))throw std::runtime_error("Non-finite wavefield detected; run stopped");
    return maximum_value;
}

namespace {
struct ScalarAddressRange {std::uintptr_t begin=0,end=0;};
ScalarAddressRange scalar_address_range(const void* pointer,std::size_t bytes){
    const auto begin=reinterpret_cast<std::uintptr_t>(pointer);
    if(!pointer||bytes>std::numeric_limits<std::uintptr_t>::max()-begin)
        throw std::length_error("Scalar display address range is invalid");
    return {begin,begin+bytes};
}
bool scalar_ranges_overlap(ScalarAddressRange left,ScalarAddressRange right){
    return left.begin<right.end&&right.begin<left.end;
}
void validate_scalar_mapping(float2* values,std::size_t capacity,std::size_t samples){
    if(!values||reinterpret_cast<std::uintptr_t>(values)%alignof(float2)||capacity%alignof(unsigned int))
        throw std::invalid_argument("Scalar display PBO alignment is invalid");
    if(samples>(std::numeric_limits<std::size_t>::max()-sizeof(unsigned int))/sizeof(float2)||
       capacity<samples*sizeof(float2)+sizeof(unsigned int))
        throw std::length_error("Scalar display PBO is too small");
    (void)scalar_address_range(values,capacity);
}
struct ScalarMapping {
    cudaGraphicsResource* resource;
    float2* values=nullptr;
    std::size_t capacity=0;
    ScalarMapping(cudaGraphicsResource* registered,std::size_t samples,std::size_t logical_bytes):resource(registered){
        check(cudaGraphicsMapResources(1,&resource,0),"map scalar display buffer");
        try{
            check(cudaGraphicsResourceGetMappedPointer(reinterpret_cast<void**>(&values),&capacity,resource),"scalar display pointer");
            capacity=std::min(capacity,logical_bytes);
            validate_scalar_mapping(values,capacity,samples);
        }catch(...){cudaGraphicsUnmapResources(1,&resource,0);resource=nullptr;throw;}
    }
    ~ScalarMapping(){if(resource)cudaGraphicsUnmapResources(1,&resource,0);}
    unsigned int* status(std::size_t samples)const{return reinterpret_cast<unsigned int*>(values+samples);}
    void finish(){
        check(cudaStreamSynchronize(0),"scalar display execution");
        check(cudaGraphicsUnmapResources(1,&resource,0),"unmap scalar display buffer");resource=nullptr;
    }
};
struct ScalarBatchMapping {
    std::array<cudaGraphicsResource*,4> resources{};
    std::array<float2*,4> values{};
    std::array<std::size_t,4> capacities{};
    std::array<ScalarAddressRange,4> ranges{};
    int count=0;
    bool mapped=false;
    ScalarBatchMapping(const std::array<cudaGraphicsResource*,4>& registered,int target_count,
                       const std::array<std::size_t,4>& samples,const std::array<std::size_t,4>& logical_bytes):resources(registered),count(target_count){
        ++scalar_batch_counters.map_calls;
        check(cudaGraphicsMapResources(count,resources.data(),0),"map scalar display batch");mapped=true;
        scalar_batch_counters.mapped_targets+=std::uint64_t(count);
        try{
            for(int i=0;i<count;++i){
                check(cudaGraphicsResourceGetMappedPointer(reinterpret_cast<void**>(&values[i]),&capacities[i],resources[i]),"scalar batch display pointer");
                // A mapping can include allocation padding beyond GL's logical
                // buffer storage. Padding never counts as writable payload.
                capacities[i]=std::min(capacities[i],logical_bytes[i]);
                validate_scalar_mapping(values[i],capacities[i],samples[i]);
                ranges[i]=scalar_address_range(values[i],capacities[i]);
                for(int previous=0;previous<i;++previous)
                    if(scalar_ranges_overlap(ranges[previous],ranges[i]))throw std::invalid_argument("Scalar batch display buffers overlap");
            }
        }catch(...){cleanup();throw;}
    }
    ~ScalarBatchMapping(){cleanup();}
    ScalarBatchMapping(const ScalarBatchMapping&)=delete;
    ScalarBatchMapping& operator=(const ScalarBatchMapping&)=delete;
    void cleanup()noexcept{
        if(!mapped)return;
        ++scalar_batch_counters.unmap_calls;
        const auto status=cudaGraphicsUnmapResources(count,resources.data(),0);mapped=false;
        if(status!=cudaSuccess)std::fprintf(stderr,"CUDA scalar batch unmap: %s\n",cudaGetErrorString(status));
    }
    void finish(){
        ++scalar_batch_counters.unmap_calls;
        const auto status=cudaGraphicsUnmapResources(count,resources.data(),0);
        if(status==cudaSuccess)mapped=false;
        check(status,"unmap scalar display batch");
    }
};
__global__ void check_wavefield_finite(RenderGrid g,RenderFields fields,int quantity,unsigned int* result){
    const auto cells=std::size_t(g.nx)*g.ny*g.nz;
    for(std::size_t i=std::size_t(blockIdx.x)*blockDim.x+threadIdx.x;i<cells;i+=std::size_t(gridDim.x)*blockDim.x){
        const int x=int(i%g.nx),y=int((i/g.nx)%g.ny),z=int(i/(std::size_t(g.nx)*g.ny));
        if(!isfinite(render_sample(g,fields,quantity,float(x),float(y),float(z)))){
            if(atomicCAS(result,0u,1u)==0u){result[1]=unsigned(x);result[2]=unsigned(y);result[3]=unsigned(z);}
            break;
        }
    }
}
__device__ float resample_wave(RenderGrid g,RenderFields f,int component,std::size_t x,std::size_t y,std::size_t z,
                              std::size_t nx,std::size_t ny,std::size_t nz){
    if(nx==std::size_t(g.nx)&&ny==std::size_t(g.ny)&&nz==std::size_t(g.nz))
        return render_sample(g,f,component,float(x),float(y),float(z));
    const double px=nx>1?double(x)*(g.nx-1)/double(nx-1):0;
    const double py=ny>1?double(y)*(g.ny-1)/double(ny-1):0;
    const double pz=nz>1?double(z)*(g.nz-1)/double(nz-1):0;
    const int ix=int(px),iy=int(py),iz=int(pz);
    const double tx=px-ix,ty=py-iy,tz=pz-iz;
    double value=0;
    for(int dz=0;dz<2;++dz)for(int dy=0;dy<2;++dy)for(int dx=0;dx<2;++dx){
        const double weight=(dx?tx:1-tx)*(dy?ty:1-ty)*(dz?tz:1-tz);
        if(weight)value+=double(render_sample(g,f,component,float(ix+dx),float(iy+dy),float(iz+dz)))*weight;
    }
    return float(value);
}
__device__ float scalar_slice_sample(RenderGrid g,RenderFields f,int axis,float fraction,int component,std::size_t i,int width,int height){
    const int horizontal=axis==2?g.ny:g.nx,vertical=axis==0?g.ny:g.nz;
    // Native textures must preserve every integer node. A float divide then
    // multiply can fall just below a node and duplicate its left neighbour.
    const float u=width==horizontal?float(i%width):float(i%width)/(width-1)*(horizontal-1);
    const float v=height==vertical?float(i/width):float(i/width)/(height-1)*(vertical-1);
    return render_sample(g,f,component,axis==2?fraction*(g.nx-1):u,
        axis==0?v:axis==1?fraction*(g.ny-1):u,axis==0?fraction*(g.nz-1):v);
}
__global__ void scalar_slice(float2* out,int width,int height,RenderGrid g,RenderFields f,int axis,float fraction,int component,unsigned int* status){
    for(std::size_t i=std::size_t(blockIdx.x)*blockDim.x+threadIdx.x;i<std::size_t(width)*height;i+=std::size_t(blockDim.x)*gridDim.x){
        const float value=scalar_slice_sample(g,f,axis,fraction,component,i,width,height);out[i].x=value;
        if(!isfinite(value))atomicExch(status,0x7f800000u);
    }
}
__global__ void scalar_volume(float2* out,RenderGrid g,RenderFields f,std::size_t nx,std::size_t ny,std::size_t nz,int component,unsigned int* status){
    for(std::size_t i=std::size_t(blockIdx.x)*blockDim.x+threadIdx.x;i<nx*ny*nz;i+=std::size_t(blockDim.x)*gridDim.x){
        const float value=resample_wave(g,f,component,i%nx,(i/nx)%ny,i/(nx*ny),nx,ny,nz);out[i].x=value;
        if(!isfinite(value))atomicExch(status,0x7f800000u);
    }
}
// Keep the single-target kernels above and render_max as independent oracles.
// A fused launch gives each logical task the same 256-block grid-stride work
// distribution as those kernels. All threads in one block select the same
// task, so only statistics blocks enter the full-warp/block reductions.
constexpr unsigned scalar_batch_task_blocks=256,scalar_batch_threads=256;
struct ScalarBatchTarget {
    float2* values=nullptr;
    RenderGrid grid{};
    std::size_t nx=0,ny=0,nz=0;
    int width=0,height=0,axis=0,component=0;
    float fraction=0;
    bool volume=false;
};
struct ScalarBatchWork {
    ScalarBatchTarget targets[4]{};
    int extraction_count=0,statistics_component=3;
    bool measure=false;
};
static_assert(sizeof(ScalarBatchWork)+sizeof(RenderGrid)+sizeof(RenderFields)+sizeof(unsigned int*)<4096,
              "Scalar batch descriptors must fit in CUDA kernel parameters");
__global__ void scalar_batch(RenderGrid g,RenderFields f,ScalarBatchWork work,unsigned int* diagnostics){
    const unsigned task=blockIdx.x/scalar_batch_task_blocks;
    const unsigned logical_block=blockIdx.x%scalar_batch_task_blocks;
    if(work.measure&&task==unsigned(work.extraction_count)){
        unsigned int local_maximum=0,invalid=0;
        for(std::size_t i=std::size_t(logical_block)*blockDim.x+threadIdx.x;i<std::size_t(g.nx)*g.ny*g.nz;
            i+=std::size_t(blockDim.x)*scalar_batch_task_blocks){
            const auto x=i%g.nx,y=(i/g.nx)%g.ny,z=i/(std::size_t(g.nx)*g.ny);
            const float value=render_sample(g,f,work.statistics_component,float(x),float(y),float(z));
            if(isfinite(value)){const auto bits=__float_as_uint(fabsf(value));if(bits>local_maximum)local_maximum=bits;}
            else invalid=1;
        }
        const unsigned mask=0xffffffffu;
        for(int offset=16;offset>0;offset/=2){
            const auto next=__shfl_down_sync(mask,local_maximum,offset);
            if(next>local_maximum)local_maximum=next;
            invalid|=__shfl_down_sync(mask,invalid,offset);
        }
        __shared__ unsigned int warp_maxima[32],warp_invalid[32];
        const auto lane=threadIdx.x&31u,warp=threadIdx.x>>5;
        if(lane==0){warp_maxima[warp]=local_maximum;warp_invalid[warp]=invalid;}
        __syncthreads();
        if(warp==0){
            const auto warps=(blockDim.x+31u)/32u;
            local_maximum=lane<warps?warp_maxima[lane]:0;
            invalid=lane<warps?warp_invalid[lane]:0;
            for(int offset=16;offset>0;offset/=2){
                const auto next=__shfl_down_sync(0xffffffffu,local_maximum,offset);
                if(next>local_maximum)local_maximum=next;
                invalid|=__shfl_down_sync(0xffffffffu,invalid,offset);
            }
            // Both reduction and extraction failures monotonically publish
            // +infinity, so interleaving independent tasks cannot erase it.
            if(lane==0)atomicMax(diagnostics,invalid?0x7f800000u:local_maximum);
        }
        return;
    }
    if(task>=unsigned(work.extraction_count))return;
    const auto& target=work.targets[task];
    if(target.volume){
        const auto nx=target.nx,ny=target.ny,nz=target.nz;
        for(std::size_t i=std::size_t(logical_block)*blockDim.x+threadIdx.x;i<nx*ny*nz;
            i+=std::size_t(blockDim.x)*scalar_batch_task_blocks){
            const float value=resample_wave(target.grid,f,target.component,i%nx,(i/nx)%ny,i/(nx*ny),nx,ny,nz);target.values[i].x=value;
            if(!isfinite(value))atomicExch(diagnostics,0x7f800000u);
        }
    }else{
        const int width=target.width,height=target.height,axis=target.axis;
        const float fraction=target.fraction;
        for(std::size_t i=std::size_t(logical_block)*blockDim.x+threadIdx.x;i<std::size_t(width)*height;
            i+=std::size_t(blockDim.x)*scalar_batch_task_blocks){
            const float value=scalar_slice_sample(g,f,axis,fraction,target.component,i,width,height);target.values[i].x=value;
            if(!isfinite(value))atomicExch(diagnostics,0x7f800000u);
        }
    }
}
__global__ void scalar_clear(float2* out,std::size_t samples){
    for(std::size_t i=std::size_t(blockIdx.x)*blockDim.x+threadIdx.x;i<samples;i+=std::size_t(blockDim.x)*gridDim.x)out[i].x=0;
}
void check_scalar_status(ScalarMapping& mapped,std::size_t samples){
    unsigned int status=0;
    check(cudaMemcpy(&status,mapped.status(samples),sizeof(status),cudaMemcpyDeviceToHost),"scalar display status");
    mapped.finish();
    if(status)throw std::runtime_error("Non-finite wavefield detected; run stopped");
}
template<class Sample>
void upload_material_channel(cudaGraphicsResource* resource,std::size_t logical_bytes,std::size_t samples,Sample sample,const float* contiguous=nullptr){
    ScalarMapping mapped(resource,samples,logical_bytes);
    constexpr std::size_t block_samples=(1024*1024)/sizeof(float);
    std::vector<float> block(contiguous?0:std::min(block_samples,samples));
    for(std::size_t begin=0;begin<samples;){
        const auto count=std::min(block_samples,samples-begin);
        const float* source=contiguous?contiguous+begin:block.data();
        for(std::size_t i=0;i<count;++i){const float value=contiguous?source[i]:(block[i]=sample(begin+i));
            if(!std::isfinite(value))throw std::invalid_argument("Material display sample is not finite");}
        check(cudaMemcpy2D(reinterpret_cast<float*>(mapped.values)+begin*2+1,sizeof(float2),source,sizeof(float),sizeof(float),count,cudaMemcpyHostToDevice),"upload scalar material channel");
        begin+=count;
    }
    mapped.finish();
}
}

void CudaInterop::write_scalar_slice(int width,int height,const cuda::DeviceElasticWavefieldConstView& field,int axis,float fraction,int component){
    if(!preserve_contents_||width<2||height<2||width>2048||height>2048||axis<0||axis>2||component<0||component>4||
       !std::isfinite(fraction)||fraction<0||fraction>1)throw std::invalid_argument("Invalid scalar slice request");
    const auto shape=render_grid(field);const auto count=std::size_t(width)*height;ScalarMapping mapped(resource_,count,gl_bytes_);
    check(cudaMemsetAsync(mapped.status(count),0,sizeof(unsigned int),0),"clear scalar slice status");
    scalar_slice<<<256,256>>>(mapped.values,width,height,shape,render_fields(field),axis,fraction,component,mapped.status(count));
    check(cudaGetLastError(),"extract scalar slice");check_scalar_status(mapped,count);
}
void CudaInterop::write_scalar_volume(const cuda::DeviceElasticWavefieldConstView& field,VolumeLayout target,int component,bool include_boundaries){
    if(!preserve_contents_||component<0||component>4)throw std::invalid_argument("Invalid scalar volume request");
    const auto shape=render_volume_grid(field,include_boundaries);const auto count=target.cells();
    if(count>(scalar_volume_pair_budget-sizeof(unsigned int))/16)throw std::length_error("Scalar volume exceeds the 109.5625 MiB resource-pair limit");
    ScalarMapping mapped(resource_,count,gl_bytes_);check(cudaMemsetAsync(mapped.status(count),0,sizeof(unsigned int),0),"clear scalar volume status");
    scalar_volume<<<256,256>>>(mapped.values,shape,render_fields(field),target.nx,target.ny,target.nz,component,mapped.status(count));
    check(cudaGetLastError(),"extract scalar volume");check_scalar_status(mapped,count);
}
CudaInteropBatchCounters CudaInterop::batch_counters()noexcept{return scalar_batch_counters;}
void CudaInterop::reset_batch_counters()noexcept{scalar_batch_counters={};}
float CudaInterop::write_scalar_batch(const cuda::DeviceElasticWavefieldConstView& field,
                                    const ScalarExtractionRequest* requests,std::size_t count,
                                    int statistics_component,bool measure){
    static_assert(sizeof(float2)==2*sizeof(float)&&sizeof(unsigned int)==sizeof(float),"Scalar diagnostics require packed RG32F and a 32-bit status word");
    if(!requests||count<1||count>4||statistics_component<0||statistics_component>4)
        throw std::invalid_argument("Invalid scalar batch request count/statistics component");
    std::array<cudaGraphicsResource*,4> resources{};
    std::array<std::size_t,4> samples{};
    std::array<std::size_t,4> logical_bytes{};
    bool extract=false;
    for(std::size_t i=0;i<count;++i){
        const auto& request=requests[i];const auto* owner=request.interop;
        if(!owner||!owner->resource_||!owner->preserve_contents_||!owner->gl_buffer_||
           request.component<0||request.component>4||request.axis<0||request.axis>2||
           !std::isfinite(request.fraction)||request.fraction<0||request.fraction>1||(!request.volume&&request.include_boundaries))
            throw std::invalid_argument("Invalid scalar batch target/component/position");
        for(std::size_t previous=0;previous<i;++previous){
            const auto* other=requests[previous].interop;
            if(owner==other||owner->resource_==other->resource_||owner->gl_buffer_==other->gl_buffer_)
                throw std::invalid_argument("Scalar batch targets must use distinct GL buffers");
        }
        if(request.volume){
            samples[i]=request.layout.cells();
            if(samples[i]>(scalar_volume_pair_budget-sizeof(unsigned int))/16)
                throw std::length_error("Scalar volume exceeds the 109.5625 MiB resource-pair limit");
        }else{
            if(request.width<2||request.height<2||request.width>2048||request.height>2048)
                throw std::invalid_argument("Invalid scalar batch slice dimensions");
            samples[i]=std::size_t(request.width)*std::size_t(request.height);
        }
        resources[i]=owner->resource_;logical_bytes[i]=owner->gl_bytes_;extract|=request.extract;
    }
    if(!measure&&!extract)return 0;
    const auto shape=render_grid(field);const auto fields=render_fields(field);
    std::array<RenderGrid,4> extraction_grids{};
    for(std::size_t i=0;i<count;++i)
        extraction_grids[i]=requests[i].volume?render_volume_grid(field,requests[i].include_boundaries):shape;
    // Reject output aliasing any numerical field before publishing even a
    // diagnostics word. All solver fields remain read-only, including fields
    // unused by the currently selected display component.
    const std::array<cuda::DeviceReadOnlyFloatView,9> source{{field.vx_m_s,field.vy_m_s,field.vz_m_s,
        field.sxx_pa,field.syy_pa,field.szz_pa,field.sxy_pa,field.sxz_pa,field.syz_pa}};
    std::array<ScalarAddressRange,9> source_ranges{};
    for(std::size_t i=0;i<source.size();++i){
        if(source[i].size()>std::numeric_limits<std::size_t>::max()/sizeof(float))
            throw std::length_error("Scalar batch field byte count overflows size_t");
        source_ranges[i]=scalar_address_range(source[i].data(),source[i].size()*sizeof(float));
    }
    ++scalar_batch_counters.batches;
    ScalarBatchMapping mapped(resources,int(count),samples,logical_bytes);
    for(std::size_t i=0;i<count;++i)for(const auto input:source_ranges)
        if(scalar_ranges_overlap(mapped.ranges[i],input))throw std::invalid_argument("Scalar batch output overlaps a numerical field");
    auto* diagnostics=reinterpret_cast<unsigned int*>(mapped.values[0]+samples[0]);
    check(cudaMemsetAsync(diagnostics,0,sizeof(unsigned int),0),"clear scalar batch diagnostics");
    ScalarBatchWork work;work.measure=measure;work.statistics_component=statistics_component;
    for(std::size_t i=0;i<count;++i){
        const auto& request=requests[i];if(!request.extract)continue;
        auto& target=work.targets[work.extraction_count++];target.values=mapped.values[i];target.grid=extraction_grids[i];
        target.nx=request.layout.nx;target.ny=request.layout.ny;target.nz=request.layout.nz;
        target.width=request.width;target.height=request.height;target.axis=request.axis;
        target.component=request.component;target.fraction=request.fraction;target.volume=request.volume;
        ++scalar_batch_counters.extractions;
    }
    if(measure)++scalar_batch_counters.statistics_scans;
    ++scalar_batch_counters.scalar_kernel_launches;
    const unsigned tasks=unsigned(work.extraction_count)+(measure?1u:0u);
    scalar_batch<<<scalar_batch_task_blocks*tasks,scalar_batch_threads>>>(shape,fields,work,diagnostics);
    check(cudaGetLastError(),"extract scalar batch targets and exact maximum");
    float maximum_value=0;
    ++scalar_batch_counters.diagnostic_reads;
    check(cudaMemcpyAsync(&maximum_value,diagnostics,sizeof(maximum_value),cudaMemcpyDeviceToHost,0),"scalar batch diagnostics");
    ++scalar_batch_counters.stream_syncs;
    check(cudaStreamSynchronize(0),"scalar batch execution");
    mapped.finish();
    if(!std::isfinite(maximum_value))throw std::runtime_error("Non-finite wavefield detected; run stopped");
    return measure?maximum_value:0;
}
void CudaInterop::upload_scalar_material_slice(const float* host,VolumeLayout source,int width,int height,int axis,float fraction){
    (void)source.bytes();
    if(!preserve_contents_||!host||width<2||height<2||width>2048||height>2048||axis<0||axis>2||!std::isfinite(fraction)||fraction<0||fraction>1)
        throw std::invalid_argument("Invalid scalar material slice");
    const auto sample=[&](std::size_t i){
        const auto horizontal=axis==2?source.ny:source.nx,vertical=axis==0?source.ny:source.nz;
        const float u=std::size_t(width)==horizontal?float(i%width):float(i%width)/(width-1)*float(horizontal-1);
        const float v=std::size_t(height)==vertical?float(i/width):float(i/width)/(height-1)*float(vertical-1);
        const auto x=std::size_t(axis==2?fraction*(source.nx-1):u);
        const auto y=std::size_t(axis==0?v:axis==1?fraction*(source.ny-1):u);
        const auto z=std::size_t(axis==0?fraction*(source.nz-1):v);return host[x+source.nx*(y+source.ny*z)];};
    upload_material_channel(resource_,gl_bytes_,std::size_t(width)*height,sample);
}
void CudaInterop::upload_scalar_material_volume(const float* host,VolumeLayout source,VolumeLayout target,const Grid3D* boundary_grid){
    (void)source.bytes();const auto count=target.cells();
    if(!preserve_contents_||!host)throw std::invalid_argument("Invalid scalar material volume");
    std::optional<MaterialDomainSampler> boundary_sampler;
    if(boundary_grid){
        if(source.nx!=boundary_grid->nx||source.ny!=boundary_grid->ny||source.nz!=boundary_grid->nz)
            throw std::invalid_argument("Boundary material source must match the physical grid");
        boundary_sampler.emplace(host,*boundary_grid,target);
    }
    const auto sample=[&](std::size_t i){
        if(boundary_sampler)return boundary_sampler->sample_linear(i);
        const auto x=i%target.nx,y=(i/target.nx)%target.ny,z=i/(target.nx*target.ny);
        return sample_material_volume(host,source,x,y,z,target);
    };
    const bool native=!boundary_grid&&source.nx==target.nx&&source.ny==target.ny&&source.nz==target.nz;
    upload_material_channel(resource_,gl_bytes_,count,sample,native?host:nullptr);
}
void CudaInterop::clear_scalar_wave(std::size_t samples){
    if(!preserve_contents_||!samples)throw std::invalid_argument("Invalid scalar clear request");
    ScalarMapping mapped(resource_,samples,gl_bytes_);scalar_clear<<<256,256>>>(mapped.values,samples);check(cudaGetLastError(),"clear scalar wave channel");mapped.finish();
}
float CudaInterop::probe_scalar_point(const cuda::DeviceElasticWavefieldConstView& field,int component,int x,int y,int z){
    const auto shape=render_grid(field);if(!preserve_contents_||component<0||component>4||x<0||y<0||z<0||x>=shape.nx||y>=shape.ny||z>=shape.nz||gl_bytes_<12)
        throw std::invalid_argument("Invalid scalar hover probe");
    const auto samples=(gl_bytes_-sizeof(unsigned int))/sizeof(float2);ScalarMapping mapped(resource_,samples,gl_bytes_);auto* result=reinterpret_cast<float*>(mapped.status(samples));
    scalar_probe<<<1,1>>>(shape,render_fields(field),component,x,y,z,result);check(cudaGetLastError(),"probe displayed wave component");float value=0;
    check(cudaMemcpy(&value,result,sizeof(value),cudaMemcpyDeviceToHost),"read one scalar probe");mapped.finish();
    if(!std::isfinite(value))throw std::runtime_error("Nonfinite displayed wave sample");return value;
}
WavefieldFiniteCheck::~WavefieldFiniteCheck(){if(result_)cudaFree(result_);}
WavefieldFiniteResult WavefieldFiniteCheck::check(const cuda::DeviceElasticWavefieldConstView& field,int quantity){
    if(quantity!=3&&quantity!=4)throw std::invalid_argument("Finite check quantity must be velocity magnitude or pressure");
    const auto shape=render_volume_grid(field,true);
    if(!result_)cuda::check(cudaMalloc(&result_,4*sizeof(unsigned int)),"allocate independent finite diagnostic");
    cuda::check(cudaMemsetAsync(result_,0,4*sizeof(unsigned int),0),"clear independent finite diagnostic");
    check_wavefield_finite<<<256,256>>>(shape,render_fields(field),quantity,result_);
    cuda::check_last_launch("independent finite diagnostic launch");
    std::array<unsigned int,4> result{};
    // This small read waits only for the diagnostic; it never maps a GL resource.
    cuda::check(cudaMemcpy(result.data(),result_,sizeof(result),cudaMemcpyDeviceToHost),"read independent finite diagnostic");
    ++checks_;
    return {result[0]==0,{int(result[1]),int(result[2]),int(result[3])}};
}
std::vector<float> extract_scientific_slice(const cuda::DeviceElasticWavefieldConstView& field,int component,int axis,int layer){
    if(component<0||component>4||axis<0||axis>2)throw std::invalid_argument("Invalid scientific slice component/plane");
    const auto g=render_grid(field);const int normal=axis==0?g.nz:axis==1?g.ny:g.nx;
    if(layer<0||layer>=normal)throw std::out_of_range("Scientific slice layer outside physical grid");
    const int width=axis==2?g.ny:g.nx,height=axis==0?g.ny:g.nz;
    const auto count=std::size_t(width)*height;
    if(count>std::numeric_limits<std::size_t>::max()/sizeof(float))throw std::length_error("Scientific slice size overflow");
    struct Buffer {float* data=nullptr;~Buffer(){if(data)cudaFree(data);}} output;
    check(cudaMalloc(reinterpret_cast<void**>(&output.data),count*sizeof(float)),"allocate scientific slice");
    scientific_slice<<<unsigned(std::min<std::size_t>((count+255)/256,65535)),256>>>(g,render_fields(field),component,axis,layer,width,height,output.data);
    check(cudaGetLastError(),"extract scientific slice");std::vector<float> host(count);
    check(cudaMemcpy(host.data(),output.data,count*sizeof(float),cudaMemcpyDeviceToHost),"download scientific slice");return host;
}
} // namespace wave3d
