#pragma once
#include "imgui.h"

namespace wave3d::ui {
inline bool native_docking_style_active=false;
inline float native_ui_scale=1.f;

// Once per context, before loading fonts. ScaleAllSizes does not scale fonts
// in this repository's ImGui 1.92.6 WIP; retain the existing font setup below.
inline void InitializeNativeDockingStyle(float ui_scale=1.f){
    IM_ASSERT(ImGui::GetCurrentContext()!=nullptr);
    IM_ASSERT(ui_scale>0.f);
    ImGui::GetIO().ConfigFlags|=ImGuiConfigFlags_DockingEnable;
    ImGuiStyle native_style{};
    ImGui::StyleColorsDark(&native_style);
    native_style.ScaleAllSizes(ui_scale);
    ImGui::GetStyle()=native_style;
    native_ui_scale=ui_scale;
    native_docking_style_active=true;
}
} // namespace wave3d::ui
