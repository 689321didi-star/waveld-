#pragma once
#include "workbench_fonts.hpp"
#include "model_grid_editor.hpp"
#include "source_editor.hpp"
#include "receiver_editor.hpp"
#include "record_output_editor.hpp"
#include "solver_editor.hpp"
#include <cmath>

namespace wave3d::ui {
// Page drawing delegates mutations to the application's existing config/tasks.
struct ParameterInspector {
    ModelGridEditor model_grid;
    SourceEditor source_editor;
    ReceiverEditor receiver_editor;
    RecordOutputEditor record_output_editor;
    SolverEditor solver_editor;
    inline static constexpr const char* captions[]{u8"模型配置",u8"观测配置",u8"求解配置"};
    inline static constexpr const char* tabs[]{u8"模型配置###Parameters.Model",u8"观测配置###Parameters.Survey",u8"求解配置###Parameters.Solver"};
    static constexpr float tab_padding_x=2,tab_gap=2;

    static float minimum_width(){
        ImGui::PushFont(Fonts::body,Appearance::metrics.font);
        float width=0;for(const auto* caption:captions)width+=ImGui::CalcTextSize(caption).x;
        const float file_content=(ImGui::CalcTextSize(u8"未选择模型").x+Appearance::px(4)+Appearance::px(Appearance::metrics.icon_button)+ModelGridEditor::import_width()+Appearance::px(4))/.6f;
        ImGui::PopFont();
        const auto& style=ImGui::GetStyle();
        // Outer dock width: full labels, tab padding/gaps, window padding and
        // borders. No font shrinking or clipped captions at the left minimum.
        const float tabs_width=width+6*Appearance::px(tab_padding_x)+2*Appearance::px(tab_gap);
        // Keep the empty-file caption and fixed browse button visible even
        // when the page needs its own vertical scrollbar.
        return std::ceil(std::max(tabs_width,file_content+style.ScrollbarSize)+2*(style.WindowPadding.x+style.WindowBorderSize)+2);
    }
    void draw(){
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{Appearance::px(tab_padding_x),Appearance::px(2)});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing,{Appearance::px(tab_gap),ImGui::GetStyle().ItemInnerSpacing.y});
        if(ImGui::BeginTabBar("Parameters.Pages",ImGuiTabBarFlags_NoTabListScrollingButtons|ImGuiTabBarFlags_FittingPolicyShrink)){
            for(int page=0;page<3;++page)if(ImGui::BeginTabItem(tabs[page],nullptr,ImGuiTabItemFlags_NoReorder)){
                if(page==0){
                    if(ImGui::BeginChild("Parameters.Model.Content",{0,0}))model_grid.draw();
                    ImGui::EndChild();
                }else if(page==1){
                    if(ImGui::BeginChild("Parameters.Survey.Content",{0,0})){source_editor.draw();receiver_editor.draw();record_output_editor.draw();}
                    ImGui::EndChild();
                }else{if(ImGui::BeginChild("Parameters.Solver.Content",{0,0}))solver_editor.draw();ImGui::EndChild();}ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::PopStyleVar(2);
    }
};
} // namespace wave3d::ui
