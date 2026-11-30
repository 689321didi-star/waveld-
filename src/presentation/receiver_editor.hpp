#pragma once
#include "source_editor.hpp"
#include "../workbench/receiver_geometry.hpp"
#include "implot.h"

namespace wave3d::ui {
struct ReceiverEditor {
    using Geometry=workbench::ReceiverGeometry;
    using Validate=std::function<std::string(const Geometry&,const std::vector<PhysicalPoint3D>&,std::vector<bool>&)>;
    workbench::Config* config=nullptr;
    SourceEditor* sources=nullptr;
    std::optional<Grid3D> domain;
    const void* model_token=nullptr;
    bool locked=false,busy=false,editing=false,active_array=false,have_modes=false;
    Geometry committed,line_saved,array_saved,line,array,cached;
    std::string committed_problem,problem;
    std::vector<PhysicalPoint3D> points;
    std::vector<bool> invalid;
    std::vector<double> good_x,good_y,bad_x,bad_y;
    Validate validate;
    std::function<void(const Geometry&)> submit;
    bool cache_valid=false,committed_checked=false,fit_requested=true,have_view=false;
    bool drawing=false;
    std::optional<std::array<double,2>> first_click;
    std::array<double,2> corner[2]{};
    ImPlotRect view;
    ImVec2 plot_min{},plot_max{};
    enum class Fit { Model, Layout } fit=Fit::Model;
    using Properties=ModelGridEditor;

