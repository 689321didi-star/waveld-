#pragma once
#include "experiment.hpp"
#include <cuda_runtime.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>

namespace matched_dispersion {
inline void check(cudaError_t status,const char* operation){
    if(status!=cudaSuccess)throw std::runtime_error(std::string(operation)+": "+cudaGetErrorString(status));
}
template<class T>class Buffer {
    T* data_=nullptr;std::size_t count_=0;
public:
    explicit Buffer(std::size_t count):count_(count){check(cudaMalloc(reinterpret_cast<void**>(&data_),count*sizeof(T)),"allocate comparison buffer");
        try{check(cudaMemset(data_,0,count*sizeof(T)),"clear comparison buffer");}catch(...){cudaFree(data_);throw;}}
    ~Buffer(){cudaFree(data_);}
    Buffer(const Buffer&)=delete;Buffer& operator=(const Buffer&)=delete;
    T* get()const{return data_;}
    std::size_t bytes()const{return count_*sizeof(T);}
    void upload(const std::vector<T>& values){if(values.size()!=count_)throw std::runtime_error("comparison upload dimensions");
        check(cudaMemcpy(data_,values.data(),bytes(),cudaMemcpyHostToDevice),"upload comparison data");}
    std::vector<T> download()const{std::vector<T> values(count_);check(cudaMemcpy(values.data(),data_,bytes(),cudaMemcpyDeviceToHost),"download comparison data");return values;}
};
static __global__ void periodic_halos(Fields fields,int nx,int ny,int nz,int halo,int first,int count){
    const int ax=nx+2*halo,ay=ny+2*halo,az=nz+2*halo;
    const std::size_t cells=std::size_t(ax)*ay*az;
    for(std::size_t work=std::size_t(blockIdx.x)*blockDim.x+threadIdx.x;work<cells*count;work+=std::size_t(blockDim.x)*gridDim.x){
        const auto i=work%cells;const int field=first+int(work/cells);
        const int x=int(i%ax),y=int((i/ax)%ay),z=int(i/(std::size_t(ax)*ay));
        if(x>=halo&&x<halo+nx&&y>=halo&&y<halo+ny&&z>=halo&&z<halo+nz)continue;
        const int px=((x-halo)%nx+nx)%nx+halo,py=((y-halo)%ny+ny)%ny+halo,pz=((z-halo)%nz+nz)%nz+halo;
        // The source is always a physical cell, never another ghost: no
        // ordering or corner races even when a transverse period is short.
        fields.p[field][i]=fields.p[field][std::size_t(px)+std::size_t(ax)*(py+std::size_t(ay)*pz)];
    }
}
static __global__ void plane_source(Fields fields,int ax,int ay,int ny,int nz,int halo,int source_x,
                                    const float* source,int step,bool shear){
    for(int q=int(blockIdx.x*blockDim.x+threadIdx.x);q<ny*nz;q+=int(blockDim.x*gridDim.x)){
        const auto i=std::size_t(source_x+halo)+std::size_t(ax)*(q%ny+halo+std::size_t(ay)*(q/ny+halo));
        const float increment=source[step];
        if(shear)fields.p[6][i]+=increment;
        else{fields.p[3][i]+=increment;fields.p[4][i]+=increment;fields.p[5][i]+=increment;}
    }
}
static __global__ void receivers(Fields fields,int ax,int ay,int halo,int r0,int r1,int r2,bool shear,int step,float* record){
    const int r=int(threadIdx.x);if(r>=3)return;const int x=r==0?r0:r==1?r1:r2;
    const auto i=std::size_t(x+halo)+std::size_t(ax)*(halo+std::size_t(ay)*halo);
    const std::size_t stride=shear?std::size_t(ax):1;const float* field=fields.p[shear?1:0];
    record[step*3+r]=float(.5*(double(field[i])+double(field[i-stride])));
}
class SharedRun {
    Layout layout_;const Spec& spec_;Fields fields_{};
    Buffer<float> source_,record_;
public:
    SharedRun(Layout layout,const Spec& spec,const std::vector<float>& source):layout_(layout),spec_(spec),source_(source.size()),record_(std::size_t(spec.steps)*3){
        if(source.size()!=std::size_t(spec.steps))throw std::runtime_error("source length differs from record clock");
        source_.upload(source);const auto copied=source_.download();
        if(std::memcmp(copied.data(),source.data(),source.size()*sizeof(float)))throw std::runtime_error("source upload changed float bits");
    }
    void bind(Fields fields){fields_=fields;}
    void periodic(int first,int count){periodic_halos<<<256,256>>>(fields_,layout_.nx,layout_.ny,layout_.nz,layout_.halo,first,count);check(cudaGetLastError(),"fill periodic test halos");}
    void inject(int step){plane_source<<<1,128>>>(fields_,layout_.ax(),layout_.ay(),layout_.ny,layout_.nz,layout_.halo,spec_.source_x,source_.get(),step,spec_.shear);check(cudaGetLastError(),"inject common plane source");}
    void sample(int step){receivers<<<1,32>>>(fields_,layout_.ax(),layout_.ay(),layout_.halo,spec_.receiver_x[0],spec_.receiver_x[1],spec_.receiver_x[2],spec_.shear,step,record_.get());check(cudaGetLastError(),"sample common receiver lattice");}
    std::size_t bytes()const{return source_.bytes()+record_.bytes();}
    Result finish(double seconds,std::size_t device_bytes){
        Result result;result.seconds=seconds;result.device_bytes=device_bytes+bytes();result.samples=record_.download();
        float peak=0;for(float value:result.samples){if(!std::isfinite(value))throw std::runtime_error("non-finite receiver trace");peak=std::max(peak,std::abs(value));}
        if(!(peak>0))throw std::runtime_error("comparison produced zero receiver traces");
        std::vector<float> volume(layout_.cells());
        const auto row=[&](int y,int z){return std::size_t(layout_.halo)+std::size_t(layout_.ax())*(y+std::size_t(layout_.ay())*z);};
        for(int f=0;f<9;++f){
            check(cudaMemcpy(volume.data(),fields_.p[f],volume.size()*sizeof(float),cudaMemcpyDeviceToHost),"read periodic plane field");
            const float* first=volume.data()+row(layout_.halo,layout_.halo);
            for(int x=0;x<layout_.nx;++x)if(!std::isfinite(first[x]))throw std::runtime_error("non-finite periodic plane field");
            for(int z=0;z<layout_.nz;++z)for(int y=0;y<layout_.ny;++y)
                if(std::memcmp(first,volume.data()+row(y+layout_.halo,z+layout_.halo),std::size_t(layout_.nx)*sizeof(float)))
                    throw std::runtime_error("a periodic plane lost transverse uniformity");
        }
        result.planar_exact=true;return result;
    }
};
} // namespace matched_dispersion
