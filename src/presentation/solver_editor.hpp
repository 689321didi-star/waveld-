#pragma once
#include "record_output_editor.hpp"
#include "graphics/partition_preview.hpp"
#include <memory>
#include <ImGuizmo.h>

namespace wave3d::ui {
struct SolverEditor {
    workbench::Config* config=nullptr;
    std::vector<workbench::PlanningDevice> devices;
    std::string preview_error;
    std::string identity,check_detail,stability=u8"待检查",dispersion=u8"待检查",memory=u8"待检查";
    bool plan_checked=false,plan_valid=false;
    std::string plan_problem;
    bool locked=false,busy=false,model_available=false,editing=false;
    double legacy_duration=.5;
    std::function<void()> changed,refresh_devices;
    std::function<void()> request_check;
    workbench::PartitionRequest draft,automatic;
    workbench::PartitionPlan plan;
    std::unique_ptr<graphics::PartitionPreview> preview;
    using Properties=ModelGridEditor;
    bool editable()const{return config&&!locked&&!busy;}
    static void tip(std::string_view text){Properties::summary_tip(text);}
    void activate_duration(){if(!config->solver.duration_enabled){config->solver.duration_enabled=true;config->solver.duration_s=legacy_duration;}}
    bool number(const char* label,const char* id,double& value,float step,const char* unit,const char* summary){
        Properties::label(label);const bool result=readable_number_field(id,value,"",step);
        Properties::value_tip(label,unit,locked?u8"请先终止当前模拟":nullptr,summary);return result;
    }
    void rebuild(){if(config)plan=workbench::make_partition_plan(*config,devices,draft,identity);}
    void auto_plan(){draft.manual=false;draft.cuts.clear();draft.identity=identity;rebuild();if(plan.valid()){draft=workbench::request_from_plan(plan);automatic=draft;}}
    void move_cut(int cut,std::size_t value){if(!plan.valid()||cut<0||std::size_t(cut)+1>=plan.parts.size())return;draft=workbench::request_from_plan(plan);draft.manual=true;draft.cuts[cut]=value;rebuild();}
    void begin(){
        if(!editable())return;if(refresh_devices)refresh_devices();draft=config->solver.partition;
        if(draft.devices.empty()){auto i=std::find_if(devices.begin(),devices.end(),[](const auto& d){return d.gl_compatible;});if(i!=devices.end())draft.devices.push_back(i->id);}
        editing=true;automatic={};plan={};preview_error.clear();preview=std::make_unique<graphics::PartitionPreview>();preview->camera.distance=1.55;
        if(!draft.identity.empty()&&draft.identity==identity){rebuild();if(!draft.manual)automatic=draft;}
    }
    void cancel(){editing=false;plan={};}
    void device_fields(){
        ImGui::TextUnformatted(u8"参与设备");
        for(std::size_t i=0;i<devices.size();++i){const auto& d=devices[i];ImGui::PushID(d.id.c_str());bool checked=std::find(draft.devices.begin(),draft.devices.end(),d.id)!=draft.devices.end();
            ImGui::ColorButton("##DeviceColor",graphics::partition_color(d.id),ImGuiColorEditFlags_NoTooltip,{Appearance::px(8),Appearance::px(8)});ImGui::SameLine();const auto device_caption="GPU "+std::to_string(d.ordinal)+" · "+Properties::elided(d.name.c_str(),std::max(1.f,ImGui::GetContentRegionAvail().x-ImGui::GetFrameHeight()-ImGui::CalcTextSize("GPU 0 · ").x));
            if(ImGui::Checkbox(device_caption.c_str(),&checked)){if(checked)draft.devices.push_back(d.id);else draft.devices.erase(std::remove(draft.devices.begin(),draft.devices.end(),d.id),draft.devices.end());plan={};draft.cuts.clear();draft.manual=false;}
            tip(d.name+"\n"+d.id+"\nPCI "+d.pci+u8"\nP2P 可访问邻卡："+std::to_string(d.peer_ids.size()));ImGui::TextDisabled(u8"可用 %.2f / 总计 %.2f GiB",double(d.available)/(1ull<<30),double(d.total)/(1ull<<30));ImGui::PopID();}
        if(devices.empty())SourceEditor::note(u8"未发现可用 CUDA 设备");
        if(ImGui::Button(u8"刷新设备###RefreshDevices")&&refresh_devices){refresh_devices();if(!plan.parts.empty())rebuild();}
        tip(u8"刷新设备、显存和 P2P 能力。规划按等权估算，当前尚未接入多 GPU 执行。");
        ImGui::Separator();ImGui::TextUnformatted(u8"划分设置");
        ImGui::SetNextItemWidth(-1);const char* labels[]{u8"自动（几何规划）","X","Y","Z"};int direction=draft.axis+1;
        if(ImGui::Combo("##Axis",&direction,labels,4)){draft.axis=direction-1;plan={};draft.manual=false;draft.cuts.clear();}
        if(ImGui::Button(u8"自动划分###Generate",{-1,0}))auto_plan();
        if(ImGui::Button(u8"恢复自动方案###Restore",{-1,0})){if(automatic.devices==draft.devices&&automatic.identity==identity){draft=automatic;rebuild();}else auto_plan();}
        if(plan.valid()||!draft.cuts.empty()){
            ImGui::TextDisabled("%s",plan.manual?u8"已手动调整":u8"自动生成（估算）");
            if(!draft.cuts.empty()){ImGui::Separator();ImGui::TextUnformatted(u8"切分位置");for(std::size_t i=0;i<draft.cuts.size();++i){ImGui::PushID(int(i));int value=int(draft.cuts[i]);const auto caption=u8"切分面 "+std::to_string(i+1);Properties::label(caption.c_str());if(ImGui::DragInt("##Cut",&value,1)){draft.manual=true;draft.identity=identity;draft.cuts[i]=value>=0?std::uint64_t(value):UINT64_MAX;rebuild();}tip(u8"全局整数索引");if(ImGui::IsItemClicked())preview->cut=int(i);ImGui::PopID();}}
            if(plan.valid()){const auto selected=std::clamp(preview->selected,0,int(plan.parts.size())-1);const auto& p=plan.parts[selected];ImGui::Separator();ImGui::Text("GPU %d",p.device.ordinal);ImGui::TextDisabled(u8"拥有 %zu × %zu × %zu",p.owned.end[0]-p.owned.begin[0],p.owned.end[1]-p.owned.begin[1],p.owned.end[2]-p.owned.begin[2]);}
        }
        ImGui::Separator();ImGui::Checkbox(u8"显示 halo###ShowHalo",&preview->show_halo);ImGui::Checkbox(u8"仅选中 GPU###SelectedHalo",&preview->selected_halo_only);ImGui::SetNextItemWidth(-1);ImGui::SliderFloat(u8"##Opacity",&preview->opacity,.1f,.7f,u8"halo 透明度 %.2f");
    }
    void allocation_table(float height){
        if(ImGui::BeginTable("Allocation",7,ImGuiTableFlags_ScrollX|ImGuiTableFlags_ScrollY|ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_SizingFixedFit,{0,height})){
            for(const char* name:{"GPU",u8"全局拥有范围 [起,止)",u8"子域尺寸",u8"占比",u8"接收 halo",u8"预计 / 预算 MiB",u8"权重 / 状态"})ImGui::TableSetupColumn(name);ImGui::TableSetupScrollFreeze(0,1);ImGui::TableHeadersRow();
            for(std::size_t i=0;i<plan.parts.size();++i){const auto& p=plan.parts[i];ImGui::PushID(int(i));ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::ColorButton("##Color",graphics::partition_color(p.device.id),ImGuiColorEditFlags_NoTooltip,{Appearance::px(9),Appearance::px(9)});ImGui::SameLine();const auto label="GPU "+std::to_string(p.device.ordinal);if(ImGui::Selectable(label.c_str(),preview->selected==int(i)))preview->selected=int(i);tip(p.device.id);
                ImGui::TableNextColumn();ImGui::Text("[%zu,%zu) [%zu,%zu) [%zu,%zu)",p.owned.begin[0],p.owned.end[0],p.owned.begin[1],p.owned.end[1],p.owned.begin[2],p.owned.end[2]);ImGui::TableNextColumn();ImGui::Text("%zu x %zu x %zu",p.owned.end[0]-p.owned.begin[0],p.owned.end[1]-p.owned.begin[1],p.owned.end[2]-p.owned.begin[2]);ImGui::TableNextColumn();ImGui::Text("%.1f%%",100.*p.owned.cells()/plan.solve.cells());ImGui::TableNextColumn();ImGui::Text(u8"%zu 面 × %zu 层",p.receive_halo.size(),plan.grid.radius());ImGui::TableNextColumn();ImGui::Text("%.1f / %.1f",double(p.bytes)/(1<<20),double(p.budget)/(1<<20));ImGui::TableNextColumn();ImGui::Text("%.2g / %s",p.device.weight,p.bytes<=p.budget?u8"估算可容纳":u8"超限");ImGui::PopID();}ImGui::EndTable();}
    }
    void popup(){
        if(!editing)return;const auto vp=ImGui::GetMainViewport()->WorkSize;const ImVec2 maximum{vp.x-24,vp.y-24};
        ImGui::SetNextWindowSizeConstraints({std::min(Appearance::px(780),maximum.x),std::min(Appearance::px(500),maximum.y)},maximum);
        ImGui::SetNextWindowSize({std::min(Appearance::px(1100),maximum.x),std::min(Appearance::px(680),maximum.y)},ImGuiCond_Appearing);
        // Image() is not an active widget. Prevent native empty-content window
        // dragging from claiming a cut handle; title-bar movement stays native.
        const auto b=preview->bounds;const bool over_image=ImGui::IsMouseHoveringRect({b.x,b.y},{b.z,b.w},false);
        const auto flags=ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollbar|((over_image||ImGuizmo::IsUsing())?ImGuiWindowFlags_NoMove:0);
        bool open=true;if(ImGui::BeginPopupModal(u8"GPU 域分解###Solver.Partition",&open,flags)){
            ImGui::TextDisabled("%s",u8"规划预览，尚未接入多 GPU 执行");
            tip(u8"白框：物理节点范围；灰框：含 CPML 求解域；外框：全局 ghost。\n所有权采用全局半开整数区间；内部切分面不添加 CPML。\n显存含九场、8 系数、紧凑 CPML、halo、假定通信双缓冲及记录环；预留 512 MiB。\n预览附件已占用当前显存，预算不重复添加；未来后端分配仍需校验与回滚。");
            const float table_height=std::min(Appearance::px(105),ImGui::GetContentRegionAvail().y*.20f),footer=ImGui::GetFrameHeightWithSpacing()*3;
            const float body=std::max(ImGui::GetFrameHeight()*5,ImGui::GetContentRegionAvail().y-table_height-footer);
            if(ImGui::BeginTable("Body",2,ImGuiTableFlags_SizingStretchProp)){
                ImGui::TableSetupColumn("Options",ImGuiTableColumnFlags_WidthFixed,std::min(Appearance::px(230),ImGui::GetContentRegionAvail().x*.26f));ImGui::TableSetupColumn("Preview");
                ImGui::TableNextColumn();if(ImGui::BeginChild("Numbers",{0,body})){ImGui::BeginDisabled(!editable()||!model_available||identity.empty());device_fields();ImGui::EndDisabled();}ImGui::EndChild();
                ImGui::TableNextColumn();if(ImGui::BeginChild("Geometry",{0,body})){
                    if(ImGui::Button(u8"重置视角###ResetView")){preview->camera={};preview->camera.distance=1.55;preview_error.clear();}
                    tip(u8"右键旋转 · 中键平移 · 滚轮缩放 · 点击圆点编辑切分面");
                    ImGui::SameLine();for(int a=0;a<3;++a){ImGui::PushID(a);if(ImGui::Button(a==0?"X":a==1?"Y":"Z")){preview->camera={};preview->camera.yaw=a==0?1.57079632679:0;preview->camera.pitch=a==2?1.54:0;}ImGui::PopID();if(a<2)ImGui::SameLine();}
                    const auto area=ImGui::GetContentRegionAvail();if(plan.valid()&&preview_error.empty()){try{const auto bytes=preview->bytes();if(const auto moved=preview->draw(plan,area);moved&&editable())move_cut(moved->first,moved->second);if(preview->bytes()!=bytes&&refresh_devices){refresh_devices();rebuild();}}catch(const std::exception& e){preview_error=e.what();preview->reset();SourceEditor::error(preview_error);}}else SourceEditor::note(!preview_error.empty()?preview_error.c_str():plan.error.empty()?u8"选择设备后点击“自动划分”":plan.error.c_str());
                }ImGui::EndChild();ImGui::EndTable();}
            allocation_table(table_height);
            if(!plan.error.empty())SourceEditor::error(plan.error);
            const bool enough=draft.devices.size()>=2;ImGui::BeginDisabled(!editable()||!model_available||!plan.valid()||!enough||plan.identity!=identity);
            if(ImGui::Button(u8"确定###Accept")){config->solver.partition=workbench::request_from_plan(plan);if(changed)changed();cancel();ImGui::CloseCurrentPopup();}ImGui::EndDisabled();tip(!enough?u8"至少需要两张实际可用 GPU；当前只能预览":u8"仅保存规划，不启用多 GPU 求解");
            ImGui::SameLine();if(ImGui::Button(u8"取消###Cancel")){cancel();ImGui::CloseCurrentPopup();}
            ImGui::EndPopup();}
        if(!open||!ImGui::IsPopupOpen(u8"GPU 域分解###Solver.Partition"))cancel();
    }
    void draw(){
        if(!config)return;if(request_check)request_check();ImGui::PushID("Parameters.Solver");
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,Appearance::px(2));ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0);ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{Appearance::px(8),Appearance::px(2)});ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{Appearance::px(4),Appearance::px(2)});ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing,{Appearance::px(2),Appearance::px(4)});
        const auto previous=config->solver;const int old_order=config->spatial_order;const bool old_auto=config->automatic_dt;const float old_manual=config->dt_ms;
        ImGui::BeginDisabled(!editable());Properties::label(u8"空间阶数");
        const float gap=ImGui::GetStyle().ItemInnerSpacing.x,width=std::max(1.f,(ImGui::GetContentRegionAvail().x-2*gap)/3);
        for(int i=0;i<3;++i){if(i)ImGui::SameLine(0,gap);const int order=(i+1)*4;const bool selected=config->spatial_order==order;if(selected)ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));if(ImGui::Button(i==0?u8"4阶###Order4":i==1?u8"8阶###Order8":u8"12阶###Order12",{width,0}))config->spatial_order=order;if(selected)ImGui::PopStyleColor();
            tip(u8"设置交错网格有限差分的空间阶数。阶数影响稳定步长和计算模板。");}
        double duration=config->solver.duration_enabled?config->solver.duration_s:legacy_duration;
        if(number(u8"目标模拟时长","##Duration",duration,.01f,"s",u8"以秒为单位，实际步数向上取整以覆盖目标时长。")){activate_duration();config->solver.duration_s=duration;}
        bool manual=!config->automatic_dt;RecordOutputEditor::segmented("TimeStepMode",u8"时间步长模式",u8"自动",u8"手动",manual,
            u8"自动按 CFL 计算求解步长；手动输入步长（ms）。记录采样间隔在观测配置中设置。");config->automatic_dt=!manual;
        if(config->automatic_dt){if(number(u8"CFL 安全系数","##Safety",config->solver.cfl_safety,.005f,"",
            u8"相对于当前格式稳定步长上限的比例，需在 0 与 1 之间。"))activate_duration();}
        else{Properties::label(u8"时间步长");ImGui::DragFloat("##ManualDt",&config->dt_ms,.001f,0,0,"%.9g",ImGuiSliderFlags_NoRoundToFormat);
            Properties::value_tip(u8"时间步长","ms",nullptr,u8"每次求解推进的时间。");}
        RecordOutputEditor::segmented("ComputeMode",u8"计算模式",u8"单 GPU",u8"多 GPU",config->solver.multiple,
            u8"单 GPU 可运行求解。多 GPU 提供域分解规划预览。");
        std::string device_help=u8"选择用于正演的 CUDA 设备。";
        if(config->solver.multiple){
            const auto& r=config->solver.partition;
            device_help=u8"多 GPU 尚未接入执行。";
            if(r.devices.empty())device_help+=u8"\n尚无域分解方案。";
            else{
                const auto axis=r.axis<0?u8"自动":r.axis==0?"X":r.axis==1?"Y":"Z";
                const auto state=r.identity!=identity?u8"需重新划分":!plan_checked?u8"待检查":plan_valid?u8"已规划":u8"需重新配置";
                device_help+=u8"\n"+std::to_string(r.devices.size())+u8" 卡 · "+axis+u8" · "+state;
            }
            if(!model_available)device_help+=u8"\n请先导入模型。";
            else if(identity.empty())device_help+=u8"\n模型检查尚未完成。";
            if(!plan_problem.empty())device_help+="\n"+plan_problem;
        }
        Properties::label(u8"设备配置");
        if(config->solver.multiple){ImGui::BeginDisabled(!model_available||identity.empty());if(ImGui::Button(u8"配置 GPU 与域分解…###Configure",{-1,0})){begin();ImGui::OpenPopup(u8"GPU 域分解###Solver.Partition");}ImGui::EndDisabled();tip(device_help);}
        else{const auto found=std::find_if(devices.begin(),devices.end(),[&](const auto& d){return config->solver.device_id.empty()?d.gl_compatible:d.id==config->solver.device_id;});const auto caption=found==devices.end()?u8"设备缺失":found->name.c_str();if(ImGui::BeginCombo("##Device",caption)){for(const auto& d:devices){ImGui::BeginDisabled(!d.gl_compatible||!d.error.empty());if(ImGui::Selectable(d.name.c_str(),d.id==config->solver.device_id))config->solver.device_id=d.id;tip(d.gl_compatible?d.id:u8"当前 CUDA/OpenGL 路径绑定显示设备，尚未支持切换到此卡");ImGui::EndDisabled();}ImGui::EndCombo();}else tip(device_help);}
        ImGui::EndDisabled();
        if(old_order!=config->spatial_order||old_auto!=config->automatic_dt||old_manual!=config->dt_ms)activate_duration();
        if(previous!=config->solver||old_order!=config->spatial_order||old_auto!=config->automatic_dt||old_manual!=config->dt_ms){if(changed)changed();}
        const auto check_help=u8"顺序为稳定性、频散、显存。\n"+(model_available?check_detail:std::string(u8"加载模型后进行检查。"));
        Properties::label(u8"计算检查");
        const auto summary=stability+u8" / "+dispersion+u8" / "+memory;ImGui::TextWrapped("%s",summary.c_str());
        tip(check_help);
        popup();ImGui::PopStyleVar(5);ImGui::PopID();
    }
};
}
