// Included twice to exercise the optimized and independently compiled old core.
CaseResult CASE_FUNCTION(bool free_top, bool heterogeneous, bool asymmetric,
                         std::size_t steps = 521, bool disable_axis = false, bool use_session = false) {
    namespace n = SOLVER_NAMESPACE;
    n::Grid3D grid{20, 18, 16, 8.0f, 9.0f, 10.0f, 6,
        {4, asymmetric ? 7u : 4u}, {asymmetric ? 5u : 4u, 4},
        {free_top ? 0u : 4u, asymmetric ? 6u : 4u}};
    n::PhysicalModel model;
    model.grid = grid;
    model.vp_m_s.resize(grid.physical_cell_count());
    model.vs_m_s.resize(model.vp_m_s.size());
    model.density_kg_m3.resize(model.vp_m_s.size());
    for (std::size_t i = 0; i < model.vp_m_s.size(); ++i) {
        const float f = heterogeneous ? float((i * 17 + i / 19) % 31) : 0.0f;
        model.vp_m_s[i] = 2400.0f + 9.0f * f;
        model.vs_m_s[i] = 1200.0f + 3.0f * f;
        model.density_kg_m3[i] = 2100.0f + 5.0f * f;
    }
    const auto coefficients = n::prepare_elastic_coefficients(model);
    const auto source = n::prepare_moment_tensor_source_stencils(grid,
        n::prepare_moment_tensor_source(grid, {66.3, 55.2, 48.7}, 0.0,
            {1.0e9, -0.4e9, 0.8e9, 0.2e9, -0.3e9, 0.1e9}, {35.0, 0.012, 1.0}));
    const auto receivers = n::prepare_receiver_stencils(grid,
        n::prepare_receiver_set(grid, {{18.3, 20.4, 16.5}, {67.1, 55.2, 48.7}, {139.1, 121.3, 110.2}}));
    const auto profile = n::prepare_cpml_profile(grid,
        {0.0002, 2700.0, 35.0, 1e-3, 2.0, 1.7,
            {!asymmetric && !disable_axis, !disable_axis, true, true, !free_top, true}});
    n::cuda::DeviceElasticCoefficients device_coefficients(coefficients);
    n::cuda::DeviceElasticWavefield wavefield(grid);
    n::ElasticWavefield initial(grid);
    const std::array<std::vector<float>*, 9> initial_fields{
        &initial.vx_m_s, &initial.vy_m_s, &initial.vz_m_s,
        &initial.sxx_pa, &initial.syy_pa, &initial.szz_pa,
        &initial.sxy_pa, &initial.sxz_pa, &initial.syz_pa};
    // Seed the whole allocation so CPML faces/corners are exercised immediately.
    for (std::size_t c = 0; c < initial_fields.size(); ++c)
        for (std::size_t i = 0; i < initial_fields[c]->size(); ++i)
            (*initial_fields[c])[i] = use_session ? 0.0f
                : float(int((i * 29 + c * 13) % 101) - 50) * (c < 3 ? 1e-7f : 0.01f);
    wavefield.upload(initial);
    n::cuda::DeviceMomentTensorSource device_source(source);
    n::cuda::DeviceReceiverSet device_receivers(receivers);
    n::cuda::DeviceReceiverTraces traces(3, steps, 0.0002);
    n::cuda::DeviceCpmlProfile device_profile(profile);
#ifdef OPTIMIZED_CASE
    n::cuda::DeviceCpmlState cpml(profile);
#else
    n::cuda::DeviceCpmlState cpml(grid);
#endif
    std::optional<n::cuda::DeviceTractionFreeSurface> surface;
    if (free_top) surface.emplace(n::prepare_traction_free_surface(grid));
#ifdef OPTIMIZED_CASE
    std::unique_ptr<n::cuda::CudaForwardSession> session;
    if (use_session) {
        std::optional<n::TractionFreeSurface> host_surface;
        if (free_top) host_surface = n::prepare_traction_free_surface(grid);
        session = std::make_unique<n::cuda::CudaForwardSession>(coefficients, source, receivers,
            profile, host_surface, steps);
    }
#endif
    CaseResult result;
    result.coefficient_bytes = device_coefficients.bytes();
    result.cpml_bytes = cpml.bytes();
    result.trace_bytes = traces.bytes();
    for (std::size_t step = 0; step < steps; ++step) {
#ifdef OPTIMIZED_CASE
        if (session) (void)session->advance(1);
        else
#endif
        if (surface) n::cuda::advance_elastic_free_surface_step(wavefield, device_coefficients,
            device_source, device_receivers, traces, device_profile, cpml, *surface, step);
        else n::cuda::advance_elastic_cpml_step(wavefield, device_coefficients,
            device_source, device_receivers, traces, device_profile, cpml, step);
        if (step == 0 || step == 16 || step == 258 || step == steps - 1) {
            n::cuda::synchronize();
#ifdef OPTIMIZED_CASE
            if (session) session->download_wavefield(initial); else
#endif
                wavefield.download(initial);
            for (const auto* field : initial_fields)
                result.values.insert(result.values.end(), field->begin(), field->end());
            n::CpmlState host_cpml(grid);
#ifdef OPTIMIZED_CASE
            if (session) session->download_cpml_state(host_cpml); else
#endif
                cpml.download(host_cpml);
            for (const auto& field : host_cpml.fields)
                result.values.insert(result.values.end(), field.begin(), field.end());
        }
    }
    std::vector<float> vx(3 * steps), vy(vx.size()), vz(vx.size());
#ifdef OPTIMIZED_CASE
    if (session) session->download_receiver_traces(vx, vy, vz); else
#endif
        traces.download(vx, vy, vz);
    for (const auto* trace : {&vx, &vy, &vz})
        result.values.insert(result.values.end(), trace->begin(), trace->end());
    return result;
}
