#pragma once
#include "model.hpp"
#include "recovery.hpp"
#ifdef WAVE3D_ENABLE_CUDA
#include "wave3d/cuda/forward_session.hpp"
#endif
#include <memory>
#include <optional>

namespace workbench {
enum class SequenceOutputMode { RawSegy, RawNative, RawAndResampledNative, RawNativeAndResampledSegy };
struct RecordProvenance {
    bool known=false,resampled=false,source_complete=false,output_complete=false;
    double original_dt=0,original_first_time=0;
    std::size_t original_samples=0;
    OutputSamplingSpec output_sampling;
    std::string interpolation;
};
struct PreparedSession {
    struct Inputs;
    std::unique_ptr<Inputs> inputs;
    PreparedSession();
    ~PreparedSession();
    PreparedSession(PreparedSession&&)noexcept;
    PreparedSession& operator=(PreparedSession&&)noexcept;
    PreparedSession(const PreparedSession&)=delete;
    PreparedSession& operator=(const PreparedSession&)=delete;
};
struct SequenceTask {
    std::uint64_t revision=0;
    int shot=0,next_shot=0;
    std::filesystem::path prefix;
    SequenceOutputMode mode=SequenceOutputMode::RawSegy;
    Config config;
    std::shared_ptr<Model> model;
    const Record* record=nullptr; // Frozen until complete/fail_sequence_task.
    bool has_next=false;
};
class Controller {
public:
    Controller();
    Config draft, active;
    std::shared_ptr<Model> model;
    std::shared_ptr<Model> active_model;
    Record record;
    std::optional<Record> external_record;
    RecordProvenance external_provenance;
    bool running=false, pending=true, imported=false, sequence=false,stopped=false;
    bool deferred_sequence=false;
    int shot=0;
    double compute_ms=0, transfer_ms=0, elapsed_s=0;
    std::size_t steps_done=0, device_bytes=0;
    std::size_t capture_steps=0;
    std::uint64_t revision=0,external_record_revision=0;
    std::string message="Choose a model, then initialize 3D", model_path;
    bool error=false;
    void prepare(bool force_generate=false);
    void initialize(bool use_draft=true);
    void tick(bool single_step=false);
    void capture();
    void start_sequence(const std::filesystem::path&,SequenceOutputMode=SequenceOutputMode::RawSegy);
    void arm_sequence(const std::filesystem::path&,SequenceOutputMode=SequenceOutputMode::RawSegy);
    std::optional<SequenceTask> sequence_task()const;
    static void export_sequence_task(const SequenceTask&);
    void complete_sequence_task(const SequenceTask&,PreparedSession* next=nullptr,RecoveryPlan* backup=nullptr);
    void fail_sequence_task();
    void cancel();
    // Retain the current fields/record for inspection; never reset on a diagnostic failure.
    void fail_forward(const std::string& reason);
    void clear_configuration();
    void open_model(const std::filesystem::path&);
    // Candidate reads/generation may run on a worker. CUDA ownership changes
    // and the following commits remain on the controller's owning thread.
    void commit_model(std::shared_ptr<Model>,const std::filesystem::path&,RecoveryPlan* prepared=nullptr,bool defer_restore=false);
    void save_model(const std::filesystem::path&);
    void save_run(const std::filesystem::path&);
    void open_run(const std::filesystem::path&);
    void commit_run(Config,std::shared_ptr<Model>,const std::filesystem::path& model_path,RecoveryPlan* prepared=nullptr,bool defer_restore=false);
    void export_record(const std::filesystem::path&);
    void export_native(const std::filesystem::path&,bool resampled=false);
    void export_resampled_segy(const std::filesystem::path&);
    void export_wave(const std::filesystem::path&,VtiEncoding=VtiEncoding::Ascii);
    void import_record(const std::filesystem::path&);
    void commit_import(Record,RecordProvenance = {});
    void set_recovery_directory(std::filesystem::path);
    const std::filesystem::path& recovery_path()const noexcept{return recovery_path_;}
    void recover_record(const std::filesystem::path&);
    RecoveryPlan prepare_recovery(bool replacing_history=true)const;
    static PreparedSession prepare_session(const Config&,std::shared_ptr<Model>,int next_shot=0);
    // Metadata/clock of the exact prepared native recording, without samples.
    static Record planned_record(const PreparedSession&);
    void commit_session(PreparedSession&,RecoveryPlan* prepared=nullptr);
    void finish_recovery(Record);
    // Deterministically exercises the post-release construction failure path;
    // it never changes CUDA kernels or attempts to exhaust device memory.
    void fail_next_session_creation_for_testing()noexcept{fail_next_session_creation_=true;}
    bool ready() const;
    std::size_t planned_steps()const{return capture_steps?capture_steps:std::size_t(std::max(1,active.steps));}
    bool finished() const {return ready()&&steps_done>=planned_steps();}
#ifdef WAVE3D_ENABLE_CUDA
    const wave3d::cuda::CudaForwardSession* solver() const{return session_.get();}
#endif
private:
    std::size_t archived_=0;
    double step_ms_=0;
    std::filesystem::path sequence_prefix_;
    SequenceOutputMode sequence_output_=SequenceOutputMode::RawSegy;
    std::filesystem::path recovery_directory_,recovery_path_;
    bool fail_next_session_creation_=false;
    bool sequence_task_pending_=false;
    std::uint64_t recovery_lock_token_=0;
#ifdef WAVE3D_ENABLE_CUDA
    std::unique_ptr<wave3d::cuda::CudaForwardSession> session_;
#endif
    void build_session(const Config&,const std::shared_ptr<Model>&,int next_shot);
    void refresh_record();
    void export_sequence_record(const std::filesystem::path&);
    void cleanup_recovery(const std::filesystem::path&)noexcept;
    void release_session();
};
}
