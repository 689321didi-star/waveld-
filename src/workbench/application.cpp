#include <windows.h>
#include "controller.hpp"
#include "segy_output_task.hpp"
#include "runtime_clock.hpp"
#include "proportional_dock.hpp"
#include "configuration_presets.hpp"
#include "grid_capacity.hpp"
#include "grid_memory_budget.hpp"
#include "parameter_workflow.hpp"
#include "cpu_task.hpp"
#include "background_data.hpp"
#include "scientific_plot_exporter.hpp"
#include "view.hpp"
#include "graphics/gl.hpp"
#include "graphics/camera.hpp"
#include <ImGuizmo.h>
#include "graphics/volume_output.hpp"
#include "workspace_view_drawing.hpp"
#include "wave3d/diagnostics/forward_observer.hpp"
#ifdef WAVE3D_ENABLE_CUDA
#include "wavefield_diagnostics.hpp"
#include "scientific_slice.hpp"
#endif
#include "model_segy.hpp"
#include "view_validation.hpp"
#include "scalar_validation.hpp"
#include "native_slice_validation.hpp"
#include "scalar_scope_validation.hpp"
#include "scalar_batch_validation.hpp"
#include "volume_perspective_validation.hpp"
#include "cpml_volume_validation.hpp"
#include "performance_validation.hpp"
#include "soak_validation.hpp"
#include "slice_geometry.hpp"
#include "trace_panel.hpp"
#include "volume_layout.hpp"
#include "memory_plan.hpp"
#include "AppWidgets.h"
#include "SectionState.h"
#include "AppTheme.h"
#include "home.hpp"
#include "ResourcePaths.h"
#include "imgui_internal.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "implot.h"
#include "seven_region_layout.hpp"
#include <initializer_list>
#include <commdlg.h>
#include <shobjidl.h>
#ifdef small
#undef small
#endif
#include <shellapi.h>
#include <fstream>
#include <cstdio>
#include <functional>
#include <limits>
#include <cstring>
#include <chrono>

int legacy_main(int,char**);
namespace workbench {
namespace W=AppUi::Widgets;
using Role=AppUi::FunctionRole;
std::filesystem::path record_output_directory(const wchar_t* title=L"选择 SEG-Y 输出目录"){
    const HRESULT initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);const bool uninitialize=SUCCEEDED(initialized);
    IFileOpenDialog* picker=nullptr;IShellItem* item=nullptr;PWSTR path=nullptr;std::filesystem::path result;
    const auto cleanup=[&]{if(path)CoTaskMemFree(path);if(item)item->Release();if(picker)picker->Release();if(uninitialize)CoUninitialize();};
    try{HRESULT hr=CoCreateInstance(__uuidof(FileOpenDialog),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&picker));if(FAILED(hr))throw std::runtime_error("Cannot open output directory picker");
        DWORD flags=0;picker->GetOptions(&flags);hr=picker->SetOptions(flags|FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST);if(FAILED(hr))throw std::runtime_error("Cannot configure directory picker");
        picker->SetTitle(title);hr=picker->Show(GetActiveWindow());
        if(hr==HRESULT_FROM_WIN32(ERROR_CANCELLED)){cleanup();return {};}
        if(FAILED(hr)||FAILED(picker->GetResult(&item))||FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&path)))throw std::runtime_error("Output directory selection failed");result=path;
    }catch(...){cleanup();throw;}cleanup();return result;
}
std::filesystem::path dialog(bool save,int type){
    static const wchar_t* filters[]{L"S3DM model\0*.s3dm\0\0",L"Wave3D configuration\0*.w3d\0\0",L"Wave records\0*.sgy;*.segy;*.w3dr\0\0",L"VTK ImageData\0*.vti\0\0",L"Wave3D exact record\0*.w3dr\0\0",L"Float32 volume\0*.bin;*.raw;*.dat\0All files\0*.*\0\0",L"SEG-Y model\0*.sgy;*.segy\0\0"};
    static const wchar_t* extensions[]{L"s3dm",L"w3d",L"sgy",L"vti",L"w3dr",L"bin",L"sgy"};
    std::array<wchar_t,32768> buffer{};OPENFILENAMEW o{};o.lStructSize=sizeof(o);o.lpstrFile=buffer.data();o.nMaxFile=DWORD(buffer.size());o.lpstrFilter=filters[type];o.lpstrDefExt=extensions[type];o.Flags=OFN_EXPLORER|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|(save?0:OFN_FILEMUSTEXIST);
    return (save?GetSaveFileNameW(&o):GetOpenFileNameW(&o))?std::filesystem::path(buffer.data()):std::filesystem::path{};
}
std::string mib(std::size_t n){char b[64];std::snprintf(b,sizeof(b),"%.1f MiB",double(n)/(1024*1024));return b;}
bool button(const char* label,Role role,ImVec2 size=ImVec2(0,0)){
    if(wave3d::ui::native_docking_style_active)return W::Button(label,size);
    AppUi::FunctionStyleScope colors(role,true);const bool disabled=(ImGui::GetCurrentContext()->CurrentItemFlags&ImGuiItemFlags_Disabled)!=0;
    if(disabled){const auto& p=AppUi::palette();ImGui::PushStyleColor(ImGuiCol_Button,p.input);ImGui::PushStyleColor(ImGuiCol_Border,p.border);ImGui::PushStyleColor(ImGuiCol_Text,p.muted);}
    const bool hit=W::Button(label,size);auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddLine({a.x+3,a.y+4},{a.x+3,b.y-4},disabled?ImGui::GetColorU32(ImGuiCol_TextDisabled):AppUi::color(AppUi::functionColor(role)),2);
    if(disabled)ImGui::PopStyleColor(3);return hit;
}
bool save_capture(const std::filesystem::path& path,int w,int h){
    std::vector<unsigned char> pixels(std::size_t(w)*h*3);glPixelStorei(GL_PACK_ALIGNMENT,1);glReadPixels(0,0,w,h,GL_RGB,GL_UNSIGNED_BYTE,pixels.data());
    std::ofstream out(path,std::ios::binary);out<<"P6\n"<<w<<' '<<h<<"\n255\n";for(int y=h-1;y>=0;--y)out.write(reinterpret_cast<const char*>(pixels.data()+std::size_t(y)*w*3),w*3);return bool(out);
}
struct Application {
    Controller engine;
    GpuInfo gpu;
    AppScreen screen=AppScreen::Intro0;
    bool reset_layout=true,panels[8]{true,true,true,true,true,true,true,true},help=false;
    int focus_controls=0;
    bool testing_display=false;
    std::size_t preview_failures=0;
    bool binary_vti=true;
    int configuration_page=0;
    RuntimeClock runtime_clock;
    ProportionalDock proportional_dock;
    SevenRegionLayout seven_regions;
    static constexpr float configuration_width_fraction=1.f/5.5f; // Parameters : views = 1 : 4.5, excluding the splitter.
    TracePanel trace_panel;
    float workspace_text_scale=1;
    int layout=0,fold=-1,component=2,palette=1,material_component=0,trace_component=2,trace_mode=0,trace_source=0,first_trace=1,trace_count=150,receiver=1;
    int display_mode=0,visual_preset=4,display_stride=1,ray_samples=96,volume_recipe=0;
    bool automatic=true,hold=false,grid_visible=true,materials=true,volume=true,agc=false,trace_fit=true,follow_record=true;
    float slices[3]{.5f,.5f,.5f},gain=1.8f,manual_range=.001f,threshold=.015f,opacity=1,peak=0,yaw=.65f,pitch=.35f,zoom=1.35f,trace_gain=1,agc_ms=120;
    bool crosshairs=true,boundaries=false,project_markers=false;
    float gamma=1,volume_gain=1.8f,volume_opacity=2,volume_threshold=.018f,pan_x=0,pan_y=0,boundary_opacity=.12f,model_opacity=.12f;
    float camera_distance=1.65f,volume_sampling=1.25f,volume_sharpness=1.15f,volume_aspect=1;
    bool volume_size_opacity=true;
    float unit_peaks[2]{},unit_manual[2]{.001f,1000};
    MaterialDisplayOptions material_options;
    std::array<float,2> material_limits{0,0};
    std::uint64_t statistics_revision=std::numeric_limits<std::uint64_t>::max();
    std::size_t statistics_step=std::numeric_limits<std::size_t>::max(),display_step=0;
    float statistics[2]{};bool statistics_valid[2]{};std::size_t statistics_scans=0;
    std::array<std::size_t,4> rendered_steps{};
    std::array<std::uint64_t,4> rendered_revisions{};
    std::array<float,37> submitted_controls{};
    bool display_pending=false;
    std::uint64_t display_revision=std::numeric_limits<std::uint64_t>::max();
    std::size_t free_vram=0,total_vram=0;double refresh_memory=0;
    std::array<std::unique_ptr<View>,4> views;
    std::weak_ptr<Model> fitted_model;
    std::weak_ptr<Model> imported_model_preview;
    std::weak_ptr<Model> material_range_model;
    std::array<std::array<float,2>,3> model_ranges{};
    std::array<bool,3> model_ranges_valid{};
    int window_width=0,window_height=0;
    bool fit_slices[3]{true,true,true};
    std::array<float,3> slice_zoom{1,1,1};
    bool hover_valid=false;
    std::array<int,3> hover_index{};
    std::array<double,3> hover_position{};
    std::array<float,3> hover_properties{};
    std::string last_file_path;
    bool task_resume=false,task_sequence=false;
    std::uint64_t task_revision=0;
    std::size_t task_step=0,background_frames=0;
    CpuTask background;
    static constexpr const char* names[]{"Parameter configuration###Wave3D.Controls","Display / materials###Wave3D.Display","Inline X-Z###Wave3D.Inline","Crossline Y-Z###Wave3D.Crossline","Depth X-Y###Wave3D.Depth","Spatial volume###Wave3D.Volume","Receiver traces###Wave3D.Traces","Current parameters###Wave3D.Parameters"};
    explicit Application(GpuInfo g):gpu(g){
        seven_regions.workspace_content=[this]{draw_workspace_views();};
        seven_regions.render_controls=[this]{workspace_views.draw_render_controls();};
        seven_regions.records_content=[this]{trace_panel.draw_gather_only(engine.record,engine.revision);};
        seven_regions.scientific_export=[this]{scientific_open_requested=true;};
        workspace_views.camera={double(yaw),double(pitch),double(camera_distance),double(pan_x),double(pan_y)};
        if(ImGui::GetIO().IniFilename)workspace_views.load(getExecutableDirectory()/"wave3d_workspace_views.ini");
        engine.deferred_sequence=true;clear_configuration();
        auto& hooks=seven_regions.parameter_inspector.model_grid.model_file.hooks;
        hooks.browse=[this](){return model_page_mutable()?dialog(false,6):std::filesystem::path{};};
        hooks.import_model=[this](const auto& path,std::uint64_t token){import_model_page(path,token);};
        hooks.clear=[this](){clear_model_page();};
        hooks.properties=[this](){inspect_model_page();};
        hooks.boundary=[this](bool top,int pml){set_model_page_boundary(top,pml);};
        source_page().changed=[this](){engine.pending=true;};
        source_page().position_error=[this](const auto& p){return source_page_position_error(p);};
        receiver_page().validate=[this](const auto& spec,const auto& points,auto& invalid){return validate_receiver_page(spec,points,invalid);};
        receiver_page().submit=[this](const auto& spec){commit_receiver_page(spec);};
        solver_page().changed=[this](){solver_page_changed();};
        solver_page().request_check=[this](){solver_check_requested=true;};
        solver_page().refresh_devices=[this](){refresh_solver_devices();};
        record_output_page().browse=[this](){try{return record_output_directory();}catch(const std::exception& e){record_output_message(e.what(),true);return std::filesystem::path{};}};
    }
    ~Application(){background.shutdown();}
#include "application_tasks.inl"
#include "workspace_chrome.inl"
#include "workspace_controls.inl"
#include "experiment_preflight.inl"
    template<class F> void action(F f,bool clear_error=true,bool stop_on_error=true){try{f();if(clear_error)engine.error=false;}catch(const std::exception& e){if(stop_on_error){engine.running=false;engine.sequence=false;}engine.error=true;engine.message=e.what();}}
    template<class F> void file_operation(F f){action(f,true,false);}
    template<class F> bool preview(F f){try{f();return true;}catch(const std::exception& e){++preview_failures;W::TextWrapped("%s",e.what());return false;}}
    bool section(const char* text,Role role=Role::Simulation,bool open=false){AppUi::FunctionStyleScope colors(role);AppUi::SectionState::apply(text);
        if(testing_display&&fold>=0)ImGui::SetNextItemOpen(fold==1,ImGuiCond_Always);return W::CollapsingHeader(text,open?ImGuiTreeNodeFlags_DefaultOpen:0);}
    void tools(){if(W::SmallButton("Expand all"))AppUi::SectionState::expand_all();ImGui::SameLine();if(W::SmallButton("Collapse all"))AppUi::SectionState::collapse_all();ImGui::Separator();}
    void changed(bool value){if(value)engine.pending=true;}
    void fit_slice_view(int slot){fit_slices[slot]=true;slice_zoom[slot]=1;}
    void reset_volume_camera(){yaw=.65f;pitch=.35f;zoom=1.35f;camera_distance=1.65f;pan_x=pan_y=0;}
    void restore_views(){reset_volume_camera();std::fill_n(fit_slices,3,true);slice_zoom.fill(1);trace_fit=true;trace_panel.reset_view();}
    void select_component(int selected){const int old_unit=component==4,new_unit=selected==4;
        unit_manual[old_unit]=manual_range;component=std::clamp(selected,0,4);
        peak=hold?unit_peaks[new_unit]:statistics[new_unit];manual_range=unit_manual[new_unit];}
    bool index_input(const char* label,double& physical){
        if(!std::isfinite(engine.draft.spacing)||engine.draft.spacing<=0){W::TextWrapped("请输入有限的正网格间距。");return false;}
        double index=grid_index(physical,engine.draft.spacing);
        if(!W::InputDouble(label,&index,.1,1,"%.6g"))return false;
        const double next=index*engine.draft.spacing;
        if(!std::isfinite(next)){engine.message="网格索引必须为有限数值。";engine.error=true;return false;}
        physical=next;return true;
    }
    void enter(AppScreen next){if(engine.ready())engine.cancel();screen=next;reset_layout=true;
        if(next!=AppScreen::SeisSim_3D)for(auto& image:views)image.reset();
#ifdef WAVE3D_ENABLE_CUDA
        trim_volume_material();
#endif
    }
    bool previewing_imported_model()const{const auto model=imported_model_preview.lock();return engine.imported&&model&&model==engine.model&&model!=engine.active_model;}
    int view_display_mode()const{return previewing_imported_model()?2:display_mode;}
    std::shared_ptr<Model> shown_model()const{return previewing_imported_model()?engine.model:engine.ready()&&engine.active_model?engine.active_model:engine.model;}
    void invalidate_workspace_images(){
        for(auto& image:views)image.reset();fitted_model.reset();material_range_model.reset();model_ranges_valid.fill(false);
        rendered_revisions.fill(std::numeric_limits<std::uint64_t>::max());display_pending=true;
        display_revision=std::numeric_limits<std::uint64_t>::max();
    }
    void preview_imported_model(){
        imported_model_preview=engine.model;engine.running=false;task_resume=false;
        invalidate_workspace_images();
    }
    void leave_imported_model_preview(){const bool showing=previewing_imported_model();imported_model_preview.reset();if(showing)invalidate_workspace_images();}
    View& view(int index){if(!views[index]){views[index]=std::make_unique<View>(gpu.success,true);rendered_revisions[index]=std::numeric_limits<std::uint64_t>::max();}return *views[index];}
    template<class F>void file_action(const char* name,bool save,int kind,F f,bool stop_on_error=false){if(button(name,(kind==2||kind==4)?Role::Acquisition:Role::Model,{-1,0})){
        const auto operation=[&]{auto p=dialog(save,kind);if(!p.empty()){last_file_path=p.u8string();f(p);}};if(stop_on_error)action(operation);else file_operation(operation);}}
#include "model_configuration.inl"
#include "material_configuration.inl"
    float sidebar_tab_font_base=26.f;
    bool sidebar_compact_tabs=false;
    const char* sidebar_tab_caption(const char* key)const{
        if(!sidebar_compact_tabs)return AppUi::text(key);
        struct Caption {const char* key;const char* chinese;const char* english;};
        static constexpr Caption captions[]{
            {"Model","模型","Model"},{"Grid","网格","Grid"},{"Boundary","边界","BC"},
            {"Source","震源","Src"},{"Receiver setup","接收","Recv"},{"Multi-shot","多炮","Shot"},
            {"Solve / sampling","求解","Solve"},{"Preflight / parameters","预检","Check"},
            {"Wavefield","波场","Wave"},{"Material","物性","Mat"},{"View","视图","View"},
            {"Receiver traces","记录","Rec"},{"Model / wavefield","模型","Model"},{"Run configuration","配置","Cfg"}};
        for(const auto& caption:captions)if(std::strcmp(key,caption.key)==0)
            return AppUi::currentLanguage()==AppUi::Language::Chinese?caption.chinese:caption.english;
        return AppUi::text(key);
    }
    bool begin_sidebar_tabs(const char* id,std::initializer_list<const char*> labels){
        const float original=ImGui::GetFontSize(),base=ImGui::GetStyle().FontSizeBase;
        const float available=ImGui::GetContentRegionAvail().x;
        sidebar_compact_tabs=available<original*14;
        float text_width=0;for(const auto* label:labels)text_width+=ImGui::CalcTextSize(sidebar_tab_caption(label)).x;
        const float padding=sidebar_compact_tabs?2.f:ImGui::GetStyle().FramePadding.x;
        const float decoration=2*padding*labels.size()+ImGui::GetStyle().ItemInnerSpacing.x*(labels.size()-1);
        const float fitted=std::max(9.f,std::min(original,original*std::max(1.f,available-decoration-2)/std::max(1.f,text_width)));
        sidebar_tab_font_base=base*fitted/original;
        ImGui::PushFont(nullptr,sidebar_tab_font_base);ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{padding,ImGui::GetStyle().FramePadding.y});
        const bool visible=ImGui::BeginTabBar(id,ImGuiTabBarFlags_FittingPolicyShrink);ImGui::PopStyleVar();ImGui::PopFont();return visible;
    }
    bool sidebar_tab(const char* key,ImGuiTabItemFlags flags=0){
        const auto* canonical=AppUi::label(key);const auto* suffix=std::strstr(canonical,"###");
        const std::string caption=std::string(sidebar_tab_caption(key))+"###"+(suffix?suffix+3:canonical);
        ImGui::PushFont(nullptr,sidebar_tab_font_base);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{sidebar_compact_tabs?2.f:ImGui::GetStyle().FramePadding.x,ImGui::GetStyle().FramePadding.y});
        const bool selected=ImGui::BeginTabItem(caption.c_str(),nullptr,flags);
        if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",AppUi::text(key));
        ImGui::PopStyleVar();ImGui::PopFont();return selected;
    }
