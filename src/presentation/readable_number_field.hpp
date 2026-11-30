#pragma once

#include "display_number.hpp"
#include "imgui_internal.h"
#include <algorithm>
#include <limits>

namespace wave3d::ui {

// The native scalar widget owns focus, keyboard input and dragging. Only its
// idle text is replaced, so editing always operates in the original unit.
inline bool readable_number_field(const char* id,double& value,std::string_view unit,
                                  float drag_speed=0,std::string_view idle_text={}){
    const auto field_id=ImGui::GetID(id);
    const bool drag=drag_speed>0;
    const auto editing=[&]{
        return drag?ImGui::TempInputIsActive(field_id):ImGui::GetActiveID()==field_id;
    };
    constexpr auto* exact_format="%.17g"; // Round-trip precision for double.
    static_assert(std::numeric_limits<double>::max_digits10==17);
    const bool was_editing=editing();
    const auto text_color=ImGui::GetColorU32(ImGuiCol_Text);
    if(!was_editing)ImGui::PushStyleColor(ImGuiCol_Text,IM_COL32(0,0,0,0));
    const bool changed=drag
        ? ImGui::DragScalar(id,ImGuiDataType_Double,&value,drag_speed,nullptr,nullptr,
                            exact_format,ImGuiSliderFlags_NoRoundToFormat)
        : ImGui::InputDouble(id,&value,0,0,exact_format,ImGuiInputTextFlags_CharsScientific);
    if(!was_editing){
        ImGui::PopStyleColor();
        if(ImGui::GetItemID()==field_id&&ImGui::IsItemVisible()){
            const bool now_editing=editing();
            char exact[64];
            if(now_editing)ImGui::DataTypeFormatString(exact,sizeof(exact),ImGuiDataType_Double,&value,exact_format);
            const auto text=now_editing?std::string(exact):
                idle_text.empty()?display_quantity(value,unit,9):std::string(idle_text);
            const auto min=ImGui::GetItemRectMin();
            const auto max=ImGui::GetItemRectMax();
            const auto padding=ImGui::GetStyle().FramePadding;
            const auto size=ImGui::CalcTextSize(text.c_str());
            const auto x=drag&&!now_editing?std::max(min.x+padding.x,(min.x+max.x-size.x)*.5f):min.x+padding.x;
            auto* draw=ImGui::GetWindowDrawList();
            draw->PushClipRect({min.x+padding.x,min.y},{max.x-padding.x,max.y},true);
            draw->AddText({x,(min.y+max.y-size.y)*.5f},text_color,text.c_str());
            draw->PopClipRect();
        }
    }
    return changed;
}

} // namespace wave3d::ui
