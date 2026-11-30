#pragma once
#include <atomic>
#include <fstream>
#include <iterator>

namespace workbench {
// A bounded test of the real workbench task wiring, not a second solver
// baseline. All output paths belong to this exclusive temporary directory.
template<class App>void validate_background_ui(App& app,GLFWwindow* window,const std::filesystem::path& preview_file={},const std::filesystem::path& capture={}){
    namespace fs=std::filesystem;
    const auto check=[](bool value,const char* message){if(!value)throw std::runtime_error(message);};
    const auto folder=fs::temp_directory_path()/("wave3d-background-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    check(fs::create_directory(folder),"Cannot create exclusive background validation directory");
    const auto cleanup=[&]{app.background.shutdown();
        // Every item is an immediate child of our exclusively created folder.
        // Never recurse through, or remove anything outside, this directory.
        for(const auto& item:fs::directory_iterator(folder)){if(item.is_regular_file())fs::remove(item.path());
            else if(item.is_directory()&&fs::is_empty(item.path()))fs::remove(item.path());}
        check(fs::is_empty(folder),"Background fixture left unknown nested contents");fs::remove(folder);};
    std::size_t frames=0;
    const auto frame=[&](const fs::path& screenshot={}){glfwPollEvents();ImGui_ImplOpenGL3_NewFrame();ImGui_ImplGlfw_NewFrame();ImGui::NewFrame();
        int width=0,height=0;glfwGetFramebufferSize(window,&width,&height);app.draw(width,height);ImGui::Render();
        glViewport(0,0,width,height);glClear(GL_COLOR_BUFFER_BIT);ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        if(!screenshot.empty()){check(!fs::exists(screenshot),"Preview capture destination already exists");check(save_capture(screenshot,width,height),"Cannot capture imported model preview");}
        glfwSwapBuffers(window);++frames;};
    const auto wait=[&]{const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(25);
        while(app.background.busy()){frame();if(std::chrono::steady_clock::now()>end)throw std::runtime_error("Background UI task timed out");}
    };
    const auto success=[&]{wait();if(app.engine.error)throw std::runtime_error(app.engine.message);};
    const auto bytes=[](const fs::path& path){std::ifstream input(path,std::ios::binary);if(!input)throw std::runtime_error("Cannot read background test file");return std::vector<char>{std::istreambuf_iterator<char>(input),{}};};
    const auto visible_textures=[&](bool varied){
        for(int slot=0;slot<4;++slot){check(app.views[slot]&&app.views[slot]->wave_texture(),"Import preview did not render all four workspace textures");
            glBindTexture(GL_TEXTURE_2D,app.views[slot]->wave_texture());int width=0,height=0;
            glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_WIDTH,&width);glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_HEIGHT,&height);
            check(width>1&&height>1,"Import preview produced an empty texture");
            std::vector<unsigned char> pixels(std::size_t(width)*height*4);glGetTexImage(GL_TEXTURE_2D,0,GL_RGBA,GL_UNSIGNED_BYTE,pixels.data());
            bool visible=false;for(std::size_t i=0;i<pixels.size();i+=4)visible|=pixels[i+3]>0&&(pixels[i]>0||pixels[i+1]>0||pixels[i+2]>0);
            check(visible,"Import preview texture contains no visible model pixels");
            if(varied&&slot<3){
                bool different=false;for(std::size_t i=4;i<pixels.size();i+=4)different|=pixels[i]!=pixels[0]||pixels[i+1]!=pixels[1]||pixels[i+2]!=pixels[2];
                check(different,"Imported heterogeneous model rendered as one flat slice color");}}
    };
    try{
        app.engine.set_recovery_directory(folder);app.screen=AppScreen::SeisSim_3D;app.layout=0;
        auto& c=app.engine.draft;c.nx=32;c.ny=24;c.nz=32;c.pml=6;c.steps=65;c.batch=4;c.automatic_dt=false;
        c.source[0]=155;c.source[1]=115;c.source[2]=90;c.rx=8;c.receiver_origin[1]=115;
        const Config initial=c;const auto first_model=folder/"uninitialized.s3dm";write_s3dm(first_model,generate(initial));
        c.frequency=0;c.rx=0;app.display_mode=1;
        const auto no_solver_failures=app.preview_failures;app.load_model_async(first_model);success();frame();
        check(!app.engine.ready()&&app.engine.device_bytes==0&&app.engine.record.samples==0&&app.previewing_imported_model()&&app.shown_model()==app.engine.model&&
            app.view_display_mode()==2&&app.display_mode==1&&!app.can_start_run()&&app.preview_failures==no_solver_failures,
            "S3DM preview needs a solver/complete survey, changed the display preference, or enabled Run");
        visible_textures(false);c=initial;app.display_mode=0;
        app.initialize_async();success();
        check(app.engine.ready()&&!app.engine.pending&&!app.previewing_imported_model()&&app.view_display_mode()==0,"Async CPU preparation/CUDA commit did not initialize or leave the preview");
        app.engine.tick(true);app.engine.tick(true);
        const auto original_revision=app.engine.revision,original_steps=app.engine.steps_done;
        const auto raw=folder/"raw.w3dr";app.export_record_async(raw,0);success();
        check(app.engine.steps_done==original_steps&&app.engine.revision==original_revision,"File task advanced or rebuilt paused solver");
        const auto original=read_native_record(raw);
        // Hold a cooperative CPU task across real rendered frames, then cancel
        // it while a live solver is paused. Cancellation restores run intent.
        std::atomic<bool> entered{false};app.engine.running=true;
        app.start_background("Validation cooperative preparation",[&](CpuTask&){entered=true;for(;;){operation_checkpoint(0,0,"Validating background responsiveness");std::this_thread::yield();}});
        for(int i=0;i<6;++i)frame();check(entered&&app.engine.steps_done==original_steps&&!app.engine.running,"Busy task did not freeze solver across frames");
        check(app.initialization_enabled,"Valid initialization form was greyed out during background work");
        app.background.request_cancel();wait();check(app.background.result()==CpuTask::Result::Cancelled&&app.engine.running&&!app.engine.error,"Cancelled file/preparation task lost healthy run intent");
        app.engine.running=false;
        const auto model_path=folder/"model.s3dm";app.save_model_async(model_path);success();
        const auto run_path=folder/"run.w3d";app.save_run_async(run_path);success();
        app.import_record_async(raw);success();check(app.engine.external_record&&app.engine.external_provenance.known,"Background W3DR import lost provenance");
        app.import_record_async(folder/"missing.w3dr");wait();check(app.engine.error&&app.engine.ready(),"Invalid import destroyed numerical session");app.engine.error=false;
        const auto wave_a=folder/"wave-sync.vti",wave_b=folder/"wave-async.vti",wave_cancel=folder/"cancelled.vti";
        app.engine.export_wave(wave_a,VtiEncoding::Appended);app.export_wave_async(wave_b,VtiEncoding::Appended);success();
        check(bytes(wave_a)==bytes(wave_b),"Background plane streaming changed wavefield VTI bytes or clocks");
        app.export_wave_async(wave_cancel,VtiEncoding::Appended);
        const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while(!fs::exists(wave_cancel.wstring()+L".part")&&app.background.busy()){frame();if(std::chrono::steady_clock::now()>end)throw std::runtime_error("VTI did not create temporary output");}
        check(app.background.busy(),"VTI cancellation fixture finished before cancellation");app.background.request_cancel();wait();
        check(app.background.result()==CpuTask::Result::Cancelled&&!fs::exists(wave_cancel)&&!fs::exists(wave_cancel.wstring()+L".part")&&app.engine.ready(),"Cancelled wave export retained output or destroyed session");
        // Model import stages independent CPU data without applying geometry,
        // replacing CUDA resources or moving the captured record into recovery.
        const auto current=folder/"before-swap.w3dr";app.export_record_async(current,0);success();
        auto staged_config=c;staged_config.nx=40;staged_config.ny=28;staged_config.nz=36;staged_config.spacing=12.5f;staged_config.pml=8;staged_config.free_top=false;
        const auto staged_path=folder/"staged-model.s3dm";write_s3dm(staged_path,generate(staged_config));
        const auto* solver_before_import=app.engine.solver();const auto active_model_before_import=app.engine.active_model;
        const auto import_revision=app.engine.revision,import_steps=app.engine.steps_done;const Config before_import=c;
        const bool previous_hold=app.hold;const float retained_peak=3.5f*std::max(1.f,app.unit_peaks[0]);
        app.hold=true;app.unit_peaks[0]=app.peak=retained_peak;
        app.engine.running=true;app.load_model_async(staged_path);success();frame();
        check(app.engine.ready()&&app.engine.solver()==solver_before_import&&app.engine.active_model==active_model_before_import&&
            app.engine.revision==import_revision&&app.engine.steps_done==import_steps&&app.engine.pending&&app.engine.imported&&app.engine.record.samples&&app.engine.recovery_path().empty(),
            "Model import applied or replaced the active session/record before Initialize");
        check(!app.engine.running&&app.previewing_imported_model()&&app.shown_model()==app.engine.model&&app.view_display_mode()==2,
            "Successful import did not pause the retained old session and preview the new model");
        visible_textures(false);
        check(c.nx==40&&c.ny==28&&c.nz==36&&c.spacing==12.5f&&c.pml==8&&!c.free_top&&app.engine.active.nx==32&&app.engine.active.spacing==10,
            "Model import did not fill draft geometry independently of active geometry");
        for(int axis=0;axis<3;++axis)check(c.source[axis]/c.spacing==before_import.source[axis]/before_import.spacing&&
            c.receiver_origin[axis]/c.spacing==before_import.receiver_origin[axis]/before_import.spacing,"Staging an imported spacing moved source/receiver indices");
        const auto restored=folder/"after-swap.w3dr";app.export_record_async(restored,0);success();
        check(bytes(current)==bytes(restored),"Staged model import changed exact receiver samples/clock/metadata");
        const auto wave_staged=folder/"wave-staged.vti";app.engine.export_wave(wave_staged,VtiEncoding::Appended);
        check(bytes(wave_a)==bytes(wave_staged),"Staged model import changed the original nine-field snapshot");
        app.pause_resume_run();check(app.engine.running&&!app.previewing_imported_model()&&app.shown_model()==active_model_before_import&&app.engine.pending,
            "Explicit Continue did not return to the retained old session/model");app.engine.running=false;
        frame();check(app.unit_peaks[0]==retained_peak,"Model preview reset the retained session's held amplitude scale");app.hold=previous_hold;
        app.preview_imported_model();
        const auto imported_model=app.engine.model;app.load_model_async(folder/"missing-model.s3dm");wait();
        check(app.engine.error&&app.engine.model==imported_model&&app.engine.solver()==solver_before_import&&app.engine.revision==import_revision&&c.nx==40,
            "Failed staged import changed the draft or active session");app.engine.error=false;
        check(app.previewing_imported_model()&&app.shown_model()==imported_model,"Failed import lost the existing model preview");
        app.initialize_async();success();
        check(app.engine.ready()&&app.engine.revision!=import_revision&&app.engine.steps_done==0&&!app.engine.pending&&
            app.engine.active.nx==40&&app.engine.active.spacing==12.5f&&app.engine.active_model==imported_model,
            "Explicit Initialize did not apply the imported model at step zero");
        app.engine.tick(true);app.engine.tick(true);
        // Headerless external volumes must stage transactionally, and become
        // the actual solver material only after an explicit Initialize.
        const auto raw_solver=app.engine.solver();const auto raw_active=app.engine.active_model;
        const auto raw_revision=app.engine.revision,raw_steps=app.engine.steps_done;
        const auto before_raw=folder/"before-raw.w3dr",after_raw=folder/"after-raw.w3dr";
        app.export_record_async(before_raw,0);success();std::array<fs::path,3> raw_paths;
        const std::vector<float>* volumes[]{&raw_active->physical.vp_m_s,&raw_active->physical.vs_m_s,&raw_active->physical.density_kg_m3};
        for(int a=0;a<3;++a){raw_paths[a]=folder/("material-"+std::to_string(a)+".bin");std::ofstream out(raw_paths[a],std::ios::binary);
            out.write(reinterpret_cast<const char*>(volumes[a]->data()),std::streamsize(volumes[a]->size()*4));}
        app.load_raw_model_async(raw_paths,false);success();const auto raw_staged=app.engine.model;
        check(app.engine.solver()==raw_solver&&app.engine.active_model==raw_active&&app.engine.revision==raw_revision&&app.engine.steps_done==raw_steps&&
            app.engine.imported&&app.engine.pending&&app.engine.model_path.empty(),"Raw import changed the active session or did not stage material");
        app.export_record_async(after_raw,0);success();check(bytes(before_raw)==bytes(after_raw),"Raw material staging changed receiver bits or metadata");
        auto missing=raw_paths;missing[1]=folder/"absent-volume.bin";app.load_raw_model_async(missing,false);wait();
        check(app.engine.error&&app.engine.model==raw_staged&&app.engine.solver()==raw_solver&&app.engine.revision==raw_revision,"Failed raw import discarded staged material or active session");app.engine.error=false;
        const auto raw_saved=folder/"raw-material.s3dm";app.save_model_async(raw_saved);success();
        check(app.engine.model_path==raw_saved.u8string(),"Saving an imported raw model did not establish its S3DM configuration link");
        app.save_run_async(folder/"raw-material.w3d");success();app.initialize_async();success();
        check(app.engine.active_model==raw_staged&&app.engine.steps_done==0&&!app.engine.pending,"Initialize did not apply raw material at step zero");
        app.engine.tick(true);
        // Configuration-file import keeps its existing recovery semantics.
        app.load_run_async(run_path);success();check(app.engine.record.samples&&app.engine.recovery_path().empty(),"Configuration swap discarded owned history");
        const auto custom_revision=app.engine.revision,custom_steps=app.engine.steps_done;const auto custom_solver=app.engine.solver();
        c.custom_model=true;c.regions.clear();MaterialRegion body;body.name="Custom ellipsoid";body.shape=RegionShape::Ellipsoid;
        body.lower={8,6,6};body.upper={24,18,22};c.regions.push_back(body);app.prepare_model_async();success();
        check(app.engine.revision==custom_revision&&app.engine.steps_done==custom_steps&&app.engine.solver()==custom_solver&&app.engine.pending,
            "Generating a complex model draft changed the active CUDA session");
        app.initialize_async();success();check(app.engine.active.custom_model&&app.engine.active.regions.size()==1&&app.engine.steps_done==0,"Complex model did not enter the real solver");
        {const auto model=app.engine.active_model;const auto active_steps=c.steps;const auto old_spacing=c.spacing;
            set_spacing_preserving_indices(c,old_spacing*2);c.steps=active_steps+10;c.rx=4;
            app.engine.pending=true;app.apply_survey_async();success();
            check(app.engine.active_model==model&&app.engine.active.spacing==old_spacing&&app.engine.active.steps==active_steps&&app.engine.active.rx==4&&
                c.spacing==old_spacing*2&&c.steps==active_steps+10&&app.engine.pending&&app.engine.steps_done==0&&!app.engine.running&&app.project_markers,
                "Survey apply changed the model/run configuration or lost unrelated drafts");
            check(app.engine.record.positions.size()==4&&app.engine.record.positions[0].x_m==c.receiver_origin[0]*.5,"Survey apply did not preserve grid-index coordinates");
            c=app.engine.active;app.engine.pending=false;}
        app.initialize_async();success();app.engine.tick(true);app.engine.fail_next_session_creation_for_testing();
        app.initialize_async(false);wait();check(app.engine.error&&!app.engine.ready()&&!app.engine.recovery_path().empty()&&fs::exists(app.engine.recovery_path()),"CUDA construction failure did not retain recovery file");
        bool rejected=false;try{app.initialize_async();}catch(const std::runtime_error&){rejected=true;}
        check(rejected&&!app.background.busy(),"Retained recovery did not reject preparation before starting a worker");
        app.restore_record_async();success();check(app.engine.record.samples==1&&app.engine.recovery_path().empty()&&!app.engine.ready(),"Recovery action did not restore the failed session's receiver record");
        // Exercise deferred per-shot exports and next-session preparation via
        // the same App path used by the UI, retaining one current-shot record.
        c.steps=3;c.shots=2;c.shot_rows=1;c.shot_dx=10;
        const auto prefix=folder/"shots";app.initialize_async(true,true,false,prefix,SequenceOutputMode::RawNative);success();
        const auto shot_end=std::chrono::steady_clock::now()+std::chrono::seconds(15);
        while(app.engine.sequence||app.background.busy()){frame();if(std::chrono::steady_clock::now()>shot_end)throw std::runtime_error("Deferred UI sequence did not finish");}
        check(!app.engine.error&&fs::exists(folder/"shots_shot001_raw.w3dr")&&fs::exists(folder/"shots_shot002_raw.w3dr")&&app.engine.shot==2,"Deferred shot outputs or final cursor were lost");
        if(!preview_file.empty()){
            app.clear_configuration();c.frequency=0;c.rx=0;app.display_mode=1;
            const auto failures=app.preview_failures;app.load_model_async(preview_file);success();frame();
            check(!app.engine.ready()&&app.engine.device_bytes==0&&!app.can_start_run()&&app.previewing_imported_model()&&app.view_display_mode()==2,
                "External model preview implicitly initialized a solver or remained hidden in wave-only mode");
            for(int property=0;property<3;++property){app.material_component=property;frame();frame();visible_textures(true);
                check(app.material_limits[0]<app.material_limits[1]&&app.preview_failures==failures&&!app.engine.error,"External Vp/Vs/density preview failed");}
            check(wave3d::graphics::ScalarTarget::all_bytes()<=wave3d::graphics::scalar_display_budget,"External model preview exceeded the shared display budget");
            app.material_component=0;frame(capture);
            std::printf("External S3DM preview passed: %d x %d x %d, Vp/Vs/density in four views, no CUDA solver, display %.3f MiB\n",
                c.nx,c.ny,c.nz,double(wave3d::graphics::ScalarTarget::all_bytes())/(1024*1024));
        }
        // Window shutdown must finish a queued critical owner callback without
        // running it on the worker or releasing the graphics context first.
        std::atomic<bool> queued{false};int close_commit=0;
        app.start_background("Validation close drain",[&](CpuTask& task){task.control().begin_commit();queued=true;task.on_main([&]{++close_commit;});});
        while(!queued.load())std::this_thread::yield();app.background.shutdown();check(close_commit==1,"Close did not drain pending main-thread commit");
        check(frames>=12&&app.background_frames>=6,"UI did not render during background tasks");
        std::printf("Background UI passed: %zu rendered frames, responsive cancel/freeze/resume, model/config/record I/O, exact wave VTI, partial recovery, injected CUDA failure, two deferred shots, shutdown drain\n",frames);
        cleanup();
    }catch(...){cleanup();throw;}
}
template<class App>
void validate_record_clock_ui(App& app,GLFWwindow* window,const std::filesystem::path& output){
    namespace fs=std::filesystem;
    const auto check=[](bool ok,const char* reason){if(!ok)throw std::runtime_error(reason);};
    check(fs::is_directory(output)&&!fs::is_symlink(output)&&fs::is_empty(output),
        "Record-clock validation requires an empty, isolated output directory");
    app.screen=AppScreen::SeisSim_3D;
    app.engine.set_recovery_directory(output/"recovery");
    auto& c=app.engine.draft;
    c.nx=32;c.ny=24;c.nz=32;c.pml=6;c.batch=8;c.preset=1;
    c.source[0]=155;c.source[1]=115;c.source[2]=90;
    c.rx=8;c.receiver_origin[1]=115;
    c.automatic_dt=true;c.solver.duration_enabled=true;c.solver.duration_s=.08;
    c.record_output.directory=output.u8string();
    c.record_output.separate_components=true;
    const auto until=[&](auto done){
        const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        while(!done()){
            if(std::chrono::steady_clock::now()>end)throw std::runtime_error("Record-clock UI validation timed out");
            glfwPollEvents();ImGui_ImplOpenGL3_NewFrame();ImGui_ImplGlfw_NewFrame();ImGui::NewFrame();
            int width=0,height=0;glfwGetFramebufferSize(window,&width,&height);
            app.draw(width,height);ImGui::Render();glViewport(0,0,width,height);
            glClear(GL_COLOR_BUFFER_BIT);ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());glfwSwapBuffers(window);
        }
    };
    app.prepare_model_async();until([&]{return !app.background.busy();});
    check(bool(app.engine.model),"Test model did not load through the workbench");
    app.experiment_preflight();until([&]{return !app.background.busy();});
    check(app.experiment_preflight_failed&&!app.engine.ready(),"Native fractional clock unexpectedly passed SEG-Y preflight");
    c.record_output.interval_us=1000;
    app.experiment_preflight();until([&]{return !app.background.busy();});
    if(!app.experiment_preflight_current())throw std::runtime_error(app.experiment_preflight_message);
    c.record_output.interval_us=2000;
    check(!app.experiment_preflight_current(),"Editing the output clock did not invalidate the experiment preflight");
    c.record_output.interval_us=1000;
    app.start_preflighted_run();
    check(app.engine.running,"The preflighted run did not start");
    until([&]{return app.engine.error||app.record_output_page().error||
        (app.record_output_task&&app.record_output_task->complete()&&!app.background.busy());});
    check(!app.engine.error&&!app.record_output_page().error,"Configured output task failed");
    const auto native=app.engine.record.dt;
    const auto path=app.record_output_task->directory()/"shot_000001_vz.sgy";
    const auto written=read_segy(path);
    check(app.engine.finished()&&std::abs(native*1e6-std::round(native*1e6))>.01&&
        written.dt==.001&&written.first_time==.001&&written.samples==80,
        "Workbench produced the wrong native or SEG-Y clock");
    std::printf("PASS experiment preflight, run and automatic SEG-Y archive: solver %.9f us, output %.0f us, first %.0f us, %zu samples\n",
        native*1e6,written.dt*1e6,written.first_time*1e6,written.samples);
}
} // namespace workbench