    Geometry& draft(){return active_array?array:line;}
    bool editable()const{return config&&domain&&!locked&&!busy;}
    const char* reason()const{return !domain?u8"请先导入模型":locked?u8"请先终止当前模拟":busy?u8"操作处理中":nullptr;}
    void set_domain(std::optional<Grid3D> next,const void* token){
        const bool changed=bool(next)!=bool(domain)||(next&&domain&&!same_grid_geometry(*next,*domain));
        if(token!=model_token||changed){cache_valid=false;committed_checked=false;
            if(token!=model_token||!domain||!next||domain->nx!=next->nx||domain->ny!=next->ny||domain->dx_m!=next->dx_m||domain->dy_m!=next->dy_m){fit_requested=true;fit=Fit::Model;have_view=false;}}
        domain=next;model_token=token;
    }
    std::string check(const Geometry& spec,std::vector<PhysicalPoint3D>& out,std::vector<bool>& bad){
        out.clear();bad.clear();auto result=spec.error();if(!result.empty())return result;
        out=spec.positions();bad.assign(out.size(),false);
        if(!domain)return u8"请先导入模型。";
        return validate?validate(spec,out,bad):u8"接收采样校验尚未连接。";
    }
    void sync(){
        if(!config)return;const auto next=Geometry::read(*config);
        if(!committed_checked||committed!=next){committed=next;std::vector<PhysicalPoint3D> p;std::vector<bool> bad;
            committed_problem=check(committed,p,bad);committed_checked=true;}
    }
    void reset_corners(){corner[0]=draft().first;corner[1]=draft().last;}
    void begin(){
        sync();
        if(!have_modes){line_saved=committed;line_saved.array=false;line_saved.ny=1;
            array_saved=committed;array_saved.array=true;array_saved.nx=std::max(2,array_saved.nx);array_saved.ny=std::max(2,array_saved.ny);
            if(domain){const auto max=physical_domain_max(*domain);for(int a=0;a<2;++a)if(array_saved.first[a]==array_saved.last[a]){array_saved.first[a]=0;array_saved.last[a]=(a?max.y_m:max.x_m);}}}
        line=line_saved;array=array_saved;active_array=committed.array;draft()=committed;
        editing=true;drawing=false;first_click.reset();cache_valid=false;reset_corners();
        if(!have_view){fit_requested=true;fit=Fit::Model;}
    }
    void cancel(){editing=false;drawing=false;first_click.reset();}
    bool accept(){
        refresh();if(!editable()||!problem.empty()||!submit)return false;
        submit(draft());line_saved=line;array_saved=array;have_modes=true;committed_checked=false;sync();cancel();return true;
    }
    void refresh(){
        if(cache_valid&&cached==draft())return;cached=draft();cache_valid=true;
        problem=check(cached,points,invalid);good_x.clear();good_y.clear();bad_x.clear();bad_y.clear();
        const auto stride=std::max(std::size_t(1),(points.size()+1023)/1024);
        for(std::size_t i=0;i<points.size();++i){if(!std::isfinite(points[i].x_m)||!std::isfinite(points[i].y_m))continue;
            if(invalid[i]){bad_x.push_back(points[i].x_m);bad_y.push_back(points[i].y_m);}
            else if(i%stride==0||i+1==points.size()){good_x.push_back(points[i].x_m);good_y.push_back(points[i].y_m);}}
    }
    static void text_row(const char* label,const std::string& value){Properties::label(label);ImGui::AlignTextToFramePadding();ImGui::TextWrapped("%s",value.c_str());}
    static std::string number(double v){return display_number(v,9);}
    bool pair(const char* id,const char* label,std::array<double,2>& p,bool range=false){
        Properties::label(label);const float gap=ImGui::GetStyle().ItemInnerSpacing.x,w=std::max(1.f,(ImGui::GetContentRegionAvail().x-gap)*.5f);bool edited=false;
        ImGui::PushID(id);ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{Appearance::px(2),Appearance::px(2)});
        for(int a=0;a<2;++a){if(a)ImGui::SameLine(0,gap);ImGui::PushID(a);ImGui::SetNextItemWidth(w);
            edited|=readable_number_field("##Value",p[a],"",.5f);
            Properties::value_tip(range?(a?u8"最大值":u8"最小值"):(a?"Y":"X"),"m");ImGui::PopID();}
        ImGui::PopStyleVar();ImGui::PopID();return edited;
    }
    bool count(const char* id,const char* title,int& n,int minimum){
        Properties::label(title);const bool result=ImGui::DragInt(id,&n,1,minimum,Geometry::maximum_receivers,"%d",ImGuiSliderFlags_AlwaysClamp);
        Properties::value_tip(title,u8"个");return result;
    }
    void fields(){
        auto& d=draft();bool changed=false;ImGui::BeginDisabled(!editable());
        if(!active_array){changed|=pair("Start",u8"起点",d.first);ImGui::BeginDisabled(d.nx==1);changed|=pair("End",u8"终点",d.last);ImGui::EndDisabled();}
        else{std::array<double,2> x{d.first[0],d.last[0]},y{d.first[1],d.last[1]};
            if(pair("XRange",u8"X 范围",x,true)){d.first[0]=x[0];d.last[0]=x[1];changed=true;}
            if(pair("YRange",u8"Y 范围",y,true)){d.first[1]=y[0];d.last[1]=y[1];changed=true;}}
        Properties::label(u8"深度 Z");changed|=readable_number_field("##Depth",d.z,"",.5f);Properties::value_tip("Z","m");
        changed|=count("##CountX",active_array?u8"数量 X":u8"接收数量",d.nx,active_array?2:1);
        if(active_array)changed|=count("##CountY",u8"数量 Y",d.ny,2);
        ImGui::EndDisabled();
        const bool valid=d.error().empty();const auto spacing=valid?d.spacing():std::array<double,2>{0,0};
        text_row(active_array?u8"间距 X":u8"接收间距",valid&&(active_array||d.nx>1)?number(spacing[0]):u8"—");Properties::value_tip(active_array?"X":u8"间距","m");
        if(active_array){text_row(u8"间距 Y",valid?number(spacing[1]):u8"—");Properties::value_tip("Y","m");text_row(u8"总数",std::to_string(d.count()));}
        ImGui::BeginDisabled(!editable());if(ImGui::Button(u8"重新绘制###Redraw",{-1,0})){drawing=true;first_click.reset();}ImGui::EndDisabled();
        Properties::summary_tip(u8"在平面图上点选位置，重新定义测线或面阵。");
        if(drawing)SourceEditor::note(first_click?u8"点击第二点完成，Esc 取消。":d.nx==1&&!active_array?u8"点击接收点，Esc 取消。":u8"依次点击两个点，Esc 取消。");
    }
    struct PlotScope {
        ImPlotStyle style=ImPlot::GetStyle();ImPlotInputMap input=ImPlot::GetInputMap();
        bool fit_double_clicked=ImGui::GetIO().MouseDoubleClicked[ImGuiMouseButton_Middle];
        PlotScope(bool hovered){auto& p=ImPlot::GetStyle();const auto& s=ImGui::GetStyle();
            p.Colors[ImPlotCol_FrameBg]=s.Colors[ImGuiCol_ChildBg];p.Colors[ImPlotCol_PlotBg]=s.Colors[ImGuiCol_WindowBg];
            p.Colors[ImPlotCol_PlotBorder]=s.Colors[ImGuiCol_Border];p.Colors[ImPlotCol_AxisText]=s.Colors[ImGuiCol_Text];p.Colors[ImPlotCol_InlayText]=s.Colors[ImGuiCol_Text];
            auto grid=s.Colors[ImGuiCol_TextDisabled];grid.w=.16f;p.Colors[ImPlotCol_AxisGrid]=grid;p.Colors[ImPlotCol_AxisTick]=grid;
            p.Colors[ImPlotCol_LegendBg]=s.Colors[ImGuiCol_PopupBg];p.Colors[ImPlotCol_LegendText]=s.Colors[ImGuiCol_Text];p.Colors[ImPlotCol_LegendBorder]=s.Colors[ImGuiCol_Border];
            p.PlotPadding={Appearance::px(8),Appearance::px(8)};p.PlotMinSize={1,1};p.LabelPadding={Appearance::px(4),Appearance::px(4)};
            auto& m=ImPlot::GetInputMap();m.Pan=ImGuiMouseButton_Middle;m.Fit=ImGuiMouseButton_Middle;m.Select=ImGuiMouseButton_Right;m.PanMod=0;m.ZoomMod=0;m.OverrideMod=0;m.ZoomRate=hovered?.1f:0;
            // Fit only through the explicit view buttons; keep middle dragging
            // from triggering the default double-click fit gesture.
            ImGui::GetIO().MouseDoubleClicked[ImGuiMouseButton_Middle]=false;
        }
        ~PlotScope(){ImPlot::GetStyle()=style;ImPlot::GetInputMap()=input;ImGui::GetIO().MouseDoubleClicked[ImGuiMouseButton_Middle]=fit_double_clicked;}
    };
    void request_fit(Fit next){fit=next;fit_requested=true;}
    void canvas(){
        const bool hovered=ImGui::IsMouseHoveringRect(plot_min,plot_max);
        PlotScope scope(hovered);
        if(ImPlot::BeginPlot("##ReceiverXY",{-1,-1},ImPlotFlags_Equal|ImPlotFlags_NoTitle|ImPlotFlags_NoMenus|ImPlotFlags_NoBoxSelect|ImPlotFlags_NoMouseText|ImPlotFlags_NoLegend)){
            ImPlot::SetupAxes("X","Y",ImPlotAxisFlags_NoHighlight,ImPlotAxisFlags_NoHighlight);
            if(fit_requested){const auto max=physical_domain_max(*domain);double x0=0,y0=0,x1=max.x_m,y1=max.y_m;
                const auto& d=draft();if(fit==Fit::Layout&&d.error().empty()){x0=std::min(d.first[0],d.last[0]);x1=std::max(d.first[0],d.last[0]);y0=std::min(d.first[1],d.last[1]);y1=std::max(d.first[1],d.last[1]);
                    if(!d.array&&d.nx==1){x0=x1=d.first[0];y0=y1=d.first[1];}}
                const double pixels_x=plot_max.x-plot_min.x,pixels_y=plot_max.y-plot_min.y;
                const double aspect=pixels_x>0&&pixels_y>0?pixels_x/pixels_y:1;
                double span_x=std::max(x1-x0,double(domain->dx_m)*2)*1.16,span_y=std::max(y1-y0,double(domain->dy_m)*2)*1.16;
                span_x=std::max(span_x,span_y*aspect);span_y=span_x/aspect;
                const double cx=x0*.5+x1*.5,cy=y0*.5+y1*.5;
                ImPlot::SetupAxesLimits(cx-span_x*.5,cx+span_x*.5,cy-span_y*.5,cy+span_y*.5,ImPlotCond_Always);
                // The first frame measures the real plot rectangle (including
                // ticks/legend); finish the initial fit once on the next frame.
                fit_requested=pixels_x<=0||pixels_y<=0;
            }else if(have_view)ImPlot::SetupAxesLimits(view.X.Min,view.X.Max,view.Y.Min,view.Y.Max,ImPlotCond_Once);
            const auto max=physical_domain_max(*domain);double mx[]{0,max.x_m,max.x_m,0,0},my[]{0,0,max.y_m,max.y_m,0};
            ImPlot::SetNextLineStyle(ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled),Appearance::px(1));ImPlot::PlotLine("##Model",mx,my,5);
            auto& d=draft();auto accent=ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);const auto color=problem.empty()?accent:Appearance::error_color;
            if(std::isfinite(d.first[0])&&std::isfinite(d.first[1])&&std::isfinite(d.last[0])&&std::isfinite(d.last[1])){
                if(active_array){double xs[]{d.first[0],d.last[0],d.last[0],d.first[0],d.first[0]},ys[]{d.first[1],d.first[1],d.last[1],d.last[1],d.first[1]};
                    ImPlot::PushPlotClipRect();auto fill=color;fill.w=.08f;auto a=ImPlot::PlotToPixels(d.first[0],d.first[1]),b=ImPlot::PlotToPixels(d.last[0],d.last[1]);
                    ImPlot::GetPlotDrawList()->AddRectFilled({std::min(a.x,b.x),std::min(a.y,b.y)},{std::max(a.x,b.x),std::max(a.y,b.y)},ImGui::ColorConvertFloat4ToU32(fill));ImPlot::PopPlotClipRect();
                    ImPlot::SetNextLineStyle(color,Appearance::px(1));ImPlot::PlotLine("##Rectangle",xs,ys,5);
                }else if(d.nx>1){double xs[]{d.first[0],d.last[0]},ys[]{d.first[1],d.last[1]};ImPlot::SetNextLineStyle(color,Appearance::px(1));ImPlot::PlotLine("##Line",xs,ys,2);}}
            ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle,Appearance::px(2),accent,1,accent);ImPlot::PlotScatter(u8"接收器 · 圆点",good_x.data(),good_y.data(),int(good_x.size()));
            if(!bad_x.empty()){ImPlot::SetNextMarkerStyle(ImPlotMarker_Cross,Appearance::px(3),Appearance::error_color,1,Appearance::error_color);ImPlot::PlotScatter(u8"越界",bad_x.data(),bad_y.data(),int(bad_x.size()));}
            std::vector<double> sx,sy;
            if(sources&&sources->sequence.multiple){for(const auto& s:sources->sequence.points)if(s.enabled&&std::isfinite(s.position[0])&&std::isfinite(s.position[1])){sx.push_back(s.position[0]);sy.push_back(s.position[1]);}}
            else if(config&&std::isfinite(config->source[0])&&std::isfinite(config->source[1])){sx.push_back(config->source[0]);sy.push_back(config->source[1]);}
            ImPlot::SetNextMarkerStyle(ImPlotMarker_Up,Appearance::px(5),ImGui::GetStyleColorVec4(ImGuiCol_Text),1,ImGui::GetStyleColorVec4(ImGuiCol_Text));ImPlot::PlotScatter(u8"震源 · 三角",sx.data(),sy.data(),int(sx.size()));
            bool moved=false,control_hovered=false;
            const auto flags=ImPlotDragToolFlags_NoFit|((!editable()||drawing)?ImPlotDragToolFlags_NoInputs:0);
            const int controls=active_array||d.nx>1?2:1;
            for(int i=0;i<controls;++i){if(!std::isfinite(corner[i][0])||!std::isfinite(corner[i][1]))continue;bool h=false,held=false;
                moved|=ImPlot::DragPoint(10+i,&corner[i][0],&corner[i][1],color,Appearance::px(6),flags,nullptr,&h,&held);control_hovered|=h||held;
                ImPlot::PlotText(active_array?(i?u8"角点 B":u8"角点 A"):(i?u8"终点":u8"起点"),corner[i][0],corner[i][1],{0,-Appearance::px(14)});}
            if(moved){d.first=corner[0];d.last=corner[1];d.normalize();cache_valid=false;}
            if(drawing&&editable()){
                if(ImGui::IsKeyPressed(ImGuiKey_Escape,false)){drawing=false;first_click.reset();}
                else if(ImPlot::IsPlotHovered()&&!control_hovered&&ImGui::IsMouseClicked(ImGuiMouseButton_Left)){
                    const auto p=ImPlot::GetPlotMousePos();const std::array<double,2> here{p.x,p.y};
                    if(first_click){d.first=*first_click;d.last=here;d.normalize();reset_corners();cache_valid=false;drawing=false;first_click.reset();}
                    else if(!active_array&&d.nx==1){d.first=d.last=here;reset_corners();cache_valid=false;drawing=false;}
                    else first_click=here;}
                if(first_click){const auto p=ImPlot::GetPlotMousePos();double xs[]{(*first_click)[0],p.x},ys[]{(*first_click)[1],p.y};ImPlot::SetNextLineStyle(accent);ImPlot::PlotLine("##Pending",xs,ys,2);}}
            plot_min=ImPlot::GetPlotPos();const auto size=ImPlot::GetPlotSize();plot_max={plot_min.x+size.x,plot_min.y+size.y};view=ImPlot::GetPlotLimits();have_view=true;ImPlot::EndPlot();
        }
    }
    void popup(){
        if(!editing)return;refresh();const auto viewport=ImGui::GetMainViewport()->WorkSize;
        const ImVec2 maximum{std::max(1.f,viewport.x-24),std::max(1.f,viewport.y-24)};
        ImGui::SetNextWindowSizeConstraints({std::min(Appearance::px(820),maximum.x),std::min(Appearance::px(470),maximum.y)},maximum);
        ImGui::SetNextWindowSize({std::min(Appearance::px(1120),maximum.x),std::min(Appearance::px(640),maximum.y)},ImGuiCond_Appearing);
        bool open=true;if(ImGui::BeginPopupModal(u8"配置接收器###Receivers.Editor",&open,ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse)){
            ImGui::BeginDisabled(!editable());const float width=Appearance::px(70);
            for(int i=0;i<2;++i){if(i)ImGui::SameLine();const bool selected=active_array==(i==1);if(selected)ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
                if(ImGui::Button(i?u8"面阵###Array":u8"测线###Line",{width,0})&&!selected){active_array=i;drawing=false;first_click.reset();reset_corners();cache_valid=false;}
                if(selected)ImGui::PopStyleColor();}ImGui::EndDisabled();
            ImGui::SameLine(0,Appearance::px(12));if(ImGui::Button(u8"全模型###FitModel"))request_fit(Fit::Model);
            Properties::summary_tip(u8"将平面图缩放至完整模型范围。");
            ImGui::SameLine();if(ImGui::Button(u8"适配布置###FitLayout"))request_fit(Fit::Layout);
            Properties::summary_tip(points.size()>1024?
                u8"缩放至当前接收器布置。滚轮缩放 · 中键平移 · 拖点调整。当前视图已抽稀。":
                u8"缩放至当前接收器布置。滚轮缩放 · 中键平移 · 拖点调整。");
            ImGui::SameLine(0,Appearance::px(12));ImGui::TextDisabled("%s",u8"圆点：接收器 · 三角：震源");
            const float wrap=std::max(1.f,ImGui::GetContentRegionAvail().x);
            const float error_height=problem.empty()?0:ImGui::CalcTextSize(problem.c_str(),nullptr,false,wrap).y+ImGui::GetStyle().ItemSpacing.y;
            const float footer=ImGui::GetFrameHeightWithSpacing()+error_height+
                2*ImGui::GetStyle().CellPadding.y+2*ImGui::GetStyle().ItemSpacing.y;
            const float body=std::max(ImGui::GetFrameHeight()*4,ImGui::GetContentRegionAvail().y-footer);
            if(ImGui::BeginTable("Body",2,ImGuiTableFlags_SizingStretchProp)){
                ImGui::TableSetupColumn("Parameters",ImGuiTableColumnFlags_WidthFixed,std::min(Appearance::px(220),ImGui::GetContentRegionAvail().x*.28f));ImGui::TableSetupColumn("Canvas");
                ImGui::TableNextColumn();if(ImGui::BeginChild("Numbers",{0,body}))fields();ImGui::EndChild();
                refresh();ImGui::TableNextColumn();if(ImGui::BeginChild("XY",{0,body}))canvas();ImGui::EndChild();ImGui::EndTable();}
            refresh();SourceEditor::error(problem);
            ImGui::BeginDisabled(!editable()||!problem.empty()||drawing);if(ImGui::Button(u8"确定###Accept")&&accept())ImGui::CloseCurrentPopup();ImGui::EndDisabled();
            Properties::summary_tip(draft().summary()+u8"\nX 向东，Y 向北；多炮共用固定接收位置。");
            ImGui::SameLine();if(ImGui::Button(u8"取消###Cancel")){cancel();ImGui::CloseCurrentPopup();}
            ImGui::EndPopup();}
        if(!open||!ImGui::IsPopupOpen(u8"配置接收器###Receivers.Editor"))cancel();
    }
    void draw(){
        if(!config)return;sync();ImGui::PushID("Survey.Receivers");
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,Appearance::px(2));ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{Appearance::px(8),Appearance::px(2)});ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{Appearance::px(4),Appearance::px(2)});ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing,{Appearance::px(2),Appearance::px(4)});
        ImGui::Separator();ImGui::TextUnformatted(u8"接收器");
        const auto summary=committed.summary();
        Properties::label(u8"接收器布置");ImGui::BeginDisabled(!editable());
        if(ImGui::Button(u8"配置接收器…###Configure",{-1,0})){begin();ImGui::OpenPopup(u8"配置接收器###Receivers.Editor");}ImGui::EndDisabled();
        Properties::summary_tip(reason()?std::string_view(reason()):std::string_view(summary));
        if(domain)SourceEditor::error(committed_problem);
        constexpr const char* components_help=u8"固定记录 Vx、Vy、Vz 三个速度分量，单位 m/s。";
        Properties::label(u8"记录分量");ImGui::BeginDisabled();for(const char* component:{"Vx","Vy","Vz"}){if(component[1]!='x')ImGui::SameLine(0,Appearance::px(2));bool enabled=true;ImGui::Checkbox(component,&enabled);
            Properties::summary_tip(components_help);}ImGui::EndDisabled();
        popup();ImGui::PopStyleVar(5);ImGui::PopID();
    }
};
} // namespace wave3d::ui
