#include "wave3d/cuda/tri_session.hpp"

#include "wave3d/core/compact_cpml.hpp"
#include "wave3d/numerics/elastic_validation.hpp"

#include <algorithm>
#include <chrono>

namespace wave3d::cuda {
namespace {
constexpr std::size_t maximum_nodes = 64ull * 1024 * 1024;
constexpr std::size_t reserve_bytes = 512ull * 1024 * 1024;
constexpr std::size_t maximum_receivers = 4096;

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

class DeviceScope {
public:
    explicit DeviceScope(int request) {
        check(cudaGetDevice(&previous_), "query current CUDA device");
        selected_ = request < 0 ? previous_ : request;
        if (selected_ != previous_) check(cudaSetDevice(selected_), "select TRI CUDA device");
    }
    ~DeviceScope() { if (selected_ != previous_) (void)cudaSetDevice(previous_); }
    int id() const noexcept { return selected_; }
private:
    int previous_{}, selected_{};
};

class Event {
public:
    Event() { check(cudaEventCreate(&event), "create TRI profiling event"); }
    ~Event() { (void)cudaEventDestroy(event); }
    Event(const Event&) = delete;
    Event& operator=(const Event&) = delete;
    void mark() const { check(cudaEventRecord(event, nullptr), "record TRI profiling event"); }
    double seconds_to(const Event& end) const {
        float elapsed = 0;
        check(cudaEventElapsedTime(&elapsed, event, end.event), "read TRI GPU timing");
        return elapsed * .001;
    }
    cudaEvent_t event{};
};

struct FrameEvents {
    Event start, propagated, injected, modes, imaged;
};

void check_grid(const Grid3D& g) {
    require_valid_grid_geometry(g);
    require(g.nx >= 12 && g.ny >= 12 && g.nz >= 12 && g.halo >= g.radius(),
            "TRI needs at least 12 nodes per axis and halo >= the spatial radius");
    require(g.dx_m == g.dy_m && g.dx_m == g.dz_m, "TRI requires equal XYZ grid spacing");
    for (const auto b : {g.x_boundary, g.y_boundary, g.z_boundary})
        require(b.lower_absorbing >= 1 && b.upper_absorbing >= 1 &&
                b.lower_absorbing <= 64 && b.upper_absorbing <= 64,
                "TRI requires six-face CPML (1..64 cells per face); free surfaces are unsupported");
    require(g.allocated_cell_count() <= maximum_nodes, "TRI allocated grid exceeds 64 Mi points");
}

std::size_t propagation_storage(const Grid3D& g, std::size_t receivers, std::size_t samples,
                                TriStage stage, std::size_t coefficient_bytes) {
    std::size_t result = coefficient_bytes;
    const auto add = [&](std::size_t count, std::size_t bytes) {
        result = detail::checked_size_add(result,
            detail::checked_size_product(count, bytes, "TRI memory overflow"), "TRI memory overflow");
    };
    add(g.allocated_cell_count(), 9 * sizeof(float));
    for (int axis = 0; axis < 3; ++axis)
        add(make_cpml_slab_layout(g, axis, true, true).cells, 6 * sizeof(float));
    for (const auto extent : {g.allocated_nx(), g.allocated_ny(), g.allocated_nz()})
        add(extent, 6 * sizeof(float));
    add(receivers, 24 * (sizeof(std::size_t) + sizeof(double)));
    const auto stored_samples = stage == TriStage::Forward ? std::min<std::size_t>(samples, 256) : samples;
    add(detail::checked_size_product(receivers, stored_samples, "TRI trace memory overflow"),
        3 * sizeof(float));
    if (stage == TriStage::Forward) add(48, sizeof(std::size_t) + sizeof(double));
    return result;
}
} // namespace

void require_tri_record(const TriRecordView& record, const Grid3D& grid, double dt) {
    require(record.complete_native_end_velocity,
            "TRI requires a complete native uniform END Vx/Vy/Vz velocity record in m/s");
    require(same_grid_geometry(record.grid, grid), "TRI record grid/order/CPML differs from the reverse model");
    require(std::isfinite(dt) && dt > 0 && record.interval_s == dt && record.first_time_s == dt,
            "TRI native record interval and first time must both equal the solver dt");
    require(record.samples > 0 && !record.receivers.empty() &&
            record.receivers.size() <= maximum_receivers, "TRI record has invalid dimensions");
    const auto stride = record.stride ? record.stride : record.samples;
    require(stride >= record.samples, "TRI record stride is smaller than the sample count");
    const auto size = detail::checked_size_add(
        detail::checked_size_product(record.receivers.size() - 1, stride, "TRI record stride overflow"),
        record.samples, "TRI record stride overflow");
    for (const auto* component : record.velocities) {
        require(component && (record.stride ? component->size() >= size : component->size() == size),
                "TRI record component length does not match receiver geometry and clock");
        for (std::size_t r = 0; r < record.receivers.size(); ++r) {
            const auto* row = component->data() + r * stride;
            require(std::all_of(row, row + record.samples, [](float x) { return std::isfinite(x); }),
                    "TRI record contains NaN or Inf");
        }
    }
}

static TriPlan make_plan(const PhysicalModel& model, const std::vector<PhysicalPoint3D>& positions,
                         std::size_t samples, const TriConfig& config, TriStage stage,
                         ElasticCoefficients* retained) {
    const auto& g = model.grid;
    check_grid(g);
    const auto extrema = physical_model_extrema(model);
    require(!positions.empty() && positions.size() <= maximum_receivers, "TRI requires 1..4096 receivers");
    (void)prepare_receiver_stencils(g, prepare_receiver_set(g, positions));
    require(samples > 0 && samples <= DeviceTriImages::invalid_step &&
            std::isfinite(double(samples) * config.dt_s), "Invalid TRI sample count or end time");
    require(std::isfinite(config.dt_s) && config.dt_s > 0, "TRI dt must be finite and positive");
    require(std::isfinite(config.cpml_frequency_hz) && config.cpml_frequency_hz > 0,
            "TRI requires a positive CPML profile frequency");
    require(config.device >= -1, "Invalid TRI CUDA device");
    TriPlan plan;
    plan.grid = g;
    plan.samples = samples;
    plan.dt_s = config.dt_s;
    plan.max_vp_m_s = extrema.maximum.vp_m_s;
    plan.min_vs_m_s = extrema.minimum.vs_m_s;
    plan.cfl_limit_s = elastic_cfl_dt_limit_s(g, plan.max_vp_m_s, config.cfl_safety);
    require(config.dt_s <= plan.cfl_limit_s, "TRI dt exceeds the selected model/order CFL limit");
    if (config.design_frequency_hz) {
        const auto f = *config.design_frequency_hz;
        require(std::isfinite(f) && f > 0, "Invalid TRI design frequency");
        const auto ppw = plan.min_vs_m_s / (f * g.dx_m);
        require(ppw >= minimum_design_points_per_wavelength,
                "TRI design band has fewer than five points per shear wavelength");
        require(1.0 / (f * config.dt_s) >= minimum_design_time_samples_per_period,
                "TRI design band has fewer than twenty time samples per period");
        plan.min_shear_points_per_wavelength = ppw;
    }
    plan.steps = samples;
    if (stage == TriStage::Reverse) {
        require(std::any_of(config.conditions.begin(), config.conditions.end(), [](bool on) { return on; }),
                "TRI needs at least one enabled imaging condition");
        plan.steps = config.steps ? config.steps : samples;
        require(plan.steps <= DeviceTriImages::invalid_step && (plan.steps <= samples || config.allow_tail) &&
                std::isfinite(double(plan.steps) * config.dt_s),
                "Invalid TRI reverse count or unapproved undriven tail");
        plan.image_begin = config.image_begin;
        plan.image_end = config.image_end.value_or(std::min(samples, plan.steps));
        require(plan.image_begin < plan.image_end && plan.image_end <= plan.steps,
                "TRI imaging window must be a nonempty half-open interval within reverse steps");
        plan.imaging_bytes = DeviceTriImages::storage_bytes(g, config.conditions);
    }
    auto coefficients = prepare_elastic_coefficients(model);
    const auto coefficient_bytes = DeviceElasticCoefficients::storage_bytes(coefficients);
    plan.required_bytes = detail::checked_size_add(
        propagation_storage(g, positions.size(), samples, stage, coefficient_bytes),
        plan.imaging_bytes, "TRI memory overflow");
    const DeviceScope device(config.device);
    plan.device = device.id();
    cudaDeviceProp properties{};
    check(cudaGetDeviceProperties(&properties, plan.device), "query TRI CUDA device properties");
    plan.device_name = properties.name;
    check(cudaMemGetInfo(&plan.free_bytes, &plan.total_bytes), "preflight TRI CUDA memory");
    if (plan.free_bytes < reserve_bytes || plan.required_bytes > plan.free_bytes - reserve_bytes) {
        throw std::length_error("TRI requires " + std::to_string(plan.required_bytes) +
            " device bytes plus a 512 MiB runtime reserve; available " + std::to_string(plan.free_bytes));
    }
    if (retained) *retained = std::move(coefficients);
    return plan;
}

TriPlan preflight_tri(const PhysicalModel& model, const std::vector<PhysicalPoint3D>& positions,
                      std::size_t samples, const TriConfig& config, TriStage stage) {
    return make_plan(model, positions, samples, config, stage, nullptr);
}

struct TriSession::Resources {
    ReceiverPropagation reverse;
    DeviceTriImages images;
    Resources(const ElasticCoefficients& coefficients, const CpmlProfile& cpml,
              const PreparedReceiverSet& receivers, const TriRecordView& record,
              const TriConfig& config)
        : reverse(coefficients, cpml, receivers, record.velocities, record.samples, record.stride),
          images(coefficients.grid, config.conditions) {}
};

TriSession::TriSession() = default;
TriSession::~TriSession() { release(); }

void TriSession::initialize(const PhysicalModel& model, const TriRecordView& record,
                            const TriConfig& config) {
    reset();
    try {
        require_tri_record(record, model.grid, config.dt_s);
        ElasticCoefficients coefficients;
        plan_ = make_plan(model, record.receivers, record.samples, config, TriStage::Reverse, &coefficients);
        const DeviceScope device(plan_.device);
        const auto cpml = prepare_cpml_profile(plan_.grid,
            {plan_.dt_s, plan_.max_vp_m_s, config.cpml_frequency_hz, 1e-3, 2., 1., {}});
        const auto receivers = prepare_receiver_stencils(plan_.grid, prepare_receiver_set(plan_.grid, record.receivers));
        resources_ = std::make_unique<Resources>(coefficients, cpml, receivers, record, config);
        synchronize();
        status_.owned_device_bytes = resources_->reverse.owned_device_bytes() + resources_->images.owned_device_bytes();
        if (status_.owned_device_bytes != plan_.required_bytes)
            throw std::logic_error("TRI preflight and device allocation disagree");
        profile_ = config.profile;
        status_.total = plan_.steps;
        status_.state = TriState::Ready;
    } catch (const std::exception& error) {
        release();
        status_.state = TriState::Failed;
        status_.error = error.what();
        throw;
    }
}

void TriSession::advance(std::size_t steps) {
    if (status_.state != TriState::Ready && status_.state != TriState::Paused)
        throw std::logic_error("TRI session is not ready or paused");
    require(steps > 0, "TRI batch must contain at least one step");
    const auto count = std::min(steps, plan_.steps - status_.processed);
    const auto start = std::chrono::steady_clock::now();
    status_.state = TriState::Running;
    try {
        const DeviceScope device(plan_.device);
        std::vector<FrameEvents> events(profile_ ? count : 0);
        auto imaged = status_.imaged_frames;
        ReverseFrame last{};
        for (std::size_t i = 0; i < count; ++i) {
            const auto* timing = profile_ ? &events[i] : nullptr;
            if (timing) timing->start.mark();
            last = resources_->reverse.advance_frame(timing ? timing->propagated.event : nullptr);
            if (timing) timing->injected.mark();
            if (last.step >= plan_.image_begin && last.step < plan_.image_end) {
                resources_->images.update(resources_->reverse.wavefield().const_view(),
                    static_cast<std::uint32_t>(last.step), plan_.dt_s, timing ? timing->modes.event : nullptr);
                ++imaged;
            } else if (timing) timing->modes.mark();
            if (timing) timing->imaged.mark();
        }
        synchronize();
        resources_->images.require_finite();
        for (const auto& e : events) {
            status_.timing.propagation_s += e.start.seconds_to(e.propagated);
            status_.timing.injection_s += e.propagated.seconds_to(e.injected);
            status_.timing.mode_s += e.injected.seconds_to(e.modes);
            status_.timing.imaging_s += e.modes.seconds_to(e.imaged);
        }
        status_.timing.wall_s += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        status_.imaged_frames = imaged;
        status_.processed += count;
        status_.last_frame = last;
        status_.state = status_.processed == plan_.steps ? TriState::Completed : TriState::Paused;
    } catch (const std::exception& error) {
        release();
        status_.state = TriState::Failed;
        status_.error = error.what();
        throw;
    }
}

void TriSession::release() noexcept {
    if (resources_) {
        try {
            const DeviceScope device(plan_.device);
            resources_.reset();
        } catch (...) { resources_.reset(); }
    }
    status_.owned_device_bytes = 0;
}

void TriSession::stop() {
    if (status_.state == TriState::Empty || status_.state == TriState::Failed)
        throw std::logic_error("TRI has no initialized run to stop");
    release();
    status_.state = TriState::Stopped;
}

void TriSession::reset() noexcept {
    release();
    status_ = {};
    plan_ = {};
}

void TriSession::require_resources() const {
    if (!resources_) throw std::logic_error("TRI has no live device arrays");
}

const TriPlan& TriSession::plan() const {
    require_resources();
    return plan_;
}

DeviceElasticWavefieldConstView TriSession::wavefield() const {
    require_resources();
    return resources_->reverse.wavefield().const_view();
}

DeviceTriImageView TriSession::image(TriCondition condition) const {
    require_resources();
    return resources_->images.view(condition);
}

void TriSession::download_wavefield(ElasticWavefield& host) const {
    require_resources();
    const DeviceScope device(plan_.device);
    resources_->reverse.wavefield().download(host);
}

TriImageVolumes TriSession::result() const {
    if (status_.state != TriState::Completed) throw std::logic_error("TRI result requires a completed run");
    const DeviceScope device(plan_.device);
    return resources_->images.download();
}
} // namespace wave3d::cuda
