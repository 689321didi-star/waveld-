#include "presentation/AppWidgets.h"
#include "presentation/SectionState.h"
#include "presentation/model_grid_editor.hpp"
#include "presentation/readable_number_field.hpp"
#include "presentation/source_radiation_geometry.hpp"
#include "wave3d/acquisition/moment_source_injector.hpp"
#include "implot.h"
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>

namespace W=AppUi::Widgets;
namespace {
int checks=0;
void check(bool condition,const std::string& message){++checks;if(!condition)throw std::runtime_error(message);}
bool near(float a,float b){return std::abs(a-b)<1.1f;}
struct Context {
    Context(){
        IMGUI_CHECKVERSION();ImGui::CreateContext();ImPlot::CreateContext();
        auto& io=ImGui::GetIO();io.IniFilename=nullptr;io.LogFilename=nullptr;
        io.DisplaySize={1600,1200};io.DeltaTime=1.f/60;io.Fonts->AddFontDefault();
        unsigned char* pixels=nullptr;int width=0,height=0;
        io.Fonts->GetTexDataAsRGBA32(&pixels,&width,&height);
        check(pixels&&width>0&&height>0,"Headless font atlas was not built");
        io.Fonts->SetTexID(ImTextureID(1)); // CPU draw-list token; no graphics backend is created.
    }
    ~Context(){ImPlot::DestroyContext();ImGui::DestroyContext();}
    template<class F>void frame(F draw){ImGui::NewFrame();draw();ImGui::Render();}
    void mouse(ImVec2 position,bool down=false){auto& io=ImGui::GetIO();io.AddMousePosEvent(position.x,position.y);io.AddMouseButtonEvent(ImGuiMouseButton_Left,down);}
    void no_mouse(){mouse({-10000,-10000});}
};
void begin_window(const char* name,ImVec2 position={20,20}){
    ImGui::SetNextWindowPos(position);ImGui::SetNextWindowSize({740,1000});
    check(ImGui::Begin(name,nullptr,ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_NoResize|
        ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollbar),"Headless test window was clipped");
}
void parameter_summary_tooltips(Context& context){
    using Editor=wave3d::ui::ModelGridEditor;
    constexpr const char* help="Fixed sampling interval, in microseconds.";
    constexpr const char* button_help="Inspect the configured receiver layout.";
    ImVec2 label,control,button;
    float row_height=0;
    std::string rendered;
    const auto draw=[&]{
        begin_window("Parameter summary test");
        ImGui::LogToBuffer();
        const float top=ImGui::GetCursorPosY();
        Editor::label("Sampling interval (us)");
        label=GImGui->LastItemData.Rect.GetCenter();
        int value=1000;
        ImGui::InputInt("##Interval",&value,0);
        control=GImGui->LastItemData.Rect.GetCenter();
        Editor::summary_tip(help);
        row_height=ImGui::GetCursorPosY()-top;
        ImGui::BeginDisabled();
        ImGui::Button("Receiver configuration");
        button=GImGui->LastItemData.Rect.GetCenter();
        Editor::summary_tip(button_help);
        ImGui::EndDisabled();
        rendered=GImGui->LogBuffer.c_str();
        ImGui::LogFinish();
        ImGui::End();
    };
    const auto contains=[&](const char* content){return rendered.find(content)!=std::string::npos;};
    context.no_mouse();context.frame(draw);context.frame(draw);
    const auto compact_height=row_height;
    check(!contains(help)&&!contains(button_help),"Help text was visible without a hovered parameter");
    context.mouse(label);context.frame(draw);
    check(!contains(help)&&!contains(button_help),"The left-hand label displayed the summary");
    context.mouse(control);context.frame(draw);
    check(contains(help)&&!contains(button_help)&&near(compact_height,row_height),"Value hover missed help or changed row height");
    context.mouse(button);context.frame(draw);
    check(contains(button_help)&&!contains(help),"Disabled button did not expose its summary");
    context.no_mouse();context.frame(draw);
    check(!contains(help)&&!contains(button_help),"Parameter summary stayed visible after pointer left");
}
void number_formatting(){
    using wave3d::ui::display_number;
    using wave3d::ui::display_quantity;
    check(display_quantity(1e11,u8"N·m")==u8"100 GN·m","Moment scale did not use a readable SI prefix");
    check(display_quantity(-3.54412528e10,u8"N·m",9)==u8"-35.4412528 GN·m","Negative moment was displayed incorrectly");
    check(display_quantity(9.9e9,"Pa")=="9.9 GPa","Pressure did not use a readable SI prefix");
    check(display_quantity(.0000025,"m/s")==u8"2.5 µm/s","Velocity did not use a readable SI prefix");
    check(display_quantity(.25,"s")=="0.25 s","Unscaled quantity changed unit");
    check(display_number(-.00000125)=="-0.00000125","Small decimal did not retain sign and digits");
    check(display_number(1e11)==u8"1 × 10^11"&&display_number(1.25e-8)==u8"1.25 × 10^-8",
        "Extreme unitless values did not use an explicit power of ten");
    check(display_number(-0.)=="0"&&display_quantity(0,"Pa")=="0 Pa","Zero used the wrong sign or unit");
    check(display_quantity(std::numeric_limits<double>::quiet_NaN(),"Pa")==u8"—","Nonfinite value did not show a placeholder");
}
void source_radiation_geometry(){
    namespace r=wave3d::ui::source_radiation;
    using r::Direction;
    using r::Components;
    const auto close=[](double a,double b,double tol=2e-11){return std::abs(a-b)<tol;};
    const Direction east{1,0,0},north{0,1,0},down{0,0,1};
    check(r::equal_area(east)==std::array<double,2>{1,0}&&r::equal_area(north)==std::array<double,2>{0,1}&&
          r::equal_area(down)==std::array<double,2>{0,0},"END map orientation is wrong");
    const auto a=r::lower_hemisphere(.4,.3);
    check(a[0]>0&&a[1]>0&&a[2]>0&&close(r::norm(a),1),"Lower Lambert map is not a unit ray");

    r::RadiationGeometry geometry;
    const Components iso{1,1,1,0,0,0};
    geometry.update(iso);
    check(geometry.p_zero.curves.empty()&&geometry.p_zero.points.empty()&&
          geometry.s_zero.all&&geometry.s_scale==0,"ISO has spurious nodes or S radiation");
    for(const auto& sample:geometry.lower)
        check(close(sample.value.p,1)&&sample.value.s==0,"ISO P factor is not constant");

    const Components dc{0,0,0,1,0,0};
    geometry.update(dc);
    check(geometry.p_zero.curves.size()==2&&close(geometry.p_scale,1)&&close(geometry.s_scale,1),
          "DC principal moments or nodal plane count are wrong");
    const auto normal=[](const r::Curve& curve){return r::unit(r::cross(curve[0],curve[curve.size()/4]));};
    check(close(r::dot(normal(geometry.p_zero.curves[0]),normal(geometry.p_zero.curves[1])),0),
          "DC nodal planes are not orthogonal");
    for(double e:{-.4,.4})for(double n:{-.3,.3}){
        const auto ray=r::lower_hemisphere(e,n);
        const auto pattern=r::radiation(dc,ray);
        check((pattern.p>0)==(e*n>0)&&close(pattern.p,2*ray[0]*ray[1]),"DC alternating polarity is wrong");
    }

    const Components tensile{1./3,1./3,1,0,0,0};
    geometry.update(tensile);
    check(geometry.p_zero.curves.empty()&&geometry.p_zero.points.empty()&&
          geometry.s_zero.curves.size()==1&&geometry.s_zero.points.size()==2,"Tensile nodal geometry is wrong");
    check(close(r::radiation(tensile,east).p,1./3)&&close(r::radiation(tensile,down).p,1)&&
          r::radiation(tensile,east).s==0&&r::radiation(tensile,down).s==0&&
          close(r::radiation(tensile,r::unit({1,0,1})).s,1./3),"Tensile P/S reference amplitudes differ");

    const Components mixed{.91,-.62,.24,.31,-.27,.38};
    geometry.update(mixed);
    check(geometry.p_zero.curves.size()==2&&!geometry.p_zero.lower_arcs.empty()&&
          geometry.s_zero.curves.empty()&&geometry.s_zero.points.size()==6,"Mixed P/S zero sets differ");
    for(const auto& axis:geometry.axes){
        check(close(r::norm(axis.direction),1)&&close(r::radiation(mixed,axis.direction).p,axis.moment)&&
            r::radiation(mixed,axis.direction).s<2e-11,"Principal axis residual exceeds tolerance");
    }
    const auto& curve=geometry.p_zero.curves[0];
    check(std::abs(r::dot(normal(curve),curve[curve.size()/2]))>.05,
          "Mixed nodal curve was reduced to a plane");
    for(const auto& c:geometry.p_zero.curves)for(const auto& ray:c)
        check(close(r::norm(ray),1)&&close(r::p_amplitude(mixed,ray),0),"P contour misses the unit-sphere root");
    for(const auto& arc:geometry.p_zero.lower_arcs)for(const auto& ray:arc)
        check(ray[2]>=0&&close(r::p_amplitude(mixed,ray),0),"Lower nodal contour misses the P root");
    for(const auto& sample:geometry.lower){
        const auto& [x,y,z]=sample.direction;
        const Direction full{.91*x+.31*y-.27*z,.31*x-.62*y+.38*z,-.27*x+.38*y+.24*z};
        const double p=x*full[0]+y*full[1]+z*full[2];
        const Direction cross{y*full[2]-z*full[1],z*full[0]-x*full[2],x*full[1]-y*full[0]};
        const auto inverse=r::lower_hemisphere(sample.disk[0],sample.disk[1]);
        check(z>=0&&r::norm(r::add(inverse,r::scale(sample.direction,-1)))<2e-11&&
              close(sample.value.p,p)&&close(sample.value.s,r::norm(cross))&&
              close(r::dot(sample.direction,sample.value.shear),0)&&
              close(r::p_amplitude(mixed,r::scale(sample.direction,-1)),p),
              "Shared END sample, Lambert projection or P/S calculation disagrees");
    }
    for(const auto& triangle:geometry.polarities)for(auto k:triangle.vertices)
        check((triangle.positive?1:-1)*geometry.lower[k].value.p>=-2e-8,
              "Shared polarity triangle crosses a sign boundary");
    geometry.update({1,0,0,0,0,0});
    check(geometry.p_zero.curves.size()==1&&geometry.p_zero.points.empty(),"Rank-one P zero plane was lost");
    geometry.update({1,1,0,0,0,0});
    check(geometry.p_zero.curves.empty()&&geometry.p_zero.points.size()==2,"Semidefinite P zero poles were lost");

    for(const auto angles:{Direction{0,90,0},Direction{34,58,-27},Direction{270,86,111}}){
        const auto m=wave3d::double_couple_from_strike_dip_rake(1,angles[0],angles[1],angles[2]);
        const auto frame=r::fault_frame(angles[0],angles[1]);
        const auto slip=r::slip_direction(frame,angles[2]);
        const auto& [e,n,d]=frame.opening;
        const auto& [u,v,w]=slip;
        const Components components{m.m_xx_nm,m.m_yy_nm,m.m_zz_nm,m.m_xy_nm,m.m_xz_nm,m.m_yz_nm};
        const Components end{2*e*u,2*n*v,2*d*w,e*v+n*u,e*w+d*u,n*w+d*v};
        check(r::norm(r::add(r::apply(components,frame.opening),r::scale(slip,-1)))<2e-11&&
              std::equal(components.begin(),components.end(),end.begin(),[&](double x,double y){return close(x,y);}),
              "Configured fault and auxiliary planes disagree with the NED-to-END converter");
    }
    const wave3d::Grid3D grid{12,12,12,5,5,5,2};
    for(double sign:{1.,-1.}){
        const wave3d::SymmetricMomentTensor m{sign,sign,sign,0,0,0};
        wave3d::ElasticWavefield wave(grid);
        const auto source=wave3d::prepare_moment_tensor_source(grid,{25,25,25},0,m,{20,0,1});
        wave3d::inject_moment_tensor_source(wave,wave3d::prepare_moment_tensor_source_stencils(grid,source),0,.001);
        const auto sum=[](const auto& field){return std::accumulate(field.begin(),field.end(),0.);};
        const double increment=-sign*.001/125;
        check(close(sum(wave.sxx_pa),increment,2e-12)&&close(sum(wave.syy_pa),increment,2e-12)&&
              close(sum(wave.szz_pa),increment,2e-12)&&sum(wave.sxy_pa)==0&&
              close(r::radiation(*r::normalized(m),down).p,sign),
              "Preview tensor sign or the CPU stress injection convention changed");
    }
}
void number_field(Context& context,bool drag){
    auto& io=ImGui::GetIO();
    constexpr double original=123456789012.34567;
    double value=original;
    ImVec2 center;
    ImGuiID id=0;
    const auto draw=[&]{
        begin_window(drag?"Readable drag":"Readable input");
        ImGui::SetNextItemWidth(240);
        wave3d::ui::readable_number_field("##Moment",value,u8"N·m",drag?1e8f:0.f);
        id=ImGui::GetItemID();
        center=GImGui->LastItemData.Rect.GetCenter();
        ImGui::End();
    };
    context.no_mouse();context.frame(draw);context.frame(draw);
    check(value==original,"Idle rendering changed a precise base-unit input value");
    if(drag){
        io.AddKeyEvent(ImGuiMod_Ctrl,true);
        context.frame(draw);
    }
    context.mouse(center,true);context.frame(draw);
    const auto* input=ImGui::GetInputTextState(id);
    check(input&&ImGui::GetActiveID()==id&&value==original,
        drag?"Could not activate precise drag input":"Could not activate precise text input");
    check(std::string(input->TextA.Data)=="123456789012.34567","Active field did not show the exact base-unit value");
    if(drag)io.AddKeyEvent(ImGuiMod_Ctrl,false);
    context.mouse(center);context.frame(draw);
    io.AddInputCharactersUTF8("-9.123456789012345e10");context.frame(draw);
    io.AddKeyEvent(ImGuiKey_Enter,true);context.frame(draw);
    io.AddKeyEvent(ImGuiKey_Enter,false);context.no_mouse();context.frame(draw);
    check(value==-9.123456789012345e10,"Typed exponent was rounded or converted using the display unit");
    check(ImGui::GetActiveID()!=id,"Enter did not exit precise numeric input");
}
struct Measurement {ImGuiID id=0;ImRect rectangle;ImVec2 start;float available=0;bool caption_vertices=false;};
template<class F>Measurement measure(F draw){
    Measurement result;result.start=ImGui::GetCursorScreenPos();result.available=ImGui::GetContentRegionAvail().x;
    auto* window=ImGui::GetCurrentWindow();const int depth=window->IDStack.Size,first_vertex=window->DrawList->VtxBuffer.Size;
    ImGui::PushItemWidth(140);draw();ImGui::PopItemWidth();
    result.id=GImGui->LastItemData.ID;result.rectangle=GImGui->LastItemData.Rect;
    for(int i=first_vertex;i<window->DrawList->VtxBuffer.Size;++i)
        if(window->DrawList->VtxBuffer[i].pos.y<result.rectangle.Min.y-1)result.caption_vertices=true;
    check(window->IDStack.Size==depth,"Field rendering changed its owner's ID stack depth");
    return result;
}
void is_form_field(const Measurement& field,bool caption,const std::string& name){
    check(near(field.rectangle.Min.x,field.start.x),name+": field left edge changed");
    check(near(field.rectangle.GetWidth(),std::floor(field.available-1)),name+": field did not fill the available width");
    if(caption){
        check(field.rectangle.Min.y>=field.start.y+ImGui::GetTextLineHeightWithSpacing()-1,name+": caption was not above the field");
        check(field.caption_vertices,name+": no caption glyphs were emitted above the field rectangle");
    }else check(near(field.rectangle.Min.y,field.start.y),name+": hidden caption added a line");
}
Measurement input(Context& context,const char* key,bool form,AppUi::Language language){
    Measurement result;AppUi::setLanguage(language,false);context.no_mouse();
    context.frame([&]{begin_window("Field identity");ImGui::PushID("subject");
        W::FieldLayoutScope layout(form);float value=12.5f;result=measure([&]{W::InputFloat(key,&value);});
        ImGui::PopID();ImGui::End();});return result;
}
void field_identity(Context& context){
    const char* labels[]{"Spacing (m)","Uncatalogued technical scalar","##HiddenScalar",
        "Spacing (m)###PreservedScalar","Uncatalogued###LiteralStable","Spacing (m)##PrivateScalar"};
    for(const char* label:labels){
        const auto plain=input(context,label,false,AppUi::Language::English);
        const auto form=input(context,label,true,AppUi::Language::English);
        const auto chinese=input(context,label,true,AppUi::Language::Chinese);
        const auto plain_chinese=input(context,label,false,AppUi::Language::Chinese);
        check(plain.id!=0&&plain.id==form.id&&plain.id==chinese.id&&plain.id==plain_chinese.id,
            std::string(label)+": real InputFloat ID changed with layout or language");
        is_form_field(form,label[0]!='#',label);is_form_field(chinese,label[0]!='#',label);
    }
}
void field_scopes(Context& context){
    AppUi::setLanguage(AppUi::Language::English,false);context.no_mouse();
    context.frame([&]{begin_window("Nested field layout");
        const auto field=[&](const char* scope){ImGui::PushID(scope);float value=1;const auto result=measure([&]{W::InputFloat("Spacing (m)",&value);});ImGui::PopID();return result;};
        const auto initial=field("initial");check(near(initial.rectangle.Min.y,initial.start.y),"Field layout was enabled by default");
        {
            W::FieldLayoutScope outer;is_form_field(field("outer"),true,"outer scope");
            {W::FieldLayoutScope disabled(false);const auto normal=field("disabled");
                check(near(normal.rectangle.Min.y,normal.start.y)&&normal.rectangle.GetWidth()<normal.available-20,"Nested disabled scope retained form layout");}
            is_form_field(field("restored"),true,"restored outer scope");
            float scalar=.5f;int integer=3;float color[]{.2f,.4f,.6f};
            is_form_field(measure([&]{W::SliderFloat("Display gain",&scalar,0.f,1.f);}),true,"SliderFloat");
            is_form_field(measure([&]{W::DragInt("CPML cells",&integer);}),true,"DragInt");
            is_form_field(measure([&]{W::ColorEdit3("Uncatalogued material color",color);}),true,"ColorEdit3");
            bool value=false;
            auto unchanged=measure([&]{W::Checkbox("Physical grid",&value);});
            check(near(unchanged.rectangle.Min.y,unchanged.start.y)&&unchanged.rectangle.GetWidth()<unchanged.available-20,"Form layout changed a checkbox");
            unchanged=measure([&]{W::Button("Run");});
            check(near(unchanged.rectangle.Min.y,unchanged.start.y)&&unchanged.rectangle.GetWidth()<unchanged.available-20,"Form layout changed a button");
            unchanged=measure([&]{W::CollapsingHeader("Boundary conditions");});
            check(near(unchanged.rectangle.Min.y,unchanged.start.y),"Form layout added a caption to a header");
        }
        const auto final=field("final");check(near(final.rectangle.Min.y,final.start.y),"Outer scope did not restore the default layout");ImGui::End();
    });
}
void combo_case(Context& context,int kind,const char* label,bool form){
    AppUi::setLanguage(AppUi::Language::English,false);Measurement closed;bool opened=false;int selected=0;
    const auto draw=[&]{begin_window("Combo popup ownership");ImGui::PushID(kind);ImGui::PushID(label);
        auto* parent=ImGui::GetCurrentWindow();const int depth=parent->IDStack.Size;
        const auto expected=ImGui::GetID(AppUi::label(label));
        {
            W::FieldLayoutScope layout(form);
            closed=measure([&]{
                if(kind==0)W::Combo(label,&selected,"Run\0Pause\0");
                else if(kind==1){const char* entries[]{"Run","Pause"};W::Combo(label,&selected,entries,2);}
                else if(W::BeginCombo(label,"Run")){
                    opened=true;check(ImGui::GetCurrentWindow()!=parent,"BeginCombo did not enter its popup");
                    check(parent->IDStack.Size==depth,"BeginCombo retained the fallback ID override on its owner");
                    W::Selectable("Run");ImGui::CloseCurrentPopup();ImGui::EndCombo();
                }
            });
        }
        check(ImGui::GetCurrentWindow()==parent&&parent->IDStack.Size==depth,"Combo returned with an unbalanced owner context");
        if(!GImGui->OpenPopupStack.empty()){
            opened=true;check(GImGui->OpenPopupStack.back().Window!=nullptr,"Combo popup was opened but never rendered");
            ImGui::ClosePopupToLevel(0,true);
        }
        // EndPopup restores the parent item's data; assert the real widget ID.
        check(closed.id==expected,"Combo ID differs from its original localized control ID");
        ImGui::PopID();ImGui::PopID();ImGui::End();
    };
    // A newly appearing ImGui window first measures its contents while hidden;
    // submit a settled frame before delivering a real pointer event to it.
    context.no_mouse();context.frame(draw);context.frame(draw);const auto target=closed.rectangle.GetCenter();
    if(form)is_form_field(closed,label[0]!='#',"Combo layout");
    context.mouse(target,true);context.frame(draw);context.mouse(target,false);context.frame(draw);
    check(opened,std::string("A real mouse click did not open the Combo popup: kind=")+std::to_string(kind)+" label="+label+" form="+std::to_string(form));
    check(GImGui->BeginPopupStack.empty()&&GImGui->OpenPopupStack.empty(),"Combo left a popup active after cleanup");
}
void combo_checks(Context& context){
    for(int kind=0;kind<3;++kind){
        combo_case(context,kind,"Display",false);combo_case(context,kind,"Display",true);
        combo_case(context,kind,"Uncatalogued popup",true);combo_case(context,kind,"Display###StablePopup",true);
    }
    context.no_mouse();
}
struct Sections {
    Context& context;
    int selected=0,command_a=0,command_b=0;
    std::array<int,3> visits{};
    std::array<bool,3> open{};
    std::array<ImGuiID,3> ids{};
    ImRect first_rectangle;
    bool b_open=false;
    void draw(){
        begin_window("Section panel A");
        if(command_a){if(command_a>0)AppUi::SectionState::expand_all();else AppUi::SectionState::collapse_all();command_a=0;}
        if(ImGui::BeginTabBar("Actual parameter tabs")){
            const char* tabs[]{"Simulation","Source","Model I/O"};
            for(int i=0;i<3;++i)if(W::BeginTabItem(tabs[i],nullptr,i==selected?ImGuiTabItemFlags_SetSelected:ImGuiTabItemFlags_None)){
                ++visits[i];AppUi::SectionState::apply("Shared section");
                open[i]=W::CollapsingHeader("Shared section",i==2?ImGuiTreeNodeFlags_DefaultOpen:ImGuiTreeNodeFlags_None);
                ids[i]=GImGui->LastItemData.ID;if(i==0)first_rectangle=GImGui->LastItemData.Rect;
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::End();begin_window("Section panel B",{820,20});
        if(command_b){if(command_b>0)AppUi::SectionState::expand_all();else AppUi::SectionState::collapse_all();command_b=0;}
        AppUi::SectionState::apply("Shared section");b_open=W::CollapsingHeader("Shared section");ImGui::End();
    }
    void frame(){context.frame([&]{draw();});}
    void select(int tab){selected=tab;const int previous=visits[tab];
        for(int attempt=0;attempt<3&&visits[tab]==previous;++attempt)frame();
        check(visits[tab]>previous,"Requested real parameter tab was not submitted");}
};
void section_checks(Context& context){
    AppUi::setLanguage(AppUi::Language::English,false);context.no_mouse();Sections sections{context};
    sections.command_a=1;sections.select(0);
    check(sections.open[0]&&!sections.b_open,"Expand-all affected another window or failed in its own panel");
    sections.select(1);check(sections.open[1],"A late-visited real tab did not inherit the panel's expand command");
    check(sections.ids[0]!=sections.ids[1],"Same-caption headers in two real tabs have identical scoped IDs");
    sections.command_b=1;sections.select(0);check(sections.b_open&&sections.open[0],"Second panel could not maintain its independent command");
    const auto position=sections.first_rectangle.GetCenter();
    context.mouse(position,true);sections.frame();context.mouse(position,false);sections.frame();
    check(!sections.open[0],"Manual click did not collapse a header after expand-all");
    context.no_mouse();sections.frame();check(!sections.open[0],"Old expand command overrode a later manual collapse");
    sections.select(1);check(sections.open[1],"Manual collapse leaked to an identically named header in another tab");
    sections.select(0);check(!sections.open[0],"Manually collapsed tab lost its state after visiting another tab");
    sections.command_a=-1;sections.select(0);sections.select(1);
    check(!sections.open[0]&&!sections.open[1]&&sections.b_open,"Collapse-all leaked between windows or failed to reach a previously visited tab");
    sections.select(2);check(!sections.open[2],"A never-visited DefaultOpen tab did not inherit the latest collapse command");
    sections.command_a=1;sections.select(2);check(sections.open[2]&&sections.b_open,"A new command was not applied after the previous command was consumed");
}
}
int main(){
    try{
        Context context;check(AppUi::validateLanguageCatalog(),"Translation catalog is invalid");
        number_formatting();number_field(context,false);number_field(context,true);parameter_summary_tooltips(context);
        source_radiation_geometry();
        field_identity(context);field_scopes(context);combo_checks(context);section_checks(context);
        std::cout<<"UI presentation passed: "<<checks<<" CPU-only checks; stable control IDs, form geometry, nested scopes, real combo popups and per-panel/tab section state\n";return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
