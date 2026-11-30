#include "test_cuda.cuh"
#include "SolverCells3D.h"
#include <array>
#include <chrono>
#include <memory>

namespace matched_dispersion {
namespace {
// Match the production V2 launcher's call into Cells3D. Test-owned periodic
// halos replace all boundary processing; the difference operator and elastic
// updates are read directly from the unmodified reference implementation.
__global__ void v2_velocity(Seis3D::GPUSimData3D fields,Seis3D::SimulationContext3D context){
    const std::size_t cells=std::size_t(context.nx3D)*context.ny3D*context.nz3D;
    for(std::size_t i=std::size_t(blockIdx.x)*blockDim.x+threadIdx.x;i<cells;i+=std::size_t(blockDim.x)*gridDim.x){
        const int x=int(i%context.nx3D)+context.ox3D;
        const int y=int((i/context.nx3D)%context.ny3D)+context.oy3D;
        const int z=int(i/(std::size_t(context.nx3D)*context.ny3D))+context.oz3D;
        Seis3D::Cells3D::velocityKernel3D(fields,context,x,y,z);
    }
}
__global__ void v2_stress(Seis3D::GPUSimData3D fields,Seis3D::SimulationContext3D context){
    const std::size_t cells=std::size_t(context.nx3D)*context.ny3D*context.nz3D;
    for(std::size_t i=std::size_t(blockIdx.x)*blockDim.x+threadIdx.x;i<cells;i+=std::size_t(blockDim.x)*gridDim.x){
        const int x=int(i%context.nx3D)+context.ox3D;
        const int y=int((i/context.nx3D)%context.ny3D)+context.oy3D;
        const int z=int(i/(std::size_t(context.nx3D)*context.ny3D))+context.oz3D;
        Seis3D::Cells3D::stressKernel3D(fields,context,x,y,z);
    }
}
} // namespace

Result run_v2(const Spec& spec,const std::vector<float>& source){
    if(spec.nx<=0||spec.ny<=0||spec.nz<=0||spec.steps<=0||
       !std::isfinite(spec.spacing)||spec.spacing<=0||!std::isfinite(spec.dt)||spec.dt<=0)
        throw std::invalid_argument("Invalid V2 dispersion comparison dimensions or clock");
    const Layout layout{spec.nx,spec.ny,spec.nz,4};
    const auto cells=layout.cells();
    std::array<std::unique_ptr<Buffer<float>>,9> field_storage;
    Fields shared_fields;std::size_t device_bytes=0;
    for(int i=0;i<9;++i){
        field_storage[i]=std::make_unique<Buffer<float>>(cells);
        shared_fields.p[i]=field_storage[i]->get();device_bytes+=field_storage[i]->bytes();
    }
    Buffer<float> lambda(cells),mu(cells),buoyancy(cells);
    lambda.upload(std::vector<float>(cells,spec.lambda()));
    mu.upload(std::vector<float>(cells,spec.mu()));
    buoyancy.upload(std::vector<float>(cells,spec.buoyancy()));
    Buffer<unsigned int> statistics(5);
    device_bytes+=lambda.bytes()+mu.bytes()+buoyancy.bytes()+statistics.bytes();

    Seis3D::SimulationContext3D context;
    context.nx3D=spec.nx;context.ny3D=spec.ny;context.nz3D=spec.nz;
    context.gx3D=layout.ax();context.gy3D=layout.ay();context.gz3D=layout.az();
    context.ox3D=context.oy3D=context.oz3D=layout.halo;context.cells3D=cells;
    context.spacing3D=float(spec.spacing);context.dt3D=float(spec.dt);
    context.vp3D=spec.vp;context.vs3D=spec.vs;context.density3D=spec.density;
    context.frequency3D=float(spec.frequency);context.maxVp3D=spec.vp;
    context.freeSurface3D=false;
    // Cells3D checks this flag only to bypass CPML. We never call V2's slip
    // wall functions: both solvers use the same test-owned periodic halos.
    context.reflecting3D=true;context.pml3D=0;
    Seis3D::GPUSimData3D fields;
    for(int i=0;i<7;++i)fields.field3D[i]=shared_fields.p[i];
    fields.field3D[7]=shared_fields.p[8]; // V2: Syz before Sxz.
    fields.field3D[8]=shared_fields.p[7];
    fields.lambda3D=lambda.get();fields.mu3D=mu.get();
    fields.inverseDensity3D=buoyancy.get();fields.viewStatistics3D=statistics.get();

    SharedRun run(layout,spec,source);run.bind(shared_fields);
    const auto physical_cells=std::size_t(spec.nx)*spec.ny*spec.nz;
    const unsigned blocks=unsigned((std::min)(std::size_t(65535),(physical_cells+255)/256));
    check(cudaDeviceSynchronize(),"synchronize V2 comparison preparation");
    const auto started=std::chrono::steady_clock::now();
    for(int step=0;step<spec.steps;++step){
        run.inject(step);run.periodic(3,6);
        v2_velocity<<<blocks,256>>>(fields,context);check(cudaGetLastError(),"advance V2 production velocities");
        run.periodic(0,3);run.sample(step);
        v2_stress<<<blocks,256>>>(fields,context);check(cudaGetLastError(),"advance V2 production stresses");
    }
    check(cudaDeviceSynchronize(),"finish V2 dispersion comparison");
    const double seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
    const auto diagnostic=statistics.download();
    if(diagnostic[1])throw std::runtime_error("V2 production kernel reported a non-finite field");
    // V2's trailing stress update belongs to the next half stage. The shared
    // records compare only the aligned v_(n+1) samples, never unequal stresses.
    return run.finish(seconds,device_bytes);
}
} // namespace matched_dispersion