#include "parameter_pages.inl"
#include "model_page.inl"
#include "source_page.inl"
#include "receiver_page.inl"
#include "record_output_page.inl"
#include "solver_page.inl"
    std::array<ImVec4,5> configuration_tabs{};
    void configuration_controls(){
        const float body_height=std::max(80.f,ImGui::GetContentRegionAvail().y-ImGui::GetFrameHeight()*1.2f-ImGui::GetStyle().ItemSpacing.y*2);
        constexpr const char* labels[]{"Model configuration","Source / acquisition","Run configuration","Display configuration","Export configuration"};
        const Role roles[]{Role::Model,Role::Acquisition,Role::Simulation,Role::Display,Role::Acquisition};
        const char* english[]{"Model","Survey","Run","Display","Export"};
        std::array<std::string,5> vertical;int total_lines=0;std::array<int,5> lines{};
        for(int page=0;page<5;++page){const char* p=AppUi::currentLanguage()==AppUi::Language::Chinese?AppUi::text(labels[page]):english[page];
            while(*p){const unsigned char c=static_cast<unsigned char>(*p);const int bytes=c<128?1:c<224?2:c<240?3:4;
                if(lines[page]++)vertical[page]+='\n';vertical[page].append(p,bytes);p+=bytes;}total_lines+=lines[page];}
        const float original=ImGui::GetFontSize(),base=ImGui::GetStyle().FontSizeBase;
        const float nav_overhead=88+ImGui::GetStyle().ItemSpacing.y*5;
        const float nav_font=std::max(9.f,std::min(original*.85f,(body_height-nav_overhead)/total_lines));
        const float sidebar=nav_font+24;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{3,4});
        ImGui::BeginChild("Configuration navigation",{sidebar,body_height},ImGuiChildFlags_AlwaysUseWindowPadding,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::PopStyleVar();ImGui::PushFont(nullptr,base*nav_font/original);
        for(int page=0;page<5;++page){AppUi::FunctionStyleScope colors(roles[page]);
            const auto* label=vertical[page].c_str();const auto text=ImGui::CalcTextSize(label);
            ImGui::PushID(page);const auto pos=ImGui::GetCursorScreenPos();
            if(ImGui::Selectable("##Configuration tab",configuration_page==page,0,{0,text.y+16}))configuration_page=page;
            const auto end=ImGui::GetItemRectMax();configuration_tabs[page]={pos.x,pos.y,end.x,end.y};
            auto* draw=ImGui::GetWindowDrawList();draw->AddText({pos.x+(end.x-pos.x-text.x)*.5f,pos.y+8},ImGui::GetColorU32(ImGuiCol_Text),label);
            if(configuration_page==page)draw->AddRectFilled({pos.x,pos.y+4},{pos.x+3,end.y-4},ImGui::GetColorU32(ImGuiCol_CheckMark),1.5f);
            if(ImGui::IsItemHovered())W::SetTooltip("%s",labels[page]);
            ImGui::PopID();
        }
        ImGui::PopFont();ImGui::EndChild();ImGui::SameLine();
        ImGui::PushID(configuration_page);ImGui::BeginChild("Configuration content",{0,body_height});
        if(configuration_page!=0){tools();W::SeparatorText(labels[configuration_page]);}
        ImGui::BeginDisabled(background.busy());
        {AppUi::FunctionStyleScope colors(roles[configuration_page]);
            if(configuration_page==0)model_configuration_controls();
            else if(configuration_page==1)acquisition_controls();
            else if(configuration_page==2)run_configuration_controls();
            else if(configuration_page==3)display_controls();
            else export_configuration_controls();}
        ImGui::EndDisabled();ImGui::EndChild();ImGui::PopID();
        initialization_footer();
    }
    void visual_colors(){palette=visual_preset==1?0:visual_preset==3?13:visual_preset==0?7:1;material_options.palette=visual_preset==2?1:visual_preset==4?4:0;}
    void apply_volume_recipe(int recipe){volume_recipe=std::clamp(recipe,0,2);volume_size_opacity=true;volume_sampling=1.25f;
        volume_gain=volume_recipe==1?3.f:volume_recipe==2?1.5f:1.8f;volume_opacity=volume_recipe==1?2.6f:volume_recipe==2?1.2f:2.f;
        volume_threshold=volume_recipe==1?.012f:volume_recipe==2?.02f:.018f;volume_sharpness=volume_recipe==1?1.1f:volume_recipe==2?.85f:1.15f;}
    void reset_display(){visual_colors();select_component(visual_preset==1||visual_preset==2?2:3);display_mode=0;automatic=true;hold=false;peak=0;std::fill_n(unit_peaks,2,0.f);
        gain=visual_preset==4?1.8f:1;opacity=1;threshold=.008f;gamma=visual_preset==4?.5f:.6f;material_component=0;material_options.brightness=visual_preset==4?1:.65f;
        material_options.automatic_range=true;grid_visible=crosshairs=volume=true;boundaries=project_markers=false;apply_volume_recipe(0);model_opacity=.12f;ray_samples=96;display_stride=1;display_revision=std::numeric_limits<std::uint64_t>::max();restore_views();}
    template<class F>void gradient(F color){const auto p=ImGui::GetCursorScreenPos();const float w=std::max(1.f,ImGui::GetContentRegionAvail().x);auto* draw=ImGui::GetWindowDrawList();
        for(int k=0;k<64;++k){const auto a=color(float(k)/64),b=color(float(k+1)/64);draw->AddRectFilledMultiColor({p.x+w*k/64,p.y},{p.x+w*(k+1)/64,p.y+12},ImGui::ColorConvertFloat4ToU32({a[0],a[1],a[2],1}),ImGui::ColorConvertFloat4ToU32({b[0],b[1],b[2],1}),ImGui::ColorConvertFloat4ToU32({b[0],b[1],b[2],1}),ImGui::ColorConvertFloat4ToU32({a[0],a[1],a[2],1}));}ImGui::Dummy({w,16});}
    MaterialDisplayOptions material_settings()const{auto o=material_options;o.component=material_component;o.wave_palette=palette;if(view_display_mode()==2)o.brightness=1;return o;}
    void update_material_limits(){const auto model=shown_model();if(!model)return;
        if(material_range_model.lock()!=model){material_range_model=model;model_ranges_valid.fill(false);}
        if(!model_ranges_valid[material_component]){const auto& p=material_component==0?model->physical.vp_m_s:material_component==1?model->physical.vs_m_s:model->physical.density_kg_m3;
            const auto range=std::minmax_element(p.begin(),p.end());model_ranges[material_component]={*range.first,*range.second};model_ranges_valid[material_component]=true;}
        material_limits=model_ranges[material_component];}
    void display_controls(){
        if(begin_sidebar_tabs("Display settings pages",{"Wavefield","Material","View"})){
            bool selected=sidebar_tab("Wavefield");sidebar_bounds.display_tabs[0]=sidebar_item_rect();
            if(selected){sidebar_bounds.selected_display_tab=0;wavefield_display_controls();display_legend(0);ImGui::EndTabItem();}
            selected=sidebar_tab("Material");sidebar_bounds.display_tabs[1]=sidebar_item_rect();
            if(selected){sidebar_bounds.selected_display_tab=1;material_display_controls();display_legend(1);ImGui::EndTabItem();}
            selected=sidebar_tab("View");sidebar_bounds.display_tabs[2]=sidebar_item_rect();
            if(selected){sidebar_bounds.selected_display_tab=2;view_display_controls();ImGui::EndTabItem();}
            ImGui::EndTabBar();}
#ifdef WAVE3D_ENABLE_CUDA
        trim_volume_material();
#endif
    }
    void wavefield_display_controls(){
        if(W::Combo("Visual preset",&visual_preset,"Wavefront contrast\0Signed seismic\0Geological layers\0CUDA glow\0Paper scientific\0"))visual_colors();
        W::TextWrapped("Preset changes colors only; your display parameters are retained.");
        if(button("Reset display parameters",Role::Danger,{-1,0}))reset_display();
        if(section("WAVEFIELD / GAIN",Role::Display,true)){
            W::Combo("Display",&display_mode,"Model + wavefield\0Wavefield only\0Material only\0");
            constexpr int order[]{2,0,1,3,4};int selected=0;for(int i=0;i<5;++i)if(order[i]==component)selected=i;
            if(W::Combo("Wave component",&selected,"Vz\0Vx\0Vy\0Velocity magnitude\0Pressure\0"))select_component(order[selected]);
            W::TextWrapped("Velocity components share one |V| reference. Pressure keeps its own Pa scale. Gains are retained.");
            W::Combo("Wave palette",&palette,Seismic::wavePaletteNames);W::SliderFloat("Display gain",&gain,.1f,20.f,"%.2f",ImGuiSliderFlags_Logarithmic|ImGuiSliderFlags_AlwaysClamp);
        }
#ifdef WAVE3D_ENABLE_CUDA
        if(engine.ready()&&display_mode!=2)action([&]{update_display_views();},false);
#endif
        if(section("AMPLITUDE REFERENCE",Role::Display)){
            bool next=automatic;if(W::Checkbox("Automatic common scale",&next)){if(automatic&&!next)manual_range=std::max(hold?peak:statistics[component==4],1e-10f);automatic=next;}
            if(automatic){W::Checkbox("Hold observed peak (stable colors)",&hold);if(W::SmallButton("Reset observed peak")){peak=0;unit_peaks[component==4]=0;display_revision=std::numeric_limits<std::uint64_t>::max();}
                const auto unit=component==4?"Pa":"m/s";
                W::Text("Reference: %s | Held: %s",wave3d::ui::display_quantity(statistics[component==4],unit,4).c_str(),
                    wave3d::ui::display_quantity(peak,unit,4).c_str());
                if(W::Button("Lock current amplitude scale",{-1,0})){manual_range=std::max(hold?peak:statistics[component==4],1e-10f);automatic=false;}}
            else W::SliderFloat("Amplitude scale",&manual_range,1e-12f,1e10f,"%.3e",ImGuiSliderFlags_Logarithmic|ImGuiSliderFlags_AlwaysClamp);
        }
        if(section("WAVEFIELD TRANSFER",Role::Display)){
            W::SliderFloat("Wave opacity",&opacity,0.f,1.f,"%.2f");W::SliderFloat("Wave cutoff",&threshold,0.f,.8f,"%.3f");W::SliderFloat("Weak-wave visibility",&gamma,.35f,1.5f,"%.2f");
            W::TextWrapped("Lower values reveal weak waves; samples retain SI amplitudes.");
        }
    }
    void material_display_controls(){
        if(section("GEOLOGICAL MATERIAL",Role::Model,true)){
            W::Combo("Property",&material_component,"Vp (m/s)\0Vs (m/s)\0Density (kg/m3)\0");W::Combo("Model palette",&material_options.palette,material_palette_names);
            W::SliderFloat("Model backdrop brightness",&material_options.brightness,.2f,1.f,"%.2f");
            update_material_limits();
            if(W::Checkbox("Auto material range (model)",&material_options.automatic_range)&&!material_options.automatic_range)freeze_material_range();
            if(!material_options.automatic_range){float range[]{material_options.min,material_options.max};if(W::InputFloat2("Range min / max",range,"%.3f")){
                    if(std::isfinite(range[0])&&std::isfinite(range[1])&&range[1]>range[0]){material_options.min=range[0];material_options.max=range[1];}
                    else{engine.message="物性范围上限必须大于下限且均为有限数值。";engine.error=true;}}}
            if(W::Button("Freeze visible material range"))freeze_material_range();
            W::TextDisabled("自动范围覆盖完整物理模型，三切片共享色标。");
            W::SliderFloat("Volume model opacity",&model_opacity,0.f,1.f,"%.2f");
        }
    }
    void view_display_controls(){
        if(section("APPEARANCE / LANGUAGE",Role::Display)){AppUi::drawThemeSelector("Interface theme",-1);AppUi::drawLanguageSelector(-1);
            W::SliderFloat("Workspace text size",&workspace_text_scale,.85f,1.25f,"%.2fx",ImGuiSliderFlags_AlwaysClamp);
            if(W::Combo("Layout",&layout,"Four views\0Volume first\0Compact\0Record analysis\0"))reset_layout=true;if(W::Button("Reset workspace"))reset_layout=true;}
        if(section("GRID / BOUNDARY OVERLAY",Role::Warning)){
            W::Checkbox("Physical grid",&grid_visible);ImGui::SameLine();W::Checkbox("Crosshairs",&crosshairs);
            if(W::Checkbox("Show boundary layers / walls",&boundaries))std::fill_n(fit_slices,3,true);
            if(boundaries){W::SliderFloat("Boundary tint opacity",&boundary_opacity,0.f,.4f,"%.2f");W::TextWrapped("Amber: actual external CPML cells. Outline: physical model. Halo is excluded.");}
            W::Checkbox("Project all source / receiver markers",&project_markers);if(project_markers)W::TextWrapped("投影模式：标记可能位于其他切片。关闭后仅显示最近层内的点。");
        }
        if(section("VOLUME / PERFORMANCE",Role::Display)){
            W::Checkbox("Auxiliary volume raymarch",&volume);
            int recipe=volume_recipe;if(W::Combo("Volume recipe",&recipe,"Balanced\0Vivid wavefronts\0Soft cloud\0"))apply_volume_recipe(recipe);
            W::SliderFloat("Volume gain (display only)",&volume_gain,.25f,32.f,"%.2fx",ImGuiSliderFlags_Logarithmic|ImGuiSliderFlags_AlwaysClamp);
            W::Checkbox("Size-consistent wave opacity",&volume_size_opacity);
            W::SliderFloat("Cloud opacity",&volume_opacity,.1f,8.f,"%.2f");W::SliderFloat("Cloud cutoff",&volume_threshold,0.f,.9f,"%.3f");
            W::SliderFloat("Ray samples / voxel",&volume_sampling,.5f,2.f,"%.2f",ImGuiSliderFlags_AlwaysClamp);
            W::SliderFloat("Wavefront sharpness",&volume_sharpness,.5f,3.f,"%.2f",ImGuiSliderFlags_AlwaysClamp);
            W::SliderInt("Display every N steps",&display_stride,1,16);W::TextDisabled("Display cadence preserves dt and receiver sampling.");
            W::TextWrapped("Wavefield/material display resources share 128 MiB; the volume scalar pair is limited to 109.5625 MiB. Only display caches are reduced when needed; closing a view releases its cache.");
            if(const auto model=shown_model()){const auto& grid=model->physical.grid;const wave3d::VolumeLayout source{grid.nx,grid.ny,grid.nz};
                for(int slot=0;slot<3;++slot)if(panels[slot+2]){const int axis=slot==0?1:slot==1?2:0;
                    const auto slice=wave3d::graphics::bounded_slice_layout(source,axis);
                    if(slice.nx<(axis==2?source.ny:source.nx)||slice.ny<(axis==0?source.ny:source.nz))
                        W::TextDisabled("Slice %s: %zu x %zu (display reduced)",slot==0?"X-Z":slot==1?"Y-Z":"X-Y",slice.nx,slice.ny);}}
#ifdef WAVE3D_ENABLE_CUDA
            if(views[3]&&views[3]->volume_material_bytes()){const auto cache=views[3]->volume_material_layout();
                W::Text("Volume %d x %d x %d | Output %d x %d pixels",int(cache.nx),int(cache.ny),int(cache.nz),views[3]->volume_output_width(),views[3]->volume_output_height());
                W::Text("Scalar cache %zu x %zu x %zu | view %s | all %s / 128 MiB",cache.nx,cache.ny,cache.nz,mib(views[3]->display_bytes()).c_str(),mib(wave3d::graphics::ScalarTarget::all_bytes()).c_str());}
#endif
        }
        if(section("VIEW NAVIGATION",Role::Navigation)){
            if(W::Button("Reset all slice views",{-1,0}))std::fill_n(fit_slices,3,true);
            if(W::Button("Reset orbit camera",{-1,0}))reset_volume_camera();
            W::TextWrapped("Slices: wheel zooms; middle drag pans; left click links positions. Volume: left drag orbits, right drag / wheel zooms, middle drag pans. R resets all views.");
        }
    }
    void display_legend(int page){
        if(section("COLOR / PHYSICAL SCALE",Role::Display,true)){
            if(page==0&&view_display_mode()!=2){const float scale=std::max(automatic?(hold?peak:statistics[component==4]):manual_range,1e-10f)/std::max(gain,.001f);
                gradient([&](float t){const auto& p=Seismic::wavePalette(palette);const float u=t*4;const int k=std::min(int(u),3);const float a=u-k;return std::array<float,3>{p[k][0]*(1-a)+p[k+1][0]*a,p[k][1]*(1-a)+p[k+1][1]*a,p[k][2]*(1-a)+p[k+1][2]*a};});
                const auto unit=component==4?"Pa":"m/s";
                const auto format_scale=[unit](float amplitude){return wave3d::ui::display_quantity(amplitude,unit,4);};
                ImGui::Text("%s ... %s",format_scale(component==3?0.f:-scale).c_str(),format_scale(scale).c_str());
                if(volume)W::Text("Volume x%.2f: %s ... %s",volume_gain,format_scale(component==3?0.f:-scale/volume_gain).c_str(),
                    format_scale(scale/volume_gain).c_str());}
            if(page==1&&view_display_mode()!=1){update_material_limits();const auto o=material_settings();gradient([&](float t){return material_color(t,o.palette,o.wave_palette,o.brightness);});W::Text("%s: %.3f ... %.3f %s",material_component==0?"Vp":material_component==1?"Vs":"Density",o.automatic_range?material_limits[0]:o.min,o.automatic_range?material_limits[1]:o.max,material_component==2?"kg/m3":"m/s");}
            if(view_display_mode()!=2&&display_revision==engine.revision)W::TextDisabled("Display step %zu | %.6g s",display_step,display_step*engine.record.dt);
        }
    }
    void freeze_material_range(){material_options.min=material_limits[0];material_options.max=material_limits[1];if(material_options.min==material_options.max){const float d=std::max(1.f,std::abs(material_options.min)*.001f);material_options.min-=d;material_options.max+=d;}material_options.automatic_range=false;}
