// Included twice. These tiny whole-allocation fixtures isolate launch tails,
// complete-stencil guards and signed-zero behavior without source geometry.
EdgeCaseResult EDGE_CASE_FUNCTION(const std::array<std::size_t,3>& physical,bool free_top) {
    namespace n=SOLVER_NAMESPACE;
    const n::Grid3D grid{physical[0],physical[1],physical[2],8.f,9.f,10.f,6,
        {1,1},{1,1},{free_top?0u:1u,1}};
    n::PhysicalModel model;model.grid=grid;model.vp_m_s.resize(grid.physical_cell_count());
    model.vs_m_s.resize(model.vp_m_s.size());model.density_kg_m3.resize(model.vp_m_s.size());
    for(std::size_t i=0;i<model.vp_m_s.size();++i){const float variation=float((i*17+i/19)%31);
        model.vp_m_s[i]=2400+9*variation;model.vs_m_s[i]=1200+3*variation;model.density_kg_m3[i]=2100+5*variation;}
    const auto coefficients=n::prepare_elastic_coefficients(model);
    const auto profile=n::prepare_cpml_profile(grid,{.0002,2700,35,1e-3,2,1.7,{true,true,true,true,!free_top,true}});
    n::ElasticWavefield host(grid);const std::array<std::vector<float>*,9> fields{
        &host.vx_m_s,&host.vy_m_s,&host.vz_m_s,&host.sxx_pa,&host.syy_pa,&host.szz_pa,&host.sxy_pa,&host.sxz_pa,&host.syz_pa};
    EdgeCaseResult result;result.cells=grid.allocated_cell_count();result.plane_cells=grid.allocated_nx()*grid.allocated_ny();
    for(std::size_t component=0;component<fields.size();++component)for(std::size_t i=0;i<result.cells;++i){
        const auto selector=(i+component*3)%11;float value=0;
        if(selector<2){const std::uint32_t pattern=selector?0x80000000u:0u;std::memcpy(&value,&pattern,sizeof(value));
            if(selector)++result.negative_zeros;else ++result.positive_zeros;}
        else value=float(int((i*29+component*13)%101)-50)*(component<3?1e-7f:.01f);
        // All halos receive the same nonzero/explicit +/-0 pattern as the
        // interior, exposing accidental writes into skipped stencil cells.
        (*fields[component])[i]=value;
    }
    n::cuda::DeviceElasticCoefficients device_coefficients(coefficients);n::cuda::DeviceElasticWavefield device(grid);device.upload(host);
    n::cuda::DeviceCpmlProfile device_profile(profile);
#ifdef OPTIMIZED_EDGE_CASE
    n::cuda::DeviceCpmlState state(profile);
#else
    n::cuda::DeviceCpmlState state(grid);
#endif
    std::optional<n::cuda::DeviceTractionFreeSurface> surface;if(free_top)surface.emplace(n::prepare_traction_free_surface(grid));
    n::CpmlState host_cpml(grid);result.values.reserve(result.cells*27*3);
    for(int step=0;step<3;++step){
        n::cuda::update_elastic_stresses_cpml(device,device_coefficients,device_profile,state);
        if(surface)n::cuda::apply_traction_free_stresses(device,*surface);
        n::cuda::update_elastic_velocities_cpml(device,device_coefficients,device_profile,state);
        if(surface)n::cuda::apply_traction_free_velocities(device,*surface);
        n::cuda::synchronize();device.download(host);state.download(host_cpml);
        for(const auto* field:fields)result.values.insert(result.values.end(),field->begin(),field->end());
        for(const auto& field:host_cpml.fields)result.values.insert(result.values.end(),field.begin(),field.end());
    }
    return result;
}
