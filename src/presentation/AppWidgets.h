#pragma once
#include "AppLanguage.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <cstring>
#include <string>
#include <utility>
#include <type_traits>
#include <vector>

// Localized application controls. ImGui itself and its internal identifiers remain unchanged.
namespace AppUi::Widgets {
namespace field_layout_detail {
inline thread_local bool enabled=false;
}
// Opt in only around parameter forms. Nested scopes restore their caller's
// layout, so plot toolbars and hidden controls retain the normal default.
class FieldLayoutScope {
    bool previous_;
public:
    explicit FieldLayoutScope(bool enabled=true)noexcept:previous_(field_layout_detail::enabled){field_layout_detail::enabled=enabled;}
    ~FieldLayoutScope(){field_layout_detail::enabled=previous_;}
    FieldLayoutScope(const FieldLayoutScope&)=delete;
    FieldLayoutScope& operator=(const FieldLayoutScope&)=delete;
};
namespace field_layout_detail {
class Label {
    const char* value_;
    std::string hidden_;
    ImGuiWindow* override_window_=nullptr;
    ImGuiID override_id_=0;
public:
    explicit Label(const char* source):value_(AppUi::label(source)){
        if(!enabled||!source)return;
        if(source[0]!='#'){
            const auto* end=std::strstr(value_,"##");
            if(!end)end=value_+std::strlen(value_);
            if(end!=value_){
                if(ImGui::GetCurrentWindow()->DC.IsSameLine)ImGui::NewLine();
                ImGui::TextUnformatted(value_,end);
            }
            if(const auto* stable=std::strstr(value_,"###")){
                hidden_=stable;value_=hidden_.c_str();
            }else{
                // An untranslated technical label has no canonical ### suffix.
                // Preserve its exact old hash instead of inventing a new ID.
                override_window_=ImGui::GetCurrentWindow();
                override_id_=override_window_->GetID(value_);
                ImGui::PushOverrideID(override_id_);value_="";
            }
        }
        // Text submission consumes NextItemData, so set the width afterwards.
        ImGui::SetNextItemWidth(-1);
    }
    ~Label(){
        if(override_window_){
            // BeginCombo can return inside its popup. Balance the originating
            // window's stack, rather than popping the current popup's stack.
            IM_ASSERT(override_window_->IDStack.Size>1&&override_window_->IDStack.back()==override_id_);
            override_window_->IDStack.pop_back();
        }
    }
    Label(const Label&)=delete;
    Label& operator=(const Label&)=delete;
    const char* get()const noexcept{return value_;}
};
}
// Translate textual printf arguments (status names, descriptions), preserving numeric arguments.
template<class T> decltype(auto) argument(T&& value) {
    if constexpr(std::is_convertible_v<T,const char*>) return text(value);
    else return std::forward<T>(value);
}
// Render a translated format with the original typed arguments.
template<class... A> void Text(const char* format,A&&... args) {ImGui::Text(text(format),argument(std::forward<A>(args))...);}
// Render wrapping help text in the selected language.
template<class... A> void TextWrapped(const char* format,A&&... args) {ImGui::TextWrapped(text(format),argument(std::forward<A>(args))...);}
// Preserve disabled text styling while translating its contents.
template<class... A> void TextDisabled(const char* format,A&&... args) {ImGui::TextDisabled(text(format),argument(std::forward<A>(args))...);}
// Preserve semantic colors while translating status and diagnostic text.
template<class... A> void TextColored(const ImVec4& color,const char* format,A&&... args) {ImGui::TextColored(color,text(format),argument(std::forward<A>(args))...);}
// Translate tooltips without altering their numeric measurements.
template<class... A> void SetTooltip(const char* format,A&&... args) {ImGui::SetTooltip(text(format),argument(std::forward<A>(args))...);}
// Keep explicit text ranges unchanged; ordinary null-terminated strings use the catalog.
inline void TextUnformatted(const char* value,const char* end=nullptr) {ImGui::TextUnformatted(end?value:text(value),end);}
// Translate a separator caption, which has no persistent widget identity.
inline void SeparatorText(const char* value) {ImGui::SeparatorText(text(value));}
// Measure the same translated text that will be rendered in responsive toolbars.
inline ImVec2 CalcTextSize(const char* value,const char* end=nullptr,bool hide=false,float wrap=-1) {return ImGui::CalcTextSize(end?value:text(value),end,hide,wrap);}

// Forward standard widget arguments while retaining stable IDs across language switches.
#define APP_LOCALIZED_WIDGET(Name) template<class... A> decltype(auto) Name(const char* key,A&&... args) {return ImGui::Name(label(key),std::forward<A>(args)...);}
APP_LOCALIZED_WIDGET(BeginTabItem)
APP_LOCALIZED_WIDGET(BeginMenu)
APP_LOCALIZED_WIDGET(SmallButton)
APP_LOCALIZED_WIDGET(Checkbox)
APP_LOCALIZED_WIDGET(RadioButton)
APP_LOCALIZED_WIDGET(MenuItem)
APP_LOCALIZED_WIDGET(Selectable)
APP_LOCALIZED_WIDGET(CollapsingHeader)
#undef APP_LOCALIZED_WIDGET
// Render field captions above full-width controls only in an opted-in form.
#define APP_LOCALIZED_FIELD(Name) template<class... A> decltype(auto) Name(const char* key,A&&... args) {field_layout_detail::Label field(key);return ImGui::Name(field.get(),std::forward<A>(args)...);}
APP_LOCALIZED_FIELD(SliderInt)
APP_LOCALIZED_FIELD(SliderFloat)
APP_LOCALIZED_FIELD(SliderFloat2)
APP_LOCALIZED_FIELD(SliderFloat3)
APP_LOCALIZED_FIELD(SliderInt2)
APP_LOCALIZED_FIELD(InputInt)
APP_LOCALIZED_FIELD(InputInt2)
APP_LOCALIZED_FIELD(InputInt3)
APP_LOCALIZED_FIELD(InputFloat)
APP_LOCALIZED_FIELD(InputFloat2)
APP_LOCALIZED_FIELD(InputFloat3)
APP_LOCALIZED_FIELD(InputDouble)
APP_LOCALIZED_FIELD(InputText)
APP_LOCALIZED_FIELD(InputTextMultiline)
APP_LOCALIZED_FIELD(DragFloat)
APP_LOCALIZED_FIELD(DragFloat2)
APP_LOCALIZED_FIELD(DragFloat3)
APP_LOCALIZED_FIELD(DragInt)
APP_LOCALIZED_FIELD(ColorEdit3)
APP_LOCALIZED_FIELD(ColorEdit4)
#undef APP_LOCALIZED_FIELD
// Preserve existing saved placement for windows that previously had no explicit stable suffix.
inline bool Begin(const char* key,bool* open=nullptr,ImGuiWindowFlags flags=0) {return ImGui::Begin(windowLabel(key),open,flags);}
// Accept both explicit ImVec2 and legacy brace-initialized button sizes.
inline bool Button(const char* key,const ImVec2& size=ImVec2(0,0)) {return ImGui::Button(label(key),size);}
// Translate both the caption and preview of custom combo menus.
inline bool BeginCombo(const char* key,const char* preview,ImGuiComboFlags flags=0) {field_layout_detail::Label field(key);return ImGui::BeginCombo(field.get(),text(preview),flags);}
// Translate custom-painted UI captions with the same font and clipping as their original drawing.
inline void drawText(ImDrawList* draw,const ImVec2& position,ImU32 color,const char* value,const char* end=nullptr) {
    draw->AddText(position,color,end?value:text(value),end);
}
// Preserve explicit text ranges while translating ordinary drawn labels.
inline void drawText(ImDrawList* draw,ImFont* font,float size,const ImVec2& position,ImU32 color,const char* value,const char* end=nullptr,float wrap=0,const ImVec4* clip=nullptr) {
    draw->AddText(font,size,position,color,end?value:text(value),end,wrap,clip);
}
// Preserve packed-list option indices while translating each visible entry.
inline bool Combo(const char* key,int* selected,const char* entries,int height=-1) {field_layout_detail::Label field(key);return ImGui::Combo(field.get(),selected,items(entries),height);}
// Translate fixed arrays used by theme and legacy selectors without changing their storage.
inline bool Combo(const char* key,int* selected,const char* const entries[],int count,int height=-1) {
    std::vector<const char*> translated;translated.reserve(count);
    for(int i=0;i<count;++i) translated.push_back(text(entries[i]));
    field_layout_detail::Label field(key);return ImGui::Combo(field.get(),selected,translated.data(),count,height);
}
}