#include "parameters_panel.inl"
#ifdef WAVE3D_ENABLE_CUDA
    void trim_volume_material(){if(views[3]&&(!volume||!panels[5]||screen!=AppScreen::SeisSim_3D||view_display_mode()==1||!views[3]->volume_model_matches(shown_model())))views[3]->release_volume_material();}
#endif
    wave3d::ViewOptions options(int axis,bool spatial){wave3d::ViewOptions o;o.component=component;o.axis=axis;o.fraction=slices[axis];o.gain=gain;o.range=std::max(manual_range,1e-12f);o.opacity=opacity;o.threshold=threshold;o.automatic=automatic;o.held_scale=hold?peak:0;o.volume=spatial;o.yaw=yaw;o.pitch=pitch;o.zoom=zoom;
        o.gamma=gamma;o.volume_gain=volume_gain;o.volume_opacity=volume_opacity;o.volume_threshold=volume_threshold;o.pan_x=pan_x;o.pan_y=pan_y;o.ray_samples=ray_samples;
        o.perspective=spatial;o.camera_distance=camera_distance;o.viewport_aspect=spatial?volume_aspect:0;
        o.volume_sampling=volume_sampling;o.volume_sharpness=volume_sharpness;o.size_consistent_opacity=volume_size_opacity;
        o.show_boundaries=spatial&&boundaries;o.boundary_opacity=boundary_opacity;
        o.reference_max=statistics[component==4];o.common_velocity_scale=true;o.unipolar_magnitude=true;o.density_transfer=true;
        o.composition=view_display_mode();o.material_enabled=o.composition!=1;o.material_palette=material_options.palette;
        if(o.material_enabled){update_material_limits();o.material_min=material_options.automatic_range?material_limits[0]:material_options.min;o.material_max=material_options.automatic_range?material_limits[1]:material_options.max;o.material_brightness=spatial||o.composition==2?1:material_options.brightness;o.model_opacity=model_opacity;}
        const auto& p=Seismic::wavePalette(palette);for(int k=0;k<5;++k)for(int j=0;j<3;++j)o.palette[k*3+j]=p[k][j];return o;}
