#pragma once
#include "AppLanguage.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <limits>

namespace AppUi::SectionState {
namespace detail {
inline ImGuiID key(const char* name){return ImHashStr(name,0,ImGui::GetCurrentWindow()->ID);}
inline void issue(bool expanded){
    auto* storage=ImGui::GetStateStorage();
    const auto revision_key=key("Wave3D.SectionCommandRevision");
    const int previous=storage->GetInt(revision_key);
    const int revision=previous==std::numeric_limits<int>::max()?1:previous+1;
    storage->SetInt(key("Wave3D.SectionCommand"),expanded?2:1);
    storage->SetInt(revision_key,revision);
}
}
// Issue a command for this panel, independent of its current tab/ID scope.
inline void expand_all(){detail::issue(true);}
inline void collapse_all(){detail::issue(false);}
// Call immediately before the matching localized CollapsingHeader. Each
// scoped header consumes the latest command once, including unopened tabs.
// With no command, DefaultOpen flags and individually saved state are intact.
inline void apply(const char* source){
    auto* storage=ImGui::GetStateStorage();
    const int revision=storage->GetInt(detail::key("Wave3D.SectionCommandRevision"));
    if(!revision)return;
    const auto seen=ImHashStr("Wave3D.SectionCommandSeen",0,ImGui::GetID(AppUi::label(source)));
    if(storage->GetInt(seen)==revision)return;
    const int command=storage->GetInt(detail::key("Wave3D.SectionCommand"));
    if(command!=1&&command!=2)return;
    ImGui::SetNextItemOpen(command==2,ImGuiCond_Always);
    storage->SetInt(seen,revision);
}
}
