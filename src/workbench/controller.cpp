#include "controller.hpp"
#include "gpu_partition.hpp"
#include "survey.hpp"
#include "native_record.hpp"
#include <chrono>
#include <sstream>
#include <iomanip>
#include <fstream>
#include <cctype>
#include <atomic>
#include <cstdlib>
#include <algorithm>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <process.h>
#else
#include <unistd.h>
#include <signal.h>
#include <cerrno>
#endif

namespace workbench {
namespace {
// Cancellation is permitted until immediately before session release. After
// release, completing the commit/read-back is required to keep one history and
// one CUDA session. The app keeps reporting progress during this short phase.
class CommitScope {
    OperationControl* previous_=current_operation;
public:
    CommitScope()noexcept{current_operation=nullptr;}
    ~CommitScope(){current_operation=previous_;}
};
std::filesystem::path default_recovery_directory(){
#ifdef _WIN32
    std::size_t length=0;
    if(_wgetenv_s(&length,nullptr,0,L"LOCALAPPDATA")==0&&length>1){
        std::vector<wchar_t> local(length);
        if(_wgetenv_s(&length,local.data(),local.size(),L"LOCALAPPDATA")==0)
            return std::filesystem::path(local.data())/L"Wave3D"/L"recovery";
    }
#endif
    return std::filesystem::temp_directory_path()/"Wave3D"/"recovery";
}
bool borrowed_record(const Record& r){return std::any_of(r.views.begin(),r.views.end(),[](const auto* p){return p!=nullptr;});}
std::filesystem::path recovery_slot(const std::filesystem::path& directory){return directory/"receiver-recovery.w3dr";}
std::filesystem::path recovery_lock(const std::filesystem::path& slot){auto path=slot;path+=L".lock";return path;}
std::uint64_t process_id()noexcept{
#ifdef _WIN32
    return std::uint64_t(_getpid());
#else
    return std::uint64_t(getpid());
#endif
}
bool process_definitely_stopped(std::uint64_t pid)noexcept{
    if(!pid||pid==process_id())return false;
#ifdef _WIN32
    if(pid>MAXDWORD)return false;
    HANDLE process=OpenProcess(SYNCHRONIZE,FALSE,DWORD(pid));
    if(!process)return GetLastError()==ERROR_INVALID_PARAMETER;
    const bool stopped=WaitForSingleObject(process,0)==WAIT_OBJECT_0;CloseHandle(process);return stopped;
#else
    return pid<=std::uint64_t(std::numeric_limits<pid_t>::max())&&kill(pid_t(pid),0)==-1&&errno==ESRCH;
#endif
}
bool read_lock_owner(const std::filesystem::path& path,std::uint64_t& pid,std::uint64_t& token){
    std::error_code failure;
    if(std::filesystem::is_symlink(path,failure)||failure||!std::filesystem::is_directory(path,failure)||failure)return false;
    const auto owner=path/"owner";
    if(std::filesystem::is_symlink(owner,failure)||failure||!std::filesystem::is_regular_file(owner,failure)||failure||std::filesystem::file_size(owner,failure)>128||failure)return false;
    std::ifstream in(owner);std::string magic,extra;
    return bool(in>>magic>>pid>>token)&&magic=="Wave3DRecoveryLock1"&&pid&&token&&!(in>>extra);
}
bool release_lock(const std::filesystem::path& path,std::uint64_t token)noexcept{
    if(path.empty())return true;
    try{
        std::uint64_t pid=0,found=0;if(!read_lock_owner(path,pid,found)||pid!=process_id()||found!=token)return false;
        std::error_code failure;std::filesystem::remove(path/"owner",failure);if(failure)return false;
        return std::filesystem::remove(path,failure)&&!failure;
    }catch(...){return false;}
}
void check_recovery_lock(const std::filesystem::path& slot,std::uint64_t allowed_token=0){
    const auto lock=recovery_lock(slot);if(!std::filesystem::exists(lock))return;
    std::uint64_t pid=0,token=0;
    if(read_lock_owner(lock,pid,token)){
        if(allowed_token&&pid==process_id()&&token==allowed_token)return;
        if(process_definitely_stopped(pid)){
            // Only remove the one marker from our recognized, dead owner's
            // directory. Foreign entries/symlinks and live owners remain intact.
            std::size_t entries=0;for(const auto& entry:std::filesystem::directory_iterator(lock)){if(entry.path().filename()!="owner")break;++entries;}
            if(entries==1&&std::distance(std::filesystem::directory_iterator(lock),std::filesystem::directory_iterator{})==1){
                std::error_code failure;std::filesystem::remove(lock/"owner",failure);
                if(!failure&&std::filesystem::remove(lock,failure)&&!failure)return;
            }
        }
    }
    throw std::runtime_error("Recovery slot is claimed; inspect the retained lock without deleting an active owner's files: "+lock.u8string());
}
}
void RecoveryPlan::discard()noexcept{
    if(!keep_&&owned_file_&&!path_.empty()){std::error_code ignored;std::filesystem::remove(path_,ignored);}
    (void)release_lock(lock_path_,lock_token_);
}
Controller::Controller(){
    try{set_recovery_directory(default_recovery_directory());}catch(...){recovery_directory_.clear();recovery_path_.clear();}
}
void Controller::set_recovery_directory(std::filesystem::path directory){
    recovery_directory_=std::move(directory);recovery_path_.clear();recovery_lock_token_=0;
    const auto slot=recovery_slot(recovery_directory_.empty()?default_recovery_directory():recovery_directory_);
    std::error_code failure;
    if(std::filesystem::is_regular_file(slot,failure)&&!failure&&!std::filesystem::is_symlink(slot,failure)&&!failure)recovery_path_=slot;
}
struct PreparedSession::Inputs {
    Config config;
    std::shared_ptr<Model> model;
    int shot=0;
    std::size_t requested_steps=0;
    Record record;
#ifdef WAVE3D_ENABLE_CUDA
    wave3d::ElasticCoefficients coefficients;
    wave3d::PreparedMomentTensorSource source;
    std::optional<wave3d::PreparedSurfaceTraction> surface_load;
    wave3d::PreparedReceiverSet receivers;
    wave3d::CpmlProfile cpml;
    std::optional<wave3d::TractionFreeSurface> surface;
#endif
};
Record Controller::planned_record(const PreparedSession& prepared){
    if(!prepared.inputs)throw std::invalid_argument("Prepared solver inputs were already consumed");
    auto record=prepared.inputs->record;record.samples=prepared.inputs->requested_steps;return record;
}
PreparedSession::PreparedSession()=default;
PreparedSession::~PreparedSession()=default;
PreparedSession::PreparedSession(PreparedSession&&)noexcept=default;
PreparedSession& PreparedSession::operator=(PreparedSession&&)noexcept=default;

RecoveryPlan Controller::prepare_recovery(bool replacing_history)const{
    RecoveryPlan plan;
    const auto directory=recovery_directory_.empty()?default_recovery_directory():recovery_directory_;
    const auto slot=recovery_slot(directory);
    if(replacing_history&&std::filesystem::exists(slot))
        throw std::runtime_error("Restore the retained receiver record before initializing another CUDA session: "+slot.u8string());
    if(!record.samples||(!replacing_history&&!borrowed_record(record)))return plan;
    if(!recovery_path_.empty()&&std::filesystem::exists(recovery_path_))
        throw std::runtime_error("A previous recovery record is retained; recover it before replacing another nonempty record");
    operation_checkpoint(0,1,"Saving recovery record");
    std::filesystem::create_directories(directory);
    static std::atomic<std::uint64_t> serial{0};
    auto part=slot;part+=L".part";
    if(std::filesystem::exists(slot))throw std::runtime_error("Recovery slot already contains a record; recover it before replacement: "+slot.u8string());
    if(std::filesystem::exists(part))throw std::runtime_error("Recovery slot has an uncommitted file; inspect it before replacement: "+part.u8string());
    check_recovery_lock(slot);
    const auto lock=recovery_lock(slot);
    if(!std::filesystem::create_directory(lock))throw std::runtime_error("Recovery slot was claimed by another operation: "+lock.u8string());
    plan.lock_path_=lock;plan.lock_token_=std::uint64_t(std::chrono::high_resolution_clock::now().time_since_epoch().count())^(serial.fetch_add(1)+1);
    if(!plan.lock_token_)plan.lock_token_=1;
    {std::ofstream owner(lock/"owner");owner<<"Wave3DRecoveryLock1 "<<process_id()<<' '<<plan.lock_token_<<'\n';owner.close();
        if(owner.fail()){std::error_code ignored;std::filesystem::remove(lock/"owner",ignored);std::filesystem::remove(lock,ignored);plan.lock_path_.clear();throw std::runtime_error("Cannot write recovery-slot claim");}}
    // Recheck after claiming; another live owner can never be overwritten.
    if(std::filesystem::exists(slot)||std::filesystem::exists(part))throw std::runtime_error("Recovery slot was filled by another operation: "+slot.u8string());
    plan.path_=slot;
    plan.owner_=this;plan.revision_=revision;plan.samples_=record.samples;
    write_native_record(plan.path_,record,record.output_sampling,record.source_complete);
    plan.owned_file_=true;
    operation_checkpoint(1,1,"Recovery record saved");
    return plan;
}
void Controller::cleanup_recovery(const std::filesystem::path& path)noexcept{
    if(path.empty())return;
    std::error_code failure;std::filesystem::remove(path,failure);
    if(!failure){if(recovery_path_==path){recovery_path_.clear();recovery_lock_token_=0;}return;}
    try{recovery_path_=path;message+="; recovery file could not be removed and remains available";}catch(...){}
}
void Controller::release_session(){
    running=false;sequence=false;stopped=false;sequence_task_pending_=false;
#ifdef WAVE3D_ENABLE_CUDA
    session_.reset();
#endif
    active_model.reset();steps_done=0;device_bytes=0;capture_steps=0;archived_=0;
    compute_ms=0;transfer_ms=0;elapsed_s=0;step_ms_=0;
}
bool Controller::ready() const {
#ifdef WAVE3D_ENABLE_CUDA
    return bool(session_);
#else
    return false;
#endif
}
void Controller::prepare(bool force_generate){
    if(force_generate||!imported){auto next=std::make_shared<Model>(generate(draft));validate(draft,*next);model=std::move(next);imported=false;model_path.clear();}
    if(!model)throw std::runtime_error("No model loaded");
    validate(draft,*model);message="Model and receiver mesh ready";error=false;pending=true;
}
PreparedSession Controller::prepare_session(const Config& requested,std::shared_ptr<Model> next_model,int next_shot){
    Config next=requested;
    if(next.solver.multiple)throw std::runtime_error("Multi-GPU planning only; no multi-GPU execution backend is connected");
#ifdef WAVE3D_ENABLE_CUDA
    if(!next_model)throw std::runtime_error("No model prepared");
    operation_checkpoint(0,5,"Validating solver inputs");
    const auto solver_grid=grid(next);
    const auto& material_grid=next_model->physical.grid;
    const bool same_physical_lattice=material_grid.nx==solver_grid.nx&&material_grid.ny==solver_grid.ny&&material_grid.nz==solver_grid.nz&&
        material_grid.dx_m==solver_grid.dx_m&&material_grid.dy_m==solver_grid.dy_m&&material_grid.dz_m==solver_grid.dz_m;
    // Boundary/order edits affect allocation, not material sampling. Prepare a
    // private metadata-adjusted candidate at explicit initialization; never
    // mutate the loaded model, resample it, or rebuild on a UI drag.
    if(same_physical_lattice&&(!wave3d::same_grid_geometry(material_grid,solver_grid)||next_model->free_top!=next.free_top)){
        next_model=std::make_shared<Model>(*next_model);next_model->physical.grid=solver_grid;next_model->free_top=next.free_top;
    }
    if(next.solver.duration_enabled)next.steps=int(resolved_step_count(next,time_step(next,*next_model)));
    validate(next,*next_model);
    const auto dt=time_step(next,*next_model);
    const OutputSamplingClock output_clock(dt,next.output_sampling);
    const auto requested_steps=next.output_sampling.target_samples?
        output_clock.required_raw_samples(next.output_sampling.target_samples):std::size_t(next.steps);
    if(requested_steps>std::size_t(next.steps))throw std::runtime_error("Output target needs more native steps than the configured solver limit; increase the limit explicitly");
    PreparedSession result;result.inputs=std::make_unique<PreparedSession::Inputs>();auto& input=*result.inputs;
    input.config=next;input.model=next_model;input.shot=next_shot;input.requested_steps=requested_steps;
    operation_checkpoint(1,5,"Preparing source and receiver stencils");
    if(next.source_kind==1)input.surface_load=surface_load(next,next_model->physical.grid,next_shot);
    else input.source=wave3d::prepare_moment_tensor_source_stencils(next_model->physical.grid,source(next,next_model->physical,next_shot));
    auto positions=receiver_positions(next);
    input.receivers=wave3d::prepare_receiver_stencils(next_model->physical.grid,wave3d::prepare_receiver_set(next_model->physical.grid,positions));
    operation_checkpoint(2,5,"Preparing elastic coefficients");
    input.coefficients=wave3d::prepare_elastic_coefficients(next_model->physical);
    operation_checkpoint(3,5,"Preparing CPML and free surface");
    const double max_vp=*std::max_element(next_model->physical.vp_m_s.begin(),next_model->physical.vp_m_s.end());
    input.cpml=wave3d::prepare_cpml_profile(next_model->physical.grid,{dt,max_vp,next.frequency,1e-3,2,1,{true,true,true,true,!next.free_top,true}});
    if(next.free_top)input.surface=wave3d::prepare_traction_free_surface(next_model->physical.grid);
    operation_checkpoint(4,5,"Preparing record metadata");
    auto& next_record=input.record;next_record.grid=next_model->physical.grid;next_record.spatial_order=next.spatial_order;next_record.positions=std::move(positions);next_record.source=input.surface_load?source(next,next_model->physical.grid,next_shot):input.source.source;next_record.dt=dt;next_record.first_time=dt;
    next_record.propagation_precision=wave3d::cuda::CudaForwardSession::propagation_precision_id();
    if(input.surface_load)next_record.surface_load=input.surface_load->specification;
    next_record.world_origin={next.world_origin[0],next.world_origin[1]};next_record.cmp_bin={next.cmp_bin[0],next.cmp_bin[1]};
    next_record.shot_id=next_shot+1;next_record.energy_source_id=next_shot+1;next_record.shot_index_x=next_shot%next.shots;next_record.shot_index_y=next_shot/next.shots;
    next_record.output_sampling=next.output_sampling;
    next_record.cmp_indices.reserve(next_record.positions.size());for(const auto& receiver:next_record.positions)next_record.cmp_indices.push_back(cmp_indices(next_record.source.physical_location,receiver,next_record.cmp_bin));
    operation_checkpoint(5,5,"Solver CPU preparation complete");return result;
#else
    (void)next;(void)next_model;(void)next_shot;
    throw std::runtime_error("This build has no CUDA backend; use the windows-cuda preset");
#endif
}
void Controller::commit_session(PreparedSession& prepared,RecoveryPlan* supplied){
#ifdef WAVE3D_ENABLE_CUDA
    if(!prepared.inputs)throw std::invalid_argument("Prepared solver inputs were already consumed");
    if(!prepared.inputs->config.solver.device_id.empty()){
        const auto devices=query_planning_devices();const auto chosen=std::find_if(devices.begin(),devices.end(),[&](const auto& d){return d.id==prepared.inputs->config.solver.device_id;});
        if(chosen==devices.end()||!chosen->gl_compatible||!chosen->error.empty())throw std::runtime_error("Configured GPU is missing or incompatible with current CUDA/OpenGL context; reconfigure explicitly");
    }

    if(!record.samples){
        const auto slot=recovery_slot(recovery_directory_.empty()?default_recovery_directory():recovery_directory_);
        if(std::filesystem::exists(slot))throw std::runtime_error("Restore the retained receiver record before initializing another CUDA session: "+slot.u8string());
    }
    auto local=supplied?RecoveryPlan{}:prepare_recovery();auto& recovery=supplied?*supplied:local;
    if(record.samples&&(!recovery||recovery.owner_!=this||recovery.revision_!=revision||recovery.samples_!=record.samples))
        throw std::runtime_error("The prepared recovery record no longer matches the active history");
    operation_checkpoint(0,1,"Committing CUDA session");
    CommitScope commit;
    if(recovery){recovery_path_=recovery.path_;recovery_lock_token_=recovery.lock_token_;recovery.keep_=true;}
    record={};release_session();++revision;
    auto& next=*prepared.inputs;
    if(fail_next_session_creation_){fail_next_session_creation_=false;throw std::runtime_error("Injected CUDA session construction failure after previous session release");}
    auto next_session=next.surface_load?
        std::make_unique<wave3d::cuda::CudaForwardSession>(next.coefficients,*next.surface_load,next.receivers,next.cpml,next.surface,next.requested_steps):
        std::make_unique<wave3d::cuda::CudaForwardSession>(next.coefficients,next.source,next.receivers,next.cpml,next.surface,next.requested_steps);
    std::size_t free_bytes=0,total_bytes=0;
    wave3d::cuda::check(cudaMemGetInfo(&free_bytes,&total_bytes),"verify post-allocation CUDA reserve");
    if(free_bytes<512ull*1024*1024)throw std::runtime_error("The constructed CUDA session leaves less than the required 512 MiB device reserve; its allocations were released; any preserved receiver record remains in the recovery slot");
    device_bytes=next_session->owned_device_bytes();session_=std::move(next_session);active=next.config;active_model=next.model;shot=next.shot;record=std::move(next.record);
    capture_steps=next.requested_steps;prepared.inputs.reset();
    cleanup_recovery(recovery.path_);
#else
    (void)prepared;(void)supplied;throw std::runtime_error("This build has no CUDA backend; use the windows-cuda preset");
#endif
}
void Controller::build_session(const Config& next,const std::shared_ptr<Model>& next_model,int next_shot){
#ifdef WAVE3D_ENABLE_CUDA
    auto prepared=prepare_session(next,next_model,next_shot);commit_session(prepared);
#else
    (void)next;(void)next_model;(void)next_shot;throw std::runtime_error("This build has no CUDA backend; use the windows-cuda preset");
#endif
}
void Controller::initialize(bool use_draft){
#ifdef WAVE3D_ENABLE_CUDA
    const Config next=use_draft?draft:active;
    auto next_model=use_draft?model:active_model;
    std::string next_model_path=model_path;
    if(use_draft&&!imported){next_model=std::make_shared<Model>(generate(next));next_model_path.clear();}
    if(!next_model)throw std::runtime_error("No model prepared");
    int next_shot=use_draft?0:shot;
    // tick retains an end cursor equal to the shot count. Reset-current uses
    // the just-completed last shot, while initialize(true) starts at shot zero.
    if(!use_draft&&std::size_t(next_shot)==shot_count(next))--next_shot;
    try{build_session(next,next_model,next_shot);}catch(...){if(!ready()){running=false;sequence=false;}throw;}
    if(use_draft){model=std::move(next_model);model_path=std::move(next_model_path);pending=false;}
    running=false;sequence=false;message="3D session initialized; ready to run";error=false;
#else
    (void)use_draft;throw std::runtime_error("This build has no CUDA backend; use the windows-cuda preset");
#endif
}
void Controller::refresh_record(){
#ifdef WAVE3D_ENABLE_CUDA
    if(!session_)return;
    const auto begin=std::chrono::steady_clock::now();
    session_->refresh_receiver_preview();
    const auto n=session_->archived_receiver_steps();if(n==archived_)return;
    for(int c=0;c<3;++c)record.views[c]=&session_->receiver_history(c);
    record.storage_stride=session_->total_steps();
    record.samples=n;archived_=n;
    if(session_->finished()){record.values=session_->take_receiver_traces();record.views={};record.storage_stride=0;record.source_complete=true;}
    transfer_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
#endif
}
void Controller::tick(bool single_step){
#ifdef WAVE3D_ENABLE_CUDA
    if(stopped){running=false;return;}
    if(!session_||(!running&&!single_step))return;
    if(session_->finished()){running=false;return;}
    // Keep long steps from multiplying into an unresponsive UI batch.
    const auto budget=step_ms_>0?std::clamp(int(25.0/std::max(step_ms_,.01)),1,256):1;
    const auto requested=single_step?1:std::min(std::clamp(active.batch,1,256),budget);
    const auto previous=session_->completed_steps();
    const auto begin=std::chrono::steady_clock::now();
    (void)session_->advance(std::size_t(requested));
    compute_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();elapsed_s+=compute_ms*.001;
    steps_done=session_->completed_steps();step_ms_=compute_ms/(steps_done-previous);refresh_record();
    if(session_->finished()){
        running=false;message="Run complete; raw three-component record ready";
        if(sequence){
            if(deferred_sequence){sequence_task_pending_=true;message="Shot complete; preparing background export";return;}
            auto prefix=sequence_prefix_;std::ostringstream suffix;suffix<<"_shot"<<std::setw(3)<<std::setfill('0')<<shot+1;prefix+=suffix.str();export_sequence_record(prefix);
            const int next_shot=shot+1;
            if(std::size_t(next_shot)<shot_count(active)){build_session(active,active_model,next_shot);running=true;sequence=true;message="Shot sequence running";}else{shot=next_shot;sequence=false;message="Shot sequence complete";}
        }
    }
#else
    (void)single_step;
#endif
}
void Controller::capture(){
#ifdef WAVE3D_ENABLE_CUDA
    initialize(true);running=true;message="Capturing three-component shot gather";
#else
    throw std::runtime_error("This build has no CUDA backend; use the windows-cuda preset");
#endif
}
void Controller::start_sequence(const std::filesystem::path& prefix,SequenceOutputMode mode){
#ifdef WAVE3D_ENABLE_CUDA
    if(int(mode)<0||int(mode)>3)throw std::invalid_argument("Unknown per-shot output mode");
    initialize(true);arm_sequence(prefix,mode);
#else
    (void)prefix;(void)mode;throw std::runtime_error("This build has no CUDA backend; use the windows-cuda preset");
#endif
}
void Controller::arm_sequence(const std::filesystem::path& prefix,SequenceOutputMode mode){
#ifdef WAVE3D_ENABLE_CUDA
    if(int(mode)<0||int(mode)>3)throw std::invalid_argument("Unknown per-shot output mode");
    if(!ready()||steps_done||shot)throw std::runtime_error("Start a shot sequence from a newly initialized first shot");
    auto next_prefix=prefix;sequence_prefix_=std::move(next_prefix);sequence_output_=mode;sequence_task_pending_=false;
    sequence=true;running=true;message="Shot sequence running";
#else
    (void)prefix;(void)mode;throw std::runtime_error("This build has no CUDA backend; use the windows-cuda preset");
#endif
}
std::optional<SequenceTask> Controller::sequence_task()const{
#ifdef WAVE3D_ENABLE_CUDA
    if(!sequence_task_pending_||!sequence)return {};
    if(!ready()||!finished()||!record.source_complete)throw std::runtime_error("The deferred shot task no longer has a frozen completed record");
    SequenceTask task;task.revision=revision;task.shot=shot;task.next_shot=shot+1;task.prefix=sequence_prefix_;
    std::ostringstream suffix;suffix<<"_shot"<<std::setw(3)<<std::setfill('0')<<shot+1;task.prefix+=suffix.str();
    task.mode=sequence_output_;task.config=active;task.model=active_model;task.record=&record;task.has_next=std::size_t(task.next_shot)<shot_count(active);return task;
#else
    return {};
#endif
}
void Controller::complete_sequence_task(const SequenceTask& task,PreparedSession* next,RecoveryPlan* backup){
#ifdef WAVE3D_ENABLE_CUDA
    if(!sequence_task_pending_||!sequence||task.revision!=revision||task.shot!=shot||task.record!=&record||!record.source_complete)
        throw std::runtime_error("The deferred shot task became stale before committing");
    if(task.has_next){
        if(!next||!next->inputs)throw std::invalid_argument("A following shot requires prepared CPU solver inputs");
        if(next->inputs->shot!=task.next_shot||next->inputs->model!=task.model)
            throw std::invalid_argument("Prepared next-shot inputs do not match the frozen sequence task");
        // commit_session stops sequence state at the destruction boundary.
        // Restore it only after the next CUDA owner exists successfully.
        commit_session(*next,backup);sequence_task_pending_=false;sequence=true;running=true;message="Shot sequence running";
    }else{
        shot=task.next_shot;sequence_task_pending_=false;sequence=false;running=false;message="Shot sequence complete";
    }
#else
    (void)task;(void)next;(void)backup;throw std::runtime_error("This build has no CUDA backend; use the windows-cuda preset");
#endif
}
void Controller::fail_sequence_task(){running=false;sequence=false;sequence_task_pending_=false;message="Shot sequence stopped; completed current record retained";}
void Controller::cancel(){running=false;sequence=false;stopped=true;sequence_task_pending_=false;message="Stopped; completed samples retained";}
void Controller::fail_forward(const std::string& reason){running=false;sequence=false;stopped=true;sequence_task_pending_=false;error=true;message=reason;}
void Controller::clear_configuration(){
    // Explicit user Clear: remove in-memory inputs/results, never saved files
    // or a retained recovery file. Drop record views before their GPU owner.
    record={};external_record.reset();external_provenance={};++external_record_revision;
    release_session();model.reset();active_model.reset();draft=Config{};active=Config{};
    pending=true;imported=false;shot=0;model_path.clear();
    sequence_prefix_.clear();sequence_output_=SequenceOutputMode::RawSegy;++revision;
    error=false;message="Configuration cleared; defaults restored";
}
void Controller::open_model(const std::filesystem::path& path){
    auto next=std::make_shared<Model>(read_s3dm(path,draft.grid_limits,draft.spatial_order));
    commit_model(std::move(next),path);
}
void Controller::commit_model(std::shared_ptr<Model> next,const std::filesystem::path& path,RecoveryPlan* supplied,bool defer_restore){
    if(!next)throw std::invalid_argument("Cannot commit an empty model");
    const auto& g=next->physical.grid;
    Config next_config=draft;next_config.nx=int(g.nx);next_config.ny=int(g.ny);next_config.nz=int(g.nz);
    next_config.pml=int(g.x_boundary.lower_absorbing);next_config.spacing=g.dx_m;next_config.free_top=next->free_top;
    (void)grid(next_config); // Reject user grid limits before replacing results.
    // Allocate strings before the irreversible ownership change.
    auto next_path=path.u8string();std::string next_message="S3DM model loaded; check source/receivers and initialize";
    auto local=supplied?RecoveryPlan{}:prepare_recovery(false);auto& recovery=supplied?*supplied:local;
    const bool restore=borrowed_record(record)&&record.samples;
    if(restore&&(!recovery||recovery.owner_!=this||recovery.revision_!=revision||recovery.samples_!=record.samples))
        throw std::runtime_error("The prepared recovery record no longer matches the active history");
    operation_checkpoint(0,1,"Committing imported model");CommitScope commit;
    if(restore){recovery_path_=recovery.path_;recovery_lock_token_=recovery.lock_token_;recovery.keep_=true;}
    if(borrowed_record(record))record={};
    release_session();++revision;draft=next_config;model=std::move(next);model_path=std::move(next_path);imported=true;pending=true;message=std::move(next_message);error=false;
    if(restore&&!defer_restore){auto restored=read_native_record(recovery.path_);finish_recovery(std::move(restored.record));}
}
void Controller::save_model(const std::filesystem::path& path){if(!imported)prepare(false);write_s3dm(path,*model);message="S3DM model saved";}
void Controller::save_run(const std::filesystem::path& path){
    std::string linked=model_path;
    if(imported&&linked.empty())throw std::runtime_error("Save the imported S3DM model before saving its configuration");
    if(!linked.empty()){std::error_code e;auto relative=std::filesystem::relative(std::filesystem::u8path(linked),path.parent_path(),e);if(!e)linked=relative.u8string();}
    write_config(path,draft,linked);message="Run configuration saved";
}
void Controller::open_run(const std::filesystem::path& path){
    std::string linked;auto next=read_config(path,linked);
    std::shared_ptr<Model> next_model;
    if(!linked.empty()){auto source_path=std::filesystem::u8path(linked);if(source_path.is_relative())source_path=path.parent_path()/source_path;
        next_model=std::make_shared<Model>(read_s3dm(source_path,next.grid_limits,next.spatial_order));linked=source_path.u8string();}
    else next_model=std::make_shared<Model>(generate(next));
    validate(next,*next_model);
    commit_run(next,std::move(next_model),std::filesystem::u8path(linked));
}
void Controller::commit_run(Config next,std::shared_ptr<Model> next_model,const std::filesystem::path& linked,RecoveryPlan* supplied,bool defer_restore){
    if(!next_model)throw std::invalid_argument("Cannot commit a configuration without a model");
    (void)grid(next);
    auto next_path=linked.u8string();std::string next_message="Configuration loaded; initialize to apply";
    auto local=supplied?RecoveryPlan{}:prepare_recovery(false);auto& recovery=supplied?*supplied:local;
    const bool restore=borrowed_record(record)&&record.samples;
    if(restore&&(!recovery||recovery.owner_!=this||recovery.revision_!=revision||recovery.samples_!=record.samples))
        throw std::runtime_error("The prepared recovery record no longer matches the active history");
    operation_checkpoint(0,1,"Committing run configuration");CommitScope commit;
    if(restore){recovery_path_=recovery.path_;recovery_lock_token_=recovery.lock_token_;recovery.keep_=true;}
    if(borrowed_record(record))record={};
    release_session();++revision;draft=next;model=std::move(next_model);imported=!next_path.empty();model_path=std::move(next_path);pending=true;message=std::move(next_message);error=false;
    if(restore&&!defer_restore){auto restored=read_native_record(recovery.path_);finish_recovery(std::move(restored.record));}
}
void Controller::export_record(const std::filesystem::path& path){if(!record.samples)throw std::runtime_error("No recorded samples available");write_segy(path,record);message="Three-component SEG-Y and geometry CSV exported";}
void Controller::export_native(const std::filesystem::path& path,bool resampled){
    if(!record.samples)throw std::runtime_error("No recorded samples available");
    if(resampled)write_native_record_sampled(path,record,record.output_sampling,record.source_complete);
    else write_native_record(path,record,record.output_sampling,record.source_complete);
    message=resampled?"Resampled W3DR exported; native samples preserved":"Exact native W3DR exported";
}
void Controller::export_resampled_segy(const std::filesystem::path& path){
    if(!record.samples)throw std::runtime_error("No recorded samples available");
    write_segy_sampled(path,record,record.output_sampling,record.source_complete);message="Resampled SEG-Y and clock metadata exported";
}
void Controller::export_sequence_record(const std::filesystem::path& prefix){
    SequenceTask task;task.prefix=prefix;task.mode=sequence_output_;task.record=&record;export_sequence_task(task);
}
void Controller::export_sequence_task(const SequenceTask& task){
    if(!task.record||!task.record->samples||!task.record->source_complete)throw std::runtime_error("A shot export requires its frozen completed receiver record");
    const auto& record=*task.record;const auto& prefix=task.prefix;
    if(int(task.mode)<0||int(task.mode)>3)throw std::invalid_argument("Unknown per-shot output mode");
    if(task.mode==SequenceOutputMode::RawSegy){write_segy(prefix,record);return;}
    auto raw=prefix;raw+=L"_raw.w3dr";auto sampled=prefix;sampled+=L"_resampled.w3dr";
    if(task.mode==SequenceOutputMode::RawAndResampledNative&&
       (std::filesystem::exists(sampled)||std::filesystem::exists(sampled.wstring()+L".part")))throw std::runtime_error("Per-shot resampled destination already exists");
    write_native_record(raw,record,record.output_sampling,record.source_complete);
    if(task.mode==SequenceOutputMode::RawAndResampledNative)write_native_record_sampled(sampled,record,record.output_sampling,record.source_complete);
    else if(task.mode==SequenceOutputMode::RawNativeAndResampledSegy)write_segy_sampled(prefix,record,record.output_sampling,record.source_complete);
}
void Controller::import_record(const std::filesystem::path& path){
    auto extension=path.extension().u8string();std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c){return char(std::tolower(c));});
    if(extension==".w3dr"){
        auto file=read_native_record(path);RecordProvenance provenance;
        provenance.known=true;provenance.resampled=file.record_kind==NativeRecordKind::Resampled;
        provenance.source_complete=file.source_complete;provenance.output_complete=file.output_complete;
        provenance.original_dt=file.original_dt;provenance.original_first_time=file.original_first_time;provenance.original_samples=file.original_samples;
        provenance.output_sampling=file.output_sampling;provenance.interpolation=file.interpolation;
        file.record.output_sampling=file.output_sampling;file.record.source_complete=file.source_complete;
        commit_import(std::move(file.record),std::move(provenance));
    }else{auto next=read_segy(path);commit_import(std::move(next));}
}
void Controller::commit_import(Record next,RecordProvenance provenance){
    const bool known=provenance.known;external_record=std::move(next);external_provenance=std::move(provenance);++external_record_revision;
    message=known?"W3DR record imported with exact clock and geometry":"SEG-Y record imported";error=false;
}
void Controller::finish_recovery(Record restored){
    if(ready()||record.samples)throw std::runtime_error("Recovering a record requires an empty, uninitialized receiver history");
    if(borrowed_record(restored))throw std::invalid_argument("A recovered record must own its samples");
    if(!recovery_path_.empty())check_recovery_lock(recovery_path_,recovery_lock_token_);
    record=std::move(restored);++revision;running=false;sequence=false;
    message="Receiver record recovered; the previous wavefield cannot be resumed";error=false;
    cleanup_recovery(recovery_path_);
}
void Controller::recover_record(const std::filesystem::path& path){
    if(ready()||record.samples)throw std::runtime_error("Recovering a record requires an empty, uninitialized receiver history");
    if(!recovery_path_.empty()&&std::filesystem::weakly_canonical(path)!=std::filesystem::weakly_canonical(recovery_path_))
        throw std::runtime_error("Recover the retained recovery file before importing a different record");
    check_recovery_lock(path,recovery_lock_token_);
    auto restored=read_native_record(path);operation_checkpoint(1,1,"Restoring receiver record");
    CommitScope commit;finish_recovery(std::move(restored.record));
}
void Controller::export_wave(const std::filesystem::path& path,VtiEncoding encoding){
#ifdef WAVE3D_ENABLE_CUDA
    if(!session_)throw std::runtime_error("Initialize the solver first");
    const auto field=session_->device_wavefield_view();const auto& g=field.grid;
    const float* fields[]{field.vx_m_s.data(),field.vy_m_s.data(),field.vz_m_s.data(),field.sxx_pa.data(),field.syy_pa.data(),field.szz_pa.data(),field.sxy_pa.data(),field.sxz_pa.data(),field.syz_pa.data()};
    std::vector<float> staging;
    const auto timing=session_->last_completed_step();
    write_wave_vti(path,g,[&](int c,std::size_t z,std::vector<float>& plane){
        const int hx=c==0||c==6||c==7,hy=c==1||c==6||c==8,hz=c==2||c==7||c==8;
        const auto width=g.nx+hx,height=g.ny+hy,area=width*height;staging.resize(area*(hz+1));
        for(int dz=0;dz<=hz;++dz){const auto start=g.linear_index(g.physical_origin_x()-hx,g.physical_origin_y()-hy,g.physical_origin_z()+z-hz+dz);
            wave3d::cuda::check(cudaMemcpy2D(staging.data()+dz*area,width*sizeof(float),fields[c]+start,g.allocated_nx()*sizeof(float),width*sizeof(float),height,cudaMemcpyDeviceToHost),"export wavefield plane");}
        for(std::size_t y=0;y<g.ny;++y)for(std::size_t x=0;x<g.nx;++x){double sum=0;
            for(int dz=0;dz<=hz;++dz)for(int dy=0;dy<=hy;++dy)for(int dx=0;dx<=hx;++dx)sum+=staging[(x+dx)+width*(y+dy)+area*dz];
            plane[x+g.nx*y]=float(sum/((hx+1)*(hy+1)*(hz+1)));}
    },timing?timing->stress_time_s:0,timing?timing->velocity_time_s:0,encoding);
    message="Cell-centred wavefield VTI exported";
#else
    (void)path;(void)encoding;throw std::runtime_error("CUDA solver unavailable");
#endif
}
}