#ifdef WAVE3D_ENABLE_CUDA
    bool visible_view(int slot)const{
        if(!panels[slot+2]||(slot==3&&!volume))return false;
        const auto* window=ImGui::FindWindowByName(AppUi::windowLabel(names[slot+2]));
        if(window&&(window->Collapsed||window->Hidden))return false;
        return !window||!window->DockIsActive||window->DockTabIsVisible;
    }
    void update_display_views(bool force=false){
        trim_volume_material();
        if(!engine.ready()||view_display_mode()==2)return;
        update_material_limits();
        const std::array<float,37> controls{float(component),float(palette),gain,manual_range,opacity,threshold,float(automatic),float(hold),yaw,pitch,zoom,gamma,volume_gain,volume_opacity,volume_threshold,pan_x,pan_y,float(ray_samples),slices[0],slices[1],slices[2],float(display_mode),float(volume),float(boundaries),
            float(material_component),float(material_options.palette),material_options.automatic_range?material_limits[0]:material_options.min,material_options.automatic_range?material_limits[1]:material_options.max,model_opacity,material_options.brightness,
            camera_distance,volume_sampling,volume_sharpness,float(volume_size_opacity),volume_aspect,float(volume_recipe),boundary_opacity};
        const bool due=display_pending||display_revision!=engine.revision||engine.steps_done<display_step||engine.steps_done-display_step>=std::size_t(display_stride)||!engine.running;
        if(!force&&!due&&controls==submitted_controls)return;
        bool any=false;for(int i=0;i<4;++i)any|=bool(views[i])&&visible_view(i);
        if(!any)for(int i=0;i<4;++i)if(visible_view(i)){view(i);any=true;break;}
        // A hidden/temporarily redocking workspace accepts edits without
        // extracting invisible fields. Keep a separate dirty flag so the
        // next visible frame cannot mistake them for already drawn controls.
        if(!any){submitted_controls=controls;display_pending=true;return;}
        if(statistics_revision!=engine.revision){std::fill_n(unit_peaks,2,0.f);peak=0;statistics_revision=engine.revision;statistics_step=std::numeric_limits<std::size_t>::max();}
        if(statistics_step!=engine.steps_done){std::fill_n(statistics_valid,2,false);statistics_step=engine.steps_done;}
        const int unit=component==4;
        std::array<wave3d::ScalarExtractionRequest,4> requests{};std::array<wave3d::ViewOptions,4> settings{};
        std::array<int,4> slots{};std::size_t count=0;bool extract=false;
        wave3d::graphics::ScalarTarget::FrameScope frame_scope;
        for(int i=0;i<4;++i)if(views[i]&&visible_view(i)){
            if(i==3&&display_mode!=1)views[i]->prepare_volume_material(shown_model(),material_component,boundaries);
            if(i<3&&display_mode!=1){const int axis=i==0?1:i==1?2:0;views[i]->material(shown_model(),axis,slices[axis],material_settings());}
            slots[count]=i;settings[count]=options(i==0?1:i==1?2:i==2?0:1,i==3);
            requests[count]=views[i]->prepare_scalar_batch(engine,settings[count]);extract|=requests[count].extract;++count;
        }
        const bool measure=!statistics_valid[unit];
        if(count&&(extract||measure)){
            const float measured=wave3d::CudaInterop::write_scalar_batch(engine.solver()->device_wavefield_view(),requests.data(),count,unit?4:3,measure);
            if(measure){statistics[unit]=measured;statistics_valid[unit]=true;++statistics_scans;}
            for(std::size_t j=0;j<count;++j)views[slots[j]]->commit_scalar_batch(engine,settings[j],requests[j].extract);
        }
        unit_peaks[unit]=std::max(unit_peaks[unit],statistics[unit]);peak=hold?unit_peaks[unit]:statistics[unit];
        for(std::size_t j=0;j<count;++j){const int slot=slots[j];settings[j].reference_max=statistics[unit];settings[j].held_scale=hold?peak:0;
            views[slot]->draw_scalar_batch(engine,settings[j],statistics[unit]);rendered_steps[slot]=engine.steps_done;rendered_revisions[slot]=engine.revision;}
        display_step=engine.steps_done;display_revision=engine.revision;submitted_controls=controls;display_pending=false;
    }
    void update_image(int slot){view(slot);update_display_views(rendered_revisions[slot]!=engine.revision||rendered_steps[slot]!=display_step);
    }
