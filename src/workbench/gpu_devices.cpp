#include "gpu_partition.hpp"
#ifdef WAVE3D_ENABLE_CUDA
#include <cuda_runtime_api.h>
#endif
namespace workbench {
std::vector<PlanningDevice> query_planning_devices(){
    std::vector<PlanningDevice> result;
#ifdef WAVE3D_ENABLE_CUDA
    int previous=0,count=0;if(cudaGetDevice(&previous)!=cudaSuccess||cudaGetDeviceCount(&count)!=cudaSuccess)return result;
    struct Restore {int device;~Restore(){(void)cudaSetDevice(device);}} restore{previous};
    for(int i=0;i<count;++i){PlanningDevice d;d.ordinal=i;cudaDeviceProp p{};auto status=cudaGetDeviceProperties(&p,i);if(status!=cudaSuccess)continue;
        std::ostringstream id;id<<"GPU-"<<std::hex<<std::setfill('0');for(unsigned char b:p.uuid.bytes)id<<std::setw(2)<<unsigned(b);d.id=id.str();d.name=p.name;
        char pci[64]{};(void)cudaDeviceGetPCIBusId(pci,sizeof(pci),i);d.pci=pci;d.total=p.totalGlobalMem;d.gl_compatible=i==previous;
        status=cudaSetDevice(i);std::size_t free=0,total=0;if(status==cudaSuccess)status=cudaMemGetInfo(&free,&total);if(status!=cudaSuccess)d.error=cudaGetErrorString(status);else{d.available=free;d.total=total;}result.push_back(d);}
    for(auto& a:result)for(const auto& b:result)if(a.ordinal!=b.ordinal){int yes=0;if(cudaDeviceCanAccessPeer(&yes,a.ordinal,b.ordinal)==cudaSuccess&&yes)a.peer_ids.push_back(b.id);}
#endif
    return result;
}
}
