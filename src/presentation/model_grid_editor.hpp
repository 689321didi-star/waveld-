#pragma once
#include "workbench_fonts.hpp"
#include "workbench_icons.hpp"
#include "model_file_state.hpp"
#include "display_number.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string_view>

namespace wave3d::ui {
struct ModelGridEditor {
    ModelFileState model_file;
    static std::string elided(const char* label,float width){
        std::string text=label;if(ImGui::CalcTextSize(label).x<=width)return text;
        while(!text.empty()&&ImGui::CalcTextSize((text+u8"…").c_str()).x>width){
            auto end=text.size()-1;while(end&&(static_cast<unsigned char>(text[end])&0xc0)==0x80)--end;text.resize(end);
        }return text+u8"…";
    }
    static void summary_tip(std::string_view summary,std::string_view title={}){
        if((summary.empty()&&title.empty())||!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))return;
        if(ImGui::BeginTooltip()){
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX()+Appearance::px(300));
            if(!title.empty())ImGui::TextUnformatted(title.data(),title.data()+title.size());
            if(!summary.empty())ImGui::TextUnformatted(summary.data(),summary.data()+summary.size());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
    static void label(const char* title,float height=0){
        const float gap=ImGui::GetStyle().ItemSpacing.x;
        const float width=std::max(1.f,ImGui::GetContentRegionAvail().x*.4f-gap);
        const auto p=ImGui::GetCursorScreenPos();const auto text=elided(title,width);
        if(height<=0)height=ImGui::GetFrameHeight();
        ImGui::Dummy({width,height});
        ImGui::GetWindowDrawList()->AddText({p.x,p.y+(height-ImGui::GetFontSize())*.5f},ImGui::GetColorU32(ImGuiCol_Text),text.c_str());
        if(text!=title)summary_tip(title);
        ImGui::SameLine(0,gap);ImGui::SetNextItemWidth(-1);
    }
    static void value_tip(const char* name,const char* unit,const char* reason=nullptr,std::string_view summary={}){
        if(!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))return;
        std::string title=name;
        if(*unit)title+=std::string(u8"：")+unit;
        std::string detail(summary);
        if(reason){if(!detail.empty())detail+='\n';detail+=reason;}
        summary_tip(detail,title);
    }
    template<class Draw> static void vector(Draw draw){
        const float gap=ImGui::GetStyle().ItemInnerSpacing.x;
        const float component=std::max(1.f,(ImGui::GetContentRegionAvail().x-2*gap)/3);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{Appearance::px(2),Appearance::px(2)});ImGui::BeginGroup();
        for(int axis=0;axis<3;++axis){if(axis)ImGui::SameLine(0,gap);ImGui::PushID(axis);ImGui::SetNextItemWidth(component);draw(axis);ImGui::PopID();}
        ImGui::EndGroup();ImGui::PopStyleVar();
    }
    static void empty(){char zero[]="0";ImGui::InputText("##Value",zero,sizeof(zero),ImGuiInputTextFlags_ReadOnly);}
    static void integer(std::size_t value){ImU64 n=value;ImGui::InputScalar("##Value",ImGuiDataType_U64,&n,nullptr,nullptr,"%llu",ImGuiInputTextFlags_ReadOnly);}
    static void real(double value){
        auto text=display_number(value);
        ImGui::InputText("##Value",text.data(),text.size()+1,ImGuiInputTextFlags_ReadOnly);
    }
    void disabled_reason()const{
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)&&(!model_file.editable()))
            ImGui::SetTooltip("%s",model_file.simulation_locked?u8"请先终止当前模拟":u8"模型操作处理中，请稍候");
    }
    static float import_width(){return Appearance::px(Appearance::metrics.icon_button);}
    void file_row(){
        auto& f=model_file;ImGui::PushID("ModelFile");
        const float side=Appearance::px(Appearance::metrics.icon_button),gap=ImGui::GetStyle().ItemInnerSpacing.x;
        const auto origin=ImGui::GetCursorScreenPos();label(u8"模型文件",side);
        const float filename_width=std::max(1.f,ImGui::GetContentRegionAvail().x-side-import_width()-2*gap);
        const auto filename=f.path.empty()?std::string(u8"未选择模型"):f.path.filename().u8string();
        auto visible=elided(filename.c_str(),filename_width-Appearance::px(4));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{Appearance::px(2),Appearance::px(2)});
        ImGui::SetCursorPosY(ImGui::GetCursorPosY()+(side-ImGui::GetFrameHeight())*.5f);ImGui::SetNextItemWidth(filename_width);
        ImGui::InputText("##FileName",visible.data(),visible.size()+1,ImGuiInputTextFlags_ReadOnly|ImGuiInputTextFlags_AutoSelectAll);
        if(ImGui::IsItemHovered())
            summary_tip(u8"选择只更新待导入路径；点击导入后读取模型。",f.path.empty()?u8"未选择模型":f.path.u8string());
        ImGui::SameLine(0,gap);ImGui::SetCursorScreenPos({ImGui::GetCursorScreenPos().x,origin.y});
        if(Icons::button("Browse",Icons::folder,u8"选择模型文件",f.editable()&&bool(f.hooks.browse)))f.select(f.hooks.browse());disabled_reason();
        ImGui::SameLine(0,gap);
        if(Icons::button("Import",Icons::import_file,u8"导入模型",f.can_import()))f.request_import();disabled_reason();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)&&f.editable()&&f.path.empty())ImGui::SetTooltip("%s",u8"导入模型：请先选择模型文件");
        ImGui::PopStyleVar();
        ImGui::PushStyleColor(ImGuiCol_Text,f.status==ModelFileState::Status::Failed?Appearance::error_color:ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        const auto status=f.message();ImGui::TextWrapped("%s",status.c_str());ImGui::PopStyleColor();
        if(ImGui::IsItemHovered()&&!f.path.empty())ImGui::SetTooltip("%s",f.path.u8string().c_str());ImGui::PopID();
    }
    void geometry(){
        auto& f=model_file;const char* axes[]{"X","Y","Z"};
        ImGui::PushID("Physical");label(u8"模型范围");
        vector([&](int a){if(!f.current)empty();else{const auto& m=*f.current;const double span=m.nodes[a]?double(m.nodes[a]-1)*m.spacing[a]:0;real(span);}
            value_tip(axes[a],"m",nullptr,u8"节点间跨度：(N−1) × 对应方向间隔，不含 CPML/halo。");});ImGui::PopID();
        ImGui::PushID("Counts");label(u8"网格数量");
        vector([&](int a){if(f.current)integer(f.current->nodes[a]);else empty();
            value_tip(axes[a],u8"网格点",nullptr,u8"当前加载模型的物理网格数量。");});ImGui::PopID();
        ImGui::PushID("Spacing");label(u8"网格间隔");
        vector([&](int a){if(f.current)real(double(f.current->spacing[a]));else empty();
            value_tip(axes[a],"m",nullptr,u8"当前加载模型的实际网格间距。");});ImGui::PopID();
    }
    void actions_row(){
        auto& f=model_file;const float gap=ImGui::GetStyle().ItemInnerSpacing.x;
        const float width=std::max(1.f,(ImGui::GetContentRegionAvail().x-gap)*.5f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{Appearance::px(2),Appearance::px(2)});
        ImGui::BeginDisabled(!f.current);if(ImGui::Button(u8"物性详情…###Properties",{width,0})){f.show_details=true;if(f.hooks.properties)f.hooks.properties();}ImGui::EndDisabled();
        summary_tip(f.current?u8"查看已加载模型的物性状态、数值范围和数据类型。":u8"暂无已加载模型。");
        ImGui::SameLine(0,gap);ImGui::BeginDisabled(!f.can_clear());if(ImGui::Button(u8"清空模型###Clear",{width,0}))ImGui::OpenPopup(u8"清空模型###ClearConfirm");ImGui::EndDisabled();
        if(f.editable())summary_tip(u8"清空已加载的模型并重置相关网格状态。");
        else disabled_reason();
        ImGui::PopStyleVar();
        if(ImGui::BeginPopupModal(u8"清空模型###ClearConfirm",nullptr,ImGuiWindowFlags_AlwaysAutoResize)){
            ImGui::TextUnformatted(u8"将清除文件选择、当前模型及模型预览。\n保留边界设置、观测设置和历史地震记录。\n不会删除原始磁盘文件。是否继续？");
            if(ImGui::Button(u8"取消###Cancel"))ImGui::CloseCurrentPopup();ImGui::SameLine();ImGui::BeginDisabled(!f.can_clear());
            if(ImGui::Button(u8"清空模型###Confirm")){f.hooks.clear();ImGui::CloseCurrentPopup();}ImGui::EndDisabled();ImGui::EndPopup();
        }
    }
    void boundaries(){
        auto& f=model_file;ImGui::Separator();if(Fonts::emphasis)ImGui::PushFont(Fonts::emphasis,Appearance::metrics.font);
        ImGui::PushID("BoundaryConditions");ImGui::TextUnformatted(u8"边界条件");
        if(Fonts::emphasis)ImGui::PopFont();
        label(u8"顶面边界");
        const float gap=ImGui::GetStyle().ItemInnerSpacing.x,width=std::max(1.f,(ImGui::GetContentRegionAvail().x-gap)*.5f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{Appearance::px(2),Appearance::px(2)});ImGui::BeginDisabled(!f.editable());
        for(int i=0;i<2;++i){if(i)ImGui::SameLine(0,gap);const bool selected=f.free_top==(i==0);
            if(selected)ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if(ImGui::Button(i==0?u8"自由表面###FreeTop":u8"吸收边界###AbsorbTop",{width,0})&&!selected&&f.hooks.boundary)f.hooks.boundary(i==0,f.cpml);
            if(selected)ImGui::PopStyleColor();
            if(f.editable())summary_tip(i==0?u8"顶面使用自由表面；侧面和底面使用 CPML。":u8"顶面、侧面和底面均使用 CPML。");
            else disabled_reason();}
        ImGui::EndDisabled();ImGui::PopStyleVar();
        label(u8"CPML 厚度");
        ImGui::BeginDisabled(!f.editable());int thickness=f.cpml;
        if(ImGui::DragInt("##CPML",&thickness,1,f.cpml_min,f.cpml_max,"%d",ImGuiSliderFlags_AlwaysClamp)&&f.hooks.boundary)f.hooks.boundary(f.free_top,thickness);
        ImGui::EndDisabled();value_tip(u8"厚度",u8"网格点",f.editable()?nullptr:f.simulation_locked?u8"请先终止当前模拟":u8"操作处理中",
            u8"统一作用于侧面、底面及使用吸收边界的顶面。");
        ImGui::PopID();
    }
    void summary(){
        auto& f=model_file;ImGui::PushID("Summary");label(u8"分配网格");
        vector([&](int a){if(f.allocated_valid)integer(f.allocated[a]);else empty();
            value_tip(a==0?"X":a==1?"Y":"Z",u8"网格点",nullptr,u8"按物理网格、边界、空间阶数及 halo 计算的下次初始化布局。");});
        label(u8"配置检查");
        if(f.check==ModelFileState::Check::Problem)ImGui::PushStyleColor(ImGuiCol_Text,Appearance::error_color);
        ImGui::TextWrapped("%s",f.check==ModelFileState::Check::Pending?u8"待检查":f.check==ModelFileState::Check::Passed?u8"检查通过":f.check_message.c_str());
        if(f.check==ModelFileState::Check::Problem)ImGui::PopStyleColor();
        summary_tip(f.check_message.empty()?u8"检查模型元数据、物性和网格边界布局。":f.check_message);
        ImGui::PopID();
    }
    void details(){
        auto& f=model_file;if(!f.current){f.show_details=false;return;}if(!f.show_details)return;
        ImGui::SetNextWindowSize({Appearance::px(480),0},ImGuiCond_FirstUseEver);
        if(ImGui::Begin(u8"物性详情###Model.Properties",&f.show_details,ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_AlwaysAutoResize)){
            ImGui::TextWrapped(u8"当前模型：%s",f.current->name.c_str());if(f.range_busy)ImGui::TextDisabled("%s",u8"正在计算物性范围…");
            if(ImGui::BeginTable("Materials",4,ImGuiTableFlags_SizingStretchProp|ImGuiTableFlags_BordersInnerH)){
                for(const char* caption:{u8"物性",u8"数据状态",u8"数值范围",u8"数据类型"}){ImGui::TableSetupColumn(caption);}ImGui::TableHeadersRow();
                const char* names[]{u8"Vp",u8"Vs",u8"ρ"};
                const auto expected=f.current->expected_samples;
                for(int i=0;i<3;++i){const auto& m=f.current->materials[i];ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::TextUnformatted(names[i]);
                    if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",i==2?"kg/m³":"m/s");
                    ImGui::TableNextColumn();ImGui::TextUnformatted(!m.samples?u8"缺失":m.samples==expected?u8"存在":u8"数据不完整");
                    ImGui::TableNextColumn();if(!m.samples)ImGui::TextUnformatted(u8"—");else if(!m.range_ready)ImGui::TextUnformatted(u8"未计算");else if(!m.finite)ImGui::TextUnformatted(u8"含非有限值");else ImGui::Text("%s\n%s",display_number(m.minimum,9).c_str(),display_number(m.maximum,9).c_str());
                    value_tip(names[i],i==2?"kg/m³":"m/s");
                    ImGui::TableNextColumn();ImGui::TextUnformatted(m.samples?"float32":u8"—");}
                ImGui::EndTable();}
        }ImGui::End();
    }
    void draw(){
        ImGui::PushID("Model.GridEditor");ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,Appearance::px(4));ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{Appearance::px(8),Appearance::px(2)});ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{Appearance::px(4),Appearance::px(2)});ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing,{Appearance::px(2),Appearance::px(4)});
        file_row();geometry();actions_row();boundaries();summary();details();ImGui::PopStyleVar(5);ImGui::PopID();
    }
};
} // namespace wave3d::ui