#endif
#include "slice_panel.inl"
    ImVec2 project(float x,float y,float z,ImVec2 at,ImVec2 size,const wave3d::Grid3D& g,bool domain_coordinates=false){
        const wave3d::graphics::PerspectiveOrbitCamera camera{double(yaw),double(pitch),double(camera_distance),double(pan_x),double(pan_y)};
        const auto domain=wave3d::volume_display_domain(g,boundaries);
        glm::dvec3 centered{double(x),double(y),double(z)};
        if(boundaries&&!domain_coordinates){
            const std::array<std::size_t,3> physical{g.nx,g.ny,g.nz},counts{domain.layout.nx,domain.layout.ny,domain.layout.nz};
            for(int axis=0;axis<3;++axis)centered[axis]=counts[axis]>1?
                ((centered[axis]+.5)*double(physical[axis]-1)+double(domain.physical_offset[axis]))/double(counts[axis]-1)-.5:0;
        }
        const auto point=camera.project(centered,{double(domain.layout.nx),double(domain.layout.ny),double(domain.layout.nz)},
            {double(at.x),double(at.y)},{double(size.x),double(size.y)});
        return{float(point.x),float(point.y)};
    }
    void volume_panel(){if(W::SmallButton("Reset camera"))reset_volume_camera();ImGui::SameLine();W::TextDisabled("左键旋转 / 右键或滚轮缩放 / 中键平移");if(!volume){W::TextWrapped("体视图已关闭，求解继续运行。");views[3].reset();return;}const auto model=shown_model();if(!model)return;
#ifdef WAVE3D_ENABLE_CUDA
        if(gpu.success&&view_display_mode()!=1)action([&]{view(3).prepare_volume_material(model,material_component,boundaries);},false);
        if(views[3]&&views[3]->volume_material_bytes()){
            const auto cache_layout=views[3]->volume_material_layout();const auto& grid=model->physical.grid;
            const auto source=wave3d::volume_display_domain(grid,boundaries).layout;
            if(cache_layout.nx!=source.nx||cache_layout.ny!=source.ny||cache_layout.nz!=source.nz){ImGui::PushStyleColor(ImGuiCol_Text,AppUi::functionColor(Role::Warning));W::TextWrapped("Display cache reduced; model %zu x %zu x %zu, picking and solver resolution unchanged.",grid.nx,grid.ny,grid.nz);ImGui::PopStyleColor();}
        }
#endif
        const auto available=ImGui::GetContentRegionAvail();const ImVec2 size{std::max(1.f,available.x),std::max(1.f,available.y)};
        const auto at=ImGui::GetCursorScreenPos();volume_aspect=size.x/size.y;
        const auto pixels=wave3d::graphics::volume_output_size(size.x,size.y,ImGui::GetIO().DisplayFramebufferScale.x,ImGui::GetIO().DisplayFramebufferScale.y);
#ifdef WAVE3D_ENABLE_CUDA
        if(gpu.success)
        action([&]{if(view(3).set_volume_output(pixels.width,pixels.height))display_pending=true;},false);
#else
        (void)pixels;
#endif
        ImGui::InvisibleButton("Orbit",size,ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonRight|ImGuiButtonFlags_MouseButtonMiddle);
        const bool hovered=ImGui::IsItemHovered();if(hovered||ImGui::IsItemActive()){const auto& io=ImGui::GetIO();
            if(hovered)camera_distance=std::clamp(camera_distance*std::exp(-io.MouseWheel*.15f),1.f,8.f);
            if(ImGui::IsMouseDragging(ImGuiMouseButton_Left)){yaw-=io.MouseDelta.x*.008f;pitch=std::clamp(pitch+io.MouseDelta.y*.008f,-1.45f,1.45f);}
            if(ImGui::IsMouseDragging(ImGuiMouseButton_Right))camera_distance=std::clamp(camera_distance*std::exp(io.MouseDelta.y*.01f),1.f,8.f);
            if(ImGui::IsMouseDragging(ImGuiMouseButton_Middle)){pan_x-=io.MouseDelta.x*.002f;pan_y+=io.MouseDelta.y*.002f;}}
        auto* draw=ImGui::GetWindowDrawList();draw->AddRectFilled(at,{at.x+size.x,at.y+size.y},AppUi::color(AppUi::palette().background));
        draw->PushClipRect(at,{at.x+size.x,at.y+size.y},true);
#ifdef WAVE3D_ENABLE_CUDA
        if(gpu.success)action([&]{bool rendered=false;
            if(engine.ready()&&view_display_mode()!=2){update_image(3);rendered=true;}
            else if(view_display_mode()!=1){auto o=options(1,true);o.composition=2;o.reference_max=0;view(3).update_material_volume(model,o);rendered=true;}
            if(rendered&&view(3).wave_texture())draw->AddImage(ImTextureRef(ImTextureID(view(3).wave_texture())),at,{at.x+size.x,at.y+size.y},{0,1},{1,0});},false);
#endif
        const auto& g=model->physical.grid;for(int axis=0;axis<3;++axis)for(int a=0;a<2;++a)for(int b=0;b<2;++b){float p[3]{-.5f,-.5f,-.5f},q[3]{-.5f,-.5f,-.5f};p[axis]=-.5f;q[axis]=.5f;p[(axis+1)%3]=q[(axis+1)%3]=a-.5f;p[(axis+2)%3]=q[(axis+2)%3]=b-.5f;draw->AddLine(project(p[0],p[1],p[2],at,size,g),project(q[0],q[1],q[2],at,size,g),IM_COL32(65,120,120,180));}
        if(boundaries)for(int axis=0;axis<3;++axis)for(int a=0;a<2;++a)for(int b=0;b<2;++b){float p[3]{-.5f,-.5f,-.5f},q[3]{-.5f,-.5f,-.5f};q[axis]=.5f;p[(axis+1)%3]=q[(axis+1)%3]=a-.5f;p[(axis+2)%3]=q[(axis+2)%3]=b-.5f;draw->AddLine(project(p[0],p[1],p[2],at,size,g,true),project(q[0],q[1],q[2],at,size,g,true),IM_COL32(199,135,51,200));}
        if(grid_visible)for(int i=1;i<10;++i){const float t=i*.1f-.5f;draw->AddLine(project(t,-.5f,-.5f,at,size,g),project(t,.5f,-.5f,at,size,g),IM_COL32(70,110,105,40));draw->AddLine(project(-.5f,t,-.5f,at,size,g),project(.5f,t,-.5f,at,size,g),IM_COL32(70,110,105,40));}draw->AddText(project(.55f,-.5f,-.5f,at,size,g),IM_COL32(50,95,95,255),"X");draw->AddText(project(-.5f,.55f,-.5f,at,size,g),IM_COL32(50,95,95,255),"Y");draw->AddText(project(-.5f,-.5f,.55f,at,size,g),IM_COL32(50,95,95,255),"Z");draw->PopClipRect();
    }
    void traces(){
        trace_panel.draw_source_selector(trace_source,engine.external_record.has_value());
        const bool external=trace_source&&engine.external_record.has_value();
        const auto& record=external?*engine.external_record:engine.record;
        TraceRecordStatus status;status.source_label=external?(engine.external_provenance.known?(engine.external_provenance.resampled?"RESAMPLED":"NATIVE"):"Imported"):"Live / captured";
        status.live=!external&&engine.ready()&&!engine.finished();
        if(external){if(engine.external_provenance.known)status.native_samples=engine.external_provenance.original_samples;else status.native_samples=std::nullopt;}
        preview([&]{trace_panel.draw(record,external?engine.external_record_revision:engine.revision,status);});
        if(!record.samples){ImGui::BeginDisabled(background.busy());if(button("Import record",Role::Acquisition))file_operation([&]{const auto p=dialog(false,2);if(!p.empty())import_record_async(p);});
            ImGui::BeginDisabled(!can_capture());if(button("Fire + capture",Role::Acquisition))action([&]{initialize_async(true,true);});ImGui::EndDisabled();ImGui::EndDisabled();}
        if(trace_panel.request_record_focus){trace_panel.request_record_focus=false;layout=3;reset_layout=true;}
    }
    void seed_dock(ImGuiID id,ImVec2 size){proportional_dock.reset();ImGui::DockBuilderRemoveNode(id);ImGui::DockBuilderAddNode(id,ImGuiDockNodeFlags_DockSpace);ImGui::DockBuilderSetNodeSize(id,size);auto center=id;
        const auto left=ImGui::DockBuilderSplitNode(center,ImGuiDir_Left,configuration_width_fraction,nullptr,&center);
        ImGui::DockBuilderDockWindow(AppUi::windowLabel(names[0]),left);
        if(auto* node=ImGui::DockBuilderGetNode(left))node->LocalFlags|=ImGuiDockNodeFlags_NoTabBar|ImGuiDockNodeFlags_NoResizeX;
        if(layout==2){for(int i=2;i<7;++i)ImGui::DockBuilderDockWindow(AppUi::windowLabel(names[i]),center);}
        else if(layout==3){const auto top=ImGui::DockBuilderSplitNode(center,ImGuiDir_Up,.3f,nullptr,&center);for(int i=2;i<6;++i)ImGui::DockBuilderDockWindow(AppUi::windowLabel(names[i]),top);ImGui::DockBuilderDockWindow(AppUi::windowLabel(names[6]),center);}
        else{const float minimum_trace_height=ImGui::GetFrameHeight()*3+ImGui::GetTextLineHeight()*2+ImGui::GetStyle().WindowPadding.y*2;
            const float trace_fraction=std::clamp(minimum_trace_height/std::max(1.f,size.y),.25f,.5f);
            const auto bottom=ImGui::DockBuilderSplitNode(center,ImGuiDir_Down,trace_fraction,nullptr,&center);ImGui::DockBuilderDockWindow(AppUi::windowLabel(names[6]),bottom);auto middle=ImGui::DockBuilderSplitNode(center,ImGuiDir_Left,layout==1?.38f:.5f,nullptr,&center);
            if(layout==1){for(int i=2;i<5;++i)ImGui::DockBuilderDockWindow(AppUi::windowLabel(names[i]),middle);ImGui::DockBuilderDockWindow(AppUi::windowLabel(names[5]),center);}
            else{auto ml=ImGui::DockBuilderSplitNode(middle,ImGuiDir_Down,.5f,nullptr,&middle),mr=ImGui::DockBuilderSplitNode(center,ImGuiDir_Down,.5f,nullptr,&center);ImGui::DockBuilderDockWindow(AppUi::windowLabel(names[2]),middle);ImGui::DockBuilderDockWindow(AppUi::windowLabel(names[3]),center);ImGui::DockBuilderDockWindow(AppUi::windowLabel(names[4]),ml);ImGui::DockBuilderDockWindow(AppUi::windowLabel(names[5]),mr);}}
        ImGui::DockBuilderFinish(id);std::fill_n(panels,8,true);reset_layout=false;focus_controls=2;}
    void manual(){const auto* v=ImGui::GetMainViewport();ImGui::SetNextWindowPos(v->WorkPos);ImGui::SetNextWindowSize(v->WorkSize);W::Begin("Wave3D help",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoMove);
        if(W::Button("Home")){enter(AppScreen::Intro0);ImGui::End();return;}ImGui::Separator();
        if(screen==AppScreen::SeisSim_GPU){W::SeparatorText("2D workspace (reserved)");W::TextWrapped("二维正交剖面入口已预留。本版本只运行三维 CUDA 求解器。");
            if(button("Open 3D workspace",Role::Navigation))enter(AppScreen::SeisSim_3D);ImGui::End();return;}
        W::TextWrapped("Wave3D 操作说明");
        W::TextWrapped("1. 设置网格、介质、边界，或载入 S3DM 模型。\n2. 用网格索引设置震源与接收器，重建三维会话。\n3. 运行、暂停、单步，查看切片、体视图与接收记录。\n4. 设置输出采样间隔与目标数；激发采集从初始波场开始。\n5. 保存原始/重采样 W3DR，或可精确表达时钟的 SEG-Y；另可导出几何 CSV、S3DM、VTI 和 .w3d 配置。\n\n空格：运行/暂停，N：单步，C：重置波场，R：重置视图，G：网格，V：体视图，F1：帮助。\n\n显示增益与 AGC 不改变原始样本。已有文件不会被覆盖。");ImGui::End();}
    // Exercise real panel wiring while the numeric validation keeps its own independent oracle.
    void exercise_display(int frame){
        if(frame<28){trace_panel.selection_mode=frame%5;trace_panel.style=frame%5;trace_panel.component=frame%3;
            trace_panel.processing.agc.enabled=frame%2!=0;trace_panel.processing.agc.strength=.5;trace_panel.normalize_each=frame%3!=0;}
        select_component(frame%5);display_mode=frame%3;automatic=frame%2==0;hold=frame%4==0;
        volume=frame%8!=7;panels[5]=frame%16!=15;
        if(frame==31){volume=true;panels[5]=true;display_mode=0;}
        manual_range=component==4?1000:.001f;gain=frame%2?1.8f:.8f;gamma=frame%2?.6f:1.2f;
        material_component=frame%3;material_options.palette=frame%5;material_options.brightness=frame%2?.5f:1;
        update_material_limits();if(frame%2)freeze_material_range();else material_options.automatic_range=true;
        boundaries=frame%2;crosshairs=frame%3!=0;project_markers=frame%7==0;
        ray_samples=frame%2?32:256;volume_gain=frame%2?3.f:1.f;volume_opacity=frame%2?2.f:.5f;volume_threshold=.01f;
        pan_x=frame%2?.1f:-.1f;pan_y=-pan_x;display_stride=frame%2?1:8;
#ifdef WAVE3D_ENABLE_CUDA
        // A running session below the stride threshold must still accept changed display controls.
        engine.running=true;update_display_views();engine.running=false;
        if(display_mode!=2&&(submitted_controls[0]!=float(component)||submitted_controls[16]!=pan_y))throw std::runtime_error("Display stride suppressed changed controls");
#endif
        slices[0]=slice_fraction(frame%int(shown_model()->physical.grid.nz),int(shown_model()->physical.grid.nz));
        panels[1]=true;fold=1;
    }
#include "workspace_views.inl"
#include "workspace_diagnostics.inl"
#include "scientific_plot_ui.inl"
    void workspace(){
        sync_model_page();
        sync_source_page();
        sync_receiver_page();
        sync_record_output_page();
        sync_solver_page();
        refresh_experiment_preflight();
        wave3d::ui::ConsoleView view;view.ready=engine.ready();
        view.can_preflight=can_experiment_preflight();view.preflight_hint=experiment_preflight_hint();
        // This console controls the existing active session, even if a separate
        // draft has been edited. It never applies that draft implicitly.
        view.can_toggle=!engine.error&&((experiment_preflight_current()&&can_start_run(true))||can_pause_resume());
        view.can_reset=engine.ready()&&gpu.success&&!background.busy();
        view.can_step=!engine.error&&can_step_run(true)&&(control_started||engine.steps_done>0||experiment_preflight_current());
        view.expected_total=std::size_t(std::max(1,engine.draft.steps));
        view.continue_run=can_pause_resume()&&!engine.running;
        view.step=engine.steps_done;view.total=view.ready?engine.planned_steps():0;
        view.time=view.ready?engine.steps_done*engine.record.dt:0;
        using Status=wave3d::ui::RunStatus;
        view.status=engine.error||experiment_preflight_failed?Status::Error:background.busy()?Status::Working:!view.ready?(engine.model?Status::Setup:Status::NoSession):
            engine.stopped?Status::Stopped:engine.finished()?Status::Complete:engine.running?Status::Running:
            engine.steps_done?Status::Paused:experiment_preflight_current()?Status::Ready:Status::Setup;
        view.message=engine.error?engine.message.c_str():"";
        if(!engine.error&&!record_output_page().message.empty())view.message=record_output_page().message.c_str();
        if(!engine.error&&!experiment_preflight_message.empty())view.message=experiment_preflight_message.c_str();
        if(!engine.error&&!workspace_error.empty())view.message=workspace_error.c_str();
        switch(seven_regions.draw(view)){
        case wave3d::ui::ConsoleAction::Preflight:experiment_preflight();break;
        case wave3d::ui::ConsoleAction::Toggle:action([&]{if(can_pause_resume())pause_resume_run();else start_preflighted_run();});break;
        case wave3d::ui::ConsoleAction::Reset:action([&]{if(view.can_reset){engine.cancel();reset_run();}});break;
        case wave3d::ui::ConsoleAction::Step:action([&]{if(control_started||engine.steps_done>0||experiment_preflight_current())single_step_run(true);});break;
        default:break;
        }
    }
    void legacy_workspace(){
        if(!background.busy()&&shortcuts_available()&&!ImGui::GetIO().KeyShift&&ImGui::IsKeyPressed(ImGuiKey_Tab,false)){enter(AppScreen::Intro0);return;}
#ifdef WAVE3D_ENABLE_CUDA
        trim_volume_material();
#endif
        const auto current_model=shown_model();if(fitted_model.lock()!=current_model){std::fill_n(fit_slices,3,true);fitted_model=current_model;}
        const auto* v=ImGui::GetMainViewport();ImGui::SetNextWindowPos(v->WorkPos);ImGui::SetNextWindowSize(v->WorkSize);ImGui::SetNextWindowViewport(v->ID);ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(12,10));
        constexpr auto host_flags=ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBringToFrontOnFocus|ImGuiWindowFlags_MenuBar;
        W::Begin("Wave3D Dock Host",nullptr,host_flags);
        if(workspace_header()){enter(AppScreen::Intro0);ImGui::End();ImGui::PopStyleVar();return;}
        execution_toolbar();workspace_configuration_status();
        workspace_menu();
        const auto id=ImGui::GetID("Wave3D.Dockspace");const ImVec2 size{ImGui::GetContentRegionAvail().x,std::max(100.f,ImGui::GetContentRegionAvail().y-ImGui::GetTextLineHeightWithSpacing()*2-10)};
        if(reset_layout||!ImGui::DockBuilderGetNode(id))seed_dock(id,size);
        proportional_dock.prepare(ImGui::DockBuilderGetNode(id),size);ImGui::DockSpace(id,size);
        proportional_dock.capture(ImGui::DockBuilderGetNode(id));
        ImGui::End();ImGui::PopStyleVar();
        hover_valid=false;
        for(int i=0;i<7;++i){if(i==1)continue;if(!panels[i]){if(i>=2&&i<=5)views[i-2].reset();continue;}if(i==0&&(focus_controls||testing_display))ImGui::SetNextWindowFocus();bool visible=false;
            {const Role roles[]{Role::Simulation,Role::Display,Role::Display,Role::Display,Role::Display,Role::Display,Role::Acquisition,Role::Simulation};AppUi::FunctionStyleScope colors(roles[i]);visible=W::Begin(names[i],&panels[i]);}
            if(visible){W::FieldLayoutScope fields(i<=1||i==7);
                if(i==0)configuration_controls();
                else if(i>=2&&i<=4)slice_panel(i-2);else if(i==5)volume_panel();else if(i==6)traces();}
            ImGui::End();}
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(12,10));W::Begin("Wave3D Dock Host",nullptr,host_flags);
        workspace_probe_status();W::TextColored(engine.error?AppUi::functionColor(Role::Danger):AppUi::palette().muted,"%s",AppUi::text(engine.message.c_str()));
        if(ImGui::IsItemHovered())W::SetTooltip("%s",engine.message.c_str());ImGui::End();ImGui::PopStyleVar();
        fold=-1;if(focus_controls>0)--focus_controls;workspace_shortcuts();shortcut_help();
    }
    void draw(int width,int height){
        // The reused file-task poller clears its generic error on success.
        // A read-only plot snapshot must never clear a numerical failure.
        const bool preserve_plot_error=scientific_snapshotting&&engine.error;
        const auto preserved_message=preserve_plot_error?engine.message:std::string{};
        poll_background();
        if(scientific_snapshotting&&!background.busy())scientific_snapshotting=false;
        if(preserve_plot_error){engine.error=true;engine.message=preserved_message;}
        if(scientific_exporter.poll()&&!engine.error)engine.message=scientific_exporter.message();
        sync_execution_clock();
        if(width!=window_width||height!=window_height){window_width=width;window_height=height;std::fill_n(fit_slices,3,true);}
#ifdef WAVE3D_ENABLE_CUDA
        if(gpu.success&&ImGui::GetTime()>refresh_memory){cudaMemGetInfo(&free_vram,&total_vram);refresh_memory=ImGui::GetTime()+1;}
#endif
        if(screen==AppScreen::Intro0){ImGui::BeginDisabled(background.busy());const auto next=drawHomeScreen(gpu,width,height);ImGui::EndDisabled();if(next!=AppScreen::Intro0)enter(next);}else if(screen==AppScreen::SeisSim_3D){if(engine.running&&!background.busy())action([&]{engine.tick();},false);
#ifdef WAVE3D_ENABLE_CUDA
            diagnose_wavefield();
#endif
            action([&]{sync_workspace_model();},false);
            sync_execution_clock();
            poll_record_output();
            if(!background.busy()&&!previewing_imported_model()&&engine.sequence_task())file_operation([&]{sequence_async();});
            workspace();}else manual();
        draw_scientific_export_dialog();
        task_controls();
    }
};
}
#include "background_validation.hpp"
#include "ui_alignment_validation.hpp"
#include "source_editor_validation.hpp"
#include "rendering_performance_validation.hpp"
#include "layout_resize_validation.hpp"
#include "capacity_validation.hpp"

int main(int argc,char** argv){
#ifdef WAVE3D_ENABLE_CUDA
    if(argc==2&&std::strcmp(argv[1],"--solver-precision")==0){std::printf("propagation_precision=%d\n",wave3d::cuda::CudaForwardSession::propagation_precision_id());return 0;}
#endif
    if(!AppUi::validateLanguageCatalog()){std::fprintf(stderr,"Invalid interface translation catalog\n");return 1;}
    const std::string arg=argc>1?argv[1]:"";
    bool native_ui_debug=false;
    auto ui_directory=getExecutableDirectory();
    if(arg=="--ui-native-debug"){
#ifdef WAVE3D_UI_DEV_TOOLS
        if(argc!=3){std::fprintf(stderr,"Usage: --ui-native-debug <isolated-layout-directory>\n");return 2;}
        native_ui_debug=true;ui_directory=std::filesystem::absolute(std::filesystem::u8path(argv[2])).lexically_normal();
        std::error_code ec;std::filesystem::create_directories(ui_directory,ec);
        if(ec){std::fprintf(stderr,"Cannot create isolated layout directory\n");return 2;}
        if(std::filesystem::equivalent(ui_directory,getExecutableDirectory(),ec)){
            std::fprintf(stderr,"Use a separate layout directory for UI debugging\n");return 2;
        }
#else
        std::fprintf(stderr,"UI development tools require WAVE3D_UI_DEV_TOOLS=ON\n");return 2;
#endif
    }
    const bool resize_test=arg=="--layout-resize-test";
    const bool source_editor_test=arg=="--source-editor-test";
    if(source_editor_test&&argc>3)return 2;
    const bool record_clock_test=arg=="--record-output-clock-test";
    if(record_clock_test&&argc!=3)return 2;
    const bool capacity_test=arg=="--capacity-probe";
    const bool import_preview_test=arg=="--model-import-preview-test";
    if(import_preview_test&&(argc<3||argc>4))return 2;
    if(arg=="--interop-test"||arg=="--solver-smoke"||arg=="--solver-capture"||arg=="--memory"||arg=="--capture"||arg=="--smoke")return legacy_main(argc,argv);
    const bool rendering_performance_test=arg=="--rendering-performance-test",alignment_test=arg=="--ui-alignment-test",background_test=arg=="--background-test"||import_preview_test,view_test=arg=="--view-test",scalar_test=arg=="--scalar-test",performance_test=arg=="--performance-test",soak_test=arg=="--soak-test",display_test=arg=="--display-controls-test",smoke=arg=="--workspace-smoke",paper_capture=arg=="--workspace-paper-capture",workspace_capture=arg=="--workspace-capture"||paper_capture,home_capture=arg=="--home-capture",bounded=capacity_test||resize_test||smoke||workspace_capture||home_capture||view_test||scalar_test||performance_test||soak_test||display_test||background_test||alignment_test||rendering_performance_test||source_editor_test||record_clock_test;
    if((workspace_capture||home_capture)&&argc!=3&&argc!=5)return 2;
    int requested_width=1600,requested_height=1000;
    if((workspace_capture||home_capture)&&argc==5){try{requested_width=std::stoi(argv[3]);requested_height=std::stoi(argv[4]);}catch(...){return 2;}
        if(requested_width<640||requested_width>4096||requested_height<480||requested_height>2160)return 2;}
    glfwSetErrorCallback([](int c,const char* text){std::fprintf(stderr,"GLFW %d: %s\n",c,text);});if(!glfwInit())return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR,3);glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR,3);glfwWindowHint(GLFW_OPENGL_PROFILE,GLFW_OPENGL_CORE_PROFILE);if(bounded&&!rendering_performance_test)glfwWindowHint(GLFW_VISIBLE,GLFW_FALSE);
    auto* window=glfwCreateWindow(requested_width,requested_height,"Wave3D",nullptr,nullptr);if(!window){glfwTerminate();return 1;}glfwMakeContextCurrent(window);glfwSwapInterval(bounded?0:1);
    glfwSetWindowSizeLimits(window,960,600,GLFW_DONT_CARE,GLFW_DONT_CARE);
    try{(void)wave3d::graphics::initialize_gl();}catch(const std::exception& e){std::fprintf(stderr,"OpenGL initialization: %s\n",e.what());glfwDestroyWindow(window);glfwTerminate();return 1;}
    float scale_x=1,scale_y=1;glfwGetWindowContentScale(window,&scale_x,&scale_y);
    const float ui_scale=std::max(scale_x,scale_y)>0?std::max(scale_x,scale_y):1.f;
    IMGUI_CHECKVERSION();ImGui::CreateContext();
    wave3d::ui::Appearance::initialize(ui_directory,ui_scale);
    ImPlot::CreateContext();auto& io=ImGui::GetIO();
    const auto settings=(ui_directory/"wave3d_seven_regions.ini").u8string();io.IniFilename=bounded?nullptr:settings.c_str();
    try{wave3d::ui::Fonts::load();}catch(const std::exception& e){std::fprintf(stderr,"UI fonts: %s\n",e.what());ImPlot::DestroyContext();ImGui::DestroyContext();glfwDestroyWindow(window);glfwTerminate();return 1;}
    if(bounded)std::printf("Workspace content scale: %.3f x %.3f; base font=18 logical, Chinese/Font Awesome, font DPI scale=%.3f\n",double(scale_x),double(scale_y),double(ui_scale));
    AppUi::initializeLanguage();if(!std::filesystem::exists(getExecutableDirectory()/"ui_language.ini"))AppUi::setLanguage(AppUi::Language::Chinese,false);
    AppUi::initializeTheme(); // Retain the preference for legacy semantic colors; native style application is guarded.
    if(paper_capture)AppUi::setLanguage(AppUi::Language::Chinese,false);
    if(!ImGui_ImplGlfw_InitForOpenGL(window,true)||!ImGui_ImplOpenGL3_Init("#version 330")){glfwDestroyWindow(window);glfwTerminate();return 1;}
    int code=0;try{GpuInfo gpu;
#ifdef WAVE3D_ENABLE_CUDA
        try{const auto name=wave3d::select_cuda_gl_device();gpu.success=true;std::snprintf(gpu.name,sizeof(gpu.name),"%s",name.c_str());}catch(const std::exception& e){std::snprintf(gpu.name,sizeof(gpu.name),"%s",e.what());}
#endif
        if(capacity_test){
#ifdef WAVE3D_ENABLE_CUDA
            if(!gpu.success)throw std::runtime_error(gpu.name);
            if(argc<10||argc>12)throw std::invalid_argument("Capacity probe expects nx ny nz steps pml free_top receivers mode(-1 estimate,0 solver,1 GUI) [model_kind [source_z_grid]]");
            const int free_top=std::stoi(argv[7]);if(free_top!=0&&free_top!=1)throw std::invalid_argument("Capacity free_top must be 0 or 1");
            workbench::Application app(gpu);code=workbench::validate_capacity(app,window,std::stoi(argv[2]),std::stoi(argv[3]),std::stoi(argv[4]),std::stoi(argv[5]),std::stoi(argv[6]),free_top!=0,std::stoi(argv[8]),std::stoi(argv[9]),argc>=11?std::stoi(argv[10]):1,argc==12?std::stod(argv[11]):-1);
#else
            throw std::runtime_error("Capacity probe requires the real CUDA backend");
#endif
        }
        else if(source_editor_test)workbench::validate_source_editor(window,argc==3?std::filesystem::u8path(argv[2]):std::filesystem::path{});
        else if(record_clock_test){
            if(!gpu.success)throw std::runtime_error(gpu.name);
            workbench::Application app(gpu);workbench::validate_record_clock_ui(app,window,std::filesystem::u8path(argv[2]));
        }
        else if(resize_test){workbench::Application app(gpu);workbench::validate_layout_resize(app,window);}
        else if(background_test||alignment_test||rendering_performance_test){
#ifdef WAVE3D_ENABLE_CUDA
            if(!gpu.success)throw std::runtime_error(gpu.name);workbench::Application app(gpu);
            if(rendering_performance_test)workbench::validate_rendering_performance(app,window);else if(alignment_test)workbench::validate_ui_alignment(app,window,argc==3?std::filesystem::u8path(argv[2]):std::filesystem::path{});
            else workbench::validate_background_ui(app,window,import_preview_test?std::filesystem::u8path(argv[2]):std::filesystem::path{},import_preview_test&&argc==4?std::filesystem::u8path(argv[3]):std::filesystem::path{});
#else
            throw std::runtime_error("Background session validation requires CUDA");
#endif
        }else if(view_test||scalar_test||performance_test||soak_test){
#ifdef WAVE3D_ENABLE_CUDA
            if(!gpu.success)throw std::runtime_error(gpu.name);if(soak_test)workbench::validate_soak_views();else if(performance_test)workbench::validate_performance_views();else if(scalar_test){workbench::validate_scalar_views();workbench::validate_native_scalar_slices();workbench::validate_scalar_frame_scope();workbench::validate_scalar_batch();workbench::validate_volume_perspective();workbench::validate_cpml_volume();}else workbench::validate_views();
#else
            throw std::runtime_error("View validation requires a CUDA build");
#endif
        }else{
        workbench::Application app(gpu);app.screen=AppScreen::SeisSim_3D;if(smoke||workspace_capture){if(gpu.success){app.engine.initialize();app.engine.running=true;}else app.engine.prepare();}
        else if(arg=="--solver-demo"){app.screen=AppScreen::SeisSim_3D;app.initialize_async(true,gpu.success);}
        if(paper_capture){app.layout=0;app.reset_layout=true;app.reset_display();}
#ifdef WAVE3D_UI_DEV_TOOLS
        app.seven_regions.developer_tools=native_ui_debug;
#else
        (void)native_ui_debug;
#endif
#ifdef WAVE3D_ENABLE_CUDA
        std::unique_ptr<wave3d::ElasticWavefield> display_before;
        std::array<std::vector<float>,3> display_raw;
        std::vector<std::unique_ptr<wave3d::graphics::ScalarTarget>> display_budget_fillers;
        std::uint64_t display_revision=0;std::size_t display_samples=0;double display_dt=0,display_first=0;
        if(display_test){if(!gpu.success)throw std::runtime_error(gpu.name);auto& c=app.engine.draft;c.nx=32;c.ny=24;c.nz=32;c.pml=6;c.steps=259;c.batch=64;c.automatic_dt=false;
            c.source[0]=155;c.source[1]=115;c.source[2]=90;c.rx=8;c.receiver_origin[1]=115;app.screen=AppScreen::SeisSim_3D;app.layout=0;app.testing_display=true;
            app.engine.initialize();app.engine.running=true;while(app.engine.running)app.engine.tick();
            display_before=std::make_unique<wave3d::ElasticWavefield>(app.engine.solver()->grid());app.engine.solver()->download_wavefield(*display_before);
            display_raw=app.engine.record.values;display_revision=app.engine.revision;display_samples=app.engine.record.samples;display_dt=app.engine.record.dt;display_first=workbench::record_first_time(app.engine.record);
            // A failed independent file operation reports its error without
            // cancelling an otherwise valid running shot sequence.
            app.engine.running=app.engine.sequence=true;
            app.file_operation([&]{app.engine.import_record(getExecutableDirectory()/"wave3d-v2.exe"/"not-a-directory.w3dr");});
            if(!app.engine.running||!app.engine.sequence||!app.engine.error||!app.engine.ready())throw std::runtime_error("Failed record import cancelled the numerical session");
            app.engine.running=app.engine.sequence=app.engine.error=false;
        }
#else
        if(display_test)throw std::runtime_error("Display control validation requires CUDA");
#endif
        int frames=0;while(!glfwWindowShouldClose(window)){glfwPollEvents();
            glfwGetWindowContentScale(window,&scale_x,&scale_y);
            const float frame_scale=std::max(scale_x,scale_y);
            if(frame_scale>0&&std::abs(frame_scale-wave3d::ui::Appearance::scale)>.01f)wave3d::ui::Appearance::apply(wave3d::ui::Appearance::selected,frame_scale);
            if(display_test){
#ifdef WAVE3D_ENABLE_CUDA
                if(frames==6)display_budget_fillers.clear();
#endif
                app.exercise_display(frames);
#ifdef WAVE3D_ENABLE_CUDA
                // Exercise the real slice-panel failure boundary without filling
                // VRAM or changing the solver: one bounded display takes the
                // remaining shared cache allowance while a slice is reopened.
                if(frames==4){for(int slot=0;slot<4;++slot)app.view(slot);app.update_display_views(true);}
                if(frames==5){app.views[0].reset();
                    // This frame also toggles CPML/material-only volume.
                    // Prepare that independent domain before exhausting the
                    // allowance, so the fixture rejects only the target slice.
                    if(app.views[3]&&app.volume&&app.display_mode!=1)
                        app.views[3]->prepare_volume_material(app.shown_model(),app.material_component,app.boundaries);
                    auto filler=std::make_unique<wave3d::graphics::ScalarTarget>();
                    filler->allocate(true,{200,200,200},workbench::View::size,workbench::View::size);display_budget_fillers.push_back(std::move(filler));
                    const auto chunk=wave3d::graphics::ScalarTarget::required_bytes(false,{32,24,32},workbench::View::size,workbench::View::size);
                    while(chunk<=wave3d::graphics::scalar_display_budget-wave3d::graphics::ScalarTarget::all_bytes()){
                        auto extra=std::make_unique<wave3d::graphics::ScalarTarget>();extra->allocate(false,{32,24,32},workbench::View::size,workbench::View::size);display_budget_fillers.push_back(std::move(extra));}
                    const auto& grid=app.shown_model()->physical.grid;
                    const wave3d::VolumeLayout source{grid.nx,grid.ny,grid.nz};
                    const auto slice=wave3d::graphics::bounded_slice_layout(source,1);
                    const auto requested=wave3d::graphics::ScalarTarget::required_bytes(false,source,int(slice.nx),int(slice.ny));
                    while(requested<=wave3d::graphics::scalar_display_budget-wave3d::graphics::ScalarTarget::all_bytes()){
                        const auto available=wave3d::graphics::scalar_display_budget-wave3d::graphics::ScalarTarget::all_bytes();
                        const int width=int((std::min)(slice.nx,std::size_t(32)));
                        const int height=int((std::min)(std::size_t(2048),(available-4)/(std::size_t(width)*20)));
                        auto extra=std::make_unique<wave3d::graphics::ScalarTarget>();extra->allocate(false,source,width,height);display_budget_fillers.push_back(std::move(extra));}
                    if(requested<=wave3d::graphics::scalar_display_budget-wave3d::graphics::ScalarTarget::all_bytes())throw std::runtime_error("Display failure fixture did not exhaust the shared cache allowance");}
#endif
                // The 1:4.5 sidebar leaves more room for traces. Use 720px
                // here to keep exercising their compact toolbar at 200% text.
                if(frames==16)glfwSetWindowSize(window,960,720);if(frames==24){glfwSetWindowSize(window,720,720);app.layout=3;app.reset_layout=true;}if(frames==28)glfwSetWindowSize(window,1600,1000);
                AppUi::setLanguage(frames>=16&&frames<28?AppUi::Language::English:AppUi::Language::Chinese,false);}
            ImGui_ImplOpenGL3_NewFrame();ImGui_ImplGlfw_NewFrame();
            if(display_test&&!wave3d::ui::native_docking_style_active)ImGui::GetStyle().FontScaleDpi=frames>=24&&frames<28?2.f:frames>=16&&frames<24?1.5f:1.f;
            if(display_test&&frames>=30){app.testing_display=false;io.AddFocusEvent(true);io.AddMousePosEvent(25,20);io.AddMouseButtonEvent(ImGuiMouseButton_Left,frames==30);}
            ImGui::NewFrame();ImGuizmo::BeginFrame();int w=0,h=0;glfwGetFramebufferSize(window,&w,&h);app.draw(w,h);
            if(display_test&&app.screen==AppScreen::SeisSim_3D&&!app.header_bounds.within())throw std::runtime_error("Workspace first-row menus and right-aligned metrics exceeded their row at the current language/text scale");
            ImGui::Render();glViewport(0,0,w,h);const auto bg=ImGui::GetStyle().Colors[ImGuiCol_WindowBg];glClearColor(bg.x,bg.y,bg.z,1);glClear(GL_COLOR_BUFFER_BIT);ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            if(display_test&&frames<30){const auto& bounds=app.trace_panel.toolbar_bounds();if(bounds.valid&&!bounds.within())throw std::runtime_error("Trace toolbar controls exceeded their visible horizontal bounds");
                if(frames>=24&&frames<28&&(!bounds.valid||!bounds.compact)){
                    char detail[256];std::snprintf(detail,sizeof(detail),"Narrow English 200%% trace toolbar did not expose its compact controls: frame=%d valid=%d compact=%d width=%.1f font=%.1f",frames,int(bounds.valid),int(bounds.compact),double(bounds.right-bounds.left),double(ImGui::GetFontSize()));
                    throw std::runtime_error(detail);}}
            if(display_test&&(!app.volume||!app.panels[5]||app.display_mode==1)&&app.views[3]){
#ifdef WAVE3D_ENABLE_CUDA
                if(app.views[3]->volume_material_bytes())throw std::runtime_error("Hidden material volume retained its GPU cache");
#endif
            }
#ifdef WAVE3D_ENABLE_CUDA
            if(display_test&&frames==5&&(!app.engine.ready()||app.engine.error||app.preview_failures!=1||!app.views[0]||app.views[0]->display_bytes())){
                char detail[512];std::snprintf(detail,sizeof(detail),"Slice budget failure did not preserve the session and report an empty failed view: ready=%d, error=%d, failures=%zu, view=%d, bytes=%zu, total=%zu, message=%s",
                    int(app.engine.ready()),int(app.engine.error),app.preview_failures,int(bool(app.views[0])),app.views[0]?app.views[0]->display_bytes():0,wave3d::graphics::ScalarTarget::all_bytes(),app.engine.message.c_str());throw std::runtime_error(detail);}
            if(display_test&&frames==6&&(!app.views[0]||!app.views[0]->display_bytes()||app.preview_failures!=1))throw std::runtime_error("Slice did not recover after its display budget became available");
            if(display_test&&frames==31&&(app.screen!=AppScreen::Intro0||(app.views[3]&&app.views[3]->volume_material_bytes())))throw std::runtime_error("Home click retained or recreated the material cache");
#endif
            if(((workspace_capture||home_capture)&&frames==31||(display_test&&argc==3&&frames==30))&&!workbench::save_capture(std::filesystem::u8path(argv[2]),w,h))throw std::runtime_error("Capture failed");glfwSwapBuffers(window);if(bounded&&++frames>=32)break;}
        if(bounded){if((smoke||display_test)&&(!app.engine.ready()||!app.engine.steps_done||app.engine.error))throw std::runtime_error("Workspace smoke failed: "+app.engine.message);
#ifdef WAVE3D_ENABLE_CUDA
            if(display_test){const auto& e=app.engine;
                app.volume=true;app.panels[5]=true;app.display_mode=2;app.view(3).prepare_volume_material(app.shown_model(),0);
                app.enter(AppScreen::Intro0);if(wave3d::graphics::ScalarTarget::all_bytes())throw std::runtime_error("Leaving workspace retained scalar display resources");
                wave3d::ElasticWavefield after(e.solver()->grid());e.solver()->download_wavefield(after);
                const auto fields=[](const wave3d::ElasticWavefield& f){return std::array<const std::vector<float>*,9>{&f.vx_m_s,&f.vy_m_s,&f.vz_m_s,&f.sxx_pa,&f.syy_pa,&f.szz_pa,&f.sxy_pa,&f.sxz_pa,&f.syz_pa};};
                const auto before_fields=fields(*display_before),after_fields=fields(after);for(int i=0;i<9;++i)if(std::memcmp(before_fields[i]->data(),after_fields[i]->data(),before_fields[i]->size()*sizeof(float)))throw std::runtime_error("Display controls changed solver fields");
                for(int i=0;i<3;++i)if(e.record.values[i].size()!=display_raw[i].size()||std::memcmp(e.record.values[i].data(),display_raw[i].data(),display_raw[i].size()*sizeof(float)))throw std::runtime_error("Display controls changed raw samples");
                if(e.revision!=display_revision||e.record.samples!=display_samples||e.record.dt!=display_dt||workbench::record_first_time(e.record)!=display_first||e.pending)throw std::runtime_error("Display controls changed captured metadata or rebuilt session");
                if(app.statistics_scans!=2)throw std::runtime_error("Unchanged views repeated full-volume statistics");
                if(!app.trace_panel.drawn_plots()||!app.trace_panel.cache_hits()||!app.trace_panel.cache_misses()||app.trace_panel.cache_bytes()>32ull*1024*1024)throw std::runtime_error("Trace controls did not draw and reuse the bounded preview cache");
                std::printf("Display controls passed: 32 frames, Chinese/English, 720/960/1600 width, typography scale 100/150/200%%, compact toolbar bounds, slice budget rejection/recovery, 2 shared statistics scans; solver and raw record unchanged\n");}
#endif
            std::printf("Workspace passed: frames=%d steps=%zu samples=%zu device_arrays=%zu\n",frames,app.engine.steps_done,app.engine.record.samples,app.engine.device_bytes);}}
    }catch(const std::exception& e){std::fprintf(stderr,"Wave3D: %s\n",e.what());code=1;}
    ImGui_ImplOpenGL3_Shutdown();ImGui_ImplGlfw_Shutdown();ImPlot::DestroyContext();ImGui::DestroyContext();glfwDestroyWindow(window);glfwTerminate();return code;
}
