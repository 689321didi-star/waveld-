#pragma once

#include "display_number.hpp"
#include "graphics/camera.hpp"
#include "source_radiation_geometry.hpp"
#include "workbench_appearance.hpp"
#include "../workbench/model.hpp"
#include <cstdio>

namespace wave3d::ui {

class SourceMechanismPreview {
    enum class Mode { Polarity, P, S };
    using Camera=graphics::PerspectiveOrbitCamera;
    using Direction=source_radiation::Direction;
    using Face=source_radiation::RadiationGeometry::Face;
    using Curve=source_radiation::Curve;
    static constexpr ImU32 positive=IM_COL32(230,133,75,255);
    static constexpr ImU32 negative=IM_COL32(74,139,203,255);
    static constexpr ImU32 neutral=IM_COL32(40,48,64,255);
    static constexpr ImU32 shear=IM_COL32(97,225,195,255);
    static constexpr ImU32 text=IM_COL32(222,231,240,255);
    static constexpr ImU32 contour=IM_COL32(246,237,220,255);
    static constexpr ImU32 fault=IM_COL32(245,182,100,255);
    static constexpr ImU32 auxiliary=IM_COL32(127,190,242,255);
    static constexpr ImU32 shear_node=IM_COL32(226,171,255,255);
    static constexpr ImU32 grid=IM_COL32(194,214,238,71);

    struct Plot {
        ImVec2 origin,center;
        float width,height,radius;
        bool hovered;
    };
    struct Projection {
        Camera::Basis camera;
        ImVec2 center;
        float focal;

        static glm::dvec3 world(const Direction& n){return {n[0],-n[2],n[1]};}
        double depth(const Direction& n)const{return glm::dot(camera.origin-world(n),camera.forward);}
        ImVec2 operator()(const Direction& n)const{
            const auto p=world(n);
            const double f=focal/depth(n);
            return {center.x+float(glm::dot(p,camera.right)*f),center.y-float(glm::dot(p,camera.up)*f)};
        }
        bool front(const Direction& n)const{return glm::dot(world(n),camera.origin)>1;}
        bool visible_on_lower(const Direction& n)const{
            if(front(n)||n[2]<1e-8)return true;
            if(camera.origin.y<=0)return false;
            const double t=n[2]/(n[2]+camera.origin.y);
            const auto rim=glm::mix(world(n),camera.origin,t);
            return glm::dot(rim,rim)<1.001;
        }
    };
    struct DepthFace {Face vertices;float depth;bool positive;};
    Mode mode_=Mode::Polarity;
    Camera camera_=initial_camera();
    float zoom_=1;
    source_radiation::RadiationGeometry data_;
    std::vector<DepthFace> depth_faces_;
    std::vector<ImVec2> projected_;
    std::vector<float> depths_;
    std::vector<ImU32> colors_;

    static Camera initial_camera(){
        Camera camera;
        camera.yaw=.72;camera.pitch=.57;camera.distance=3.5;
        return camera;
    }

    static void centered(ImDrawList& draw,ImVec2 p,const char* value,ImU32 color=text){
        const auto size=ImGui::CalcTextSize(value);
        draw.AddText({p.x-size.x*.5f,p.y-size.y*.5f},color,value);
    }

    static void arrow(ImDrawList& draw,ImVec2 a,ImVec2 b,ImU32 color,float size,float width){
        const float dx=b.x-a.x,dy=b.y-a.y,d=std::hypot(dx,dy);
        if(d<1)return;
        draw.AddLine(a,b,color,width);
        const float x=dx/d,y=dy/d,s=std::min(size,d*.55f);
        draw.AddTriangleFilled(b,{b.x-s*x-s*.46f*y,b.y-s*y+s*.46f*x},
            {b.x-s*x+s*.46f*y,b.y-s*y-s*.46f*x},color);
    }

    static ImU32 mix(ImU32 a,ImU32 b,double t){
        const auto x=ImGui::ColorConvertU32ToFloat4(a),y=ImGui::ColorConvertU32ToFloat4(b);
        const auto u=float(std::clamp(t,0.,1.));
        return ImGui::ColorConvertFloat4ToU32({x.x+u*(y.x-x.x),x.y+u*(y.y-x.y),x.z+u*(y.z-x.z),x.w+u*(y.w-x.w)});
    }

    ImU32 amplitude_color(const source_radiation::Radiation& value)const{
        if(mode_==Mode::S)return mix(neutral,shear,data_.s_zero.all?0:value.s/data_.s_scale);
        return mix(neutral,value.p>=0?positive:negative,std::abs(value.p)/data_.p_scale);
    }

    static void colored_face(ImDrawList& draw,const Face& face,const std::vector<ImVec2>& points,
                             const std::vector<ImU32>& colors){
        const auto uv=ImGui::GetFontTexUvWhitePixel();
        draw.PrimReserve(3,3);
        for(auto i:face)draw.PrimVtx(points[i],uv,colors[i]);
    }

    Plot canvas(const char* id,float height,bool orbit){
        const float width=ImGui::GetContentRegionAvail().x;
        const auto pos=ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton(id,{std::max(1.f,width),height});
        const bool hovered=ImGui::IsItemHovered();
        if(orbit){
            const auto& io=ImGui::GetIO();
            if(hovered){
                ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
                zoom_=std::clamp(zoom_*std::pow(1.12f,io.MouseWheel),.68f,1.38f);
            }
            if(ImGui::IsItemActive()&&ImGui::IsMouseDragging(ImGuiMouseButton_Left)){
                camera_.yaw=std::remainder(camera_.yaw-io.MouseDelta.x*.009,2*source_radiation::pi);
                camera_.pitch=std::clamp(camera_.pitch+io.MouseDelta.y*.009,-1.38,1.38);
            }
        }
        const float margin=ImGui::GetTextLineHeight()*.88f;
        const float radius=std::max(1.f,std::min(width,height)*.5f-margin);
        return {pos,{pos.x+width*.5f,pos.y+height*.5f},width,height,radius,hovered};
    }

    struct PlotClip {
        ImDrawList& draw;
        explicit PlotClip(const Plot& plot):draw(*ImGui::GetWindowDrawList()){
            draw.PushClipRect(plot.origin,{plot.origin.x+plot.width,plot.origin.y+plot.height},true);
        }
        ~PlotClip(){draw.PopClipRect();}
    };

    Projection project(const Plot& plot,bool lower)const{
        auto center=plot.center;
        if(lower)center.y-=plot.radius*.17f;
        return {camera_.basis(),center,plot.radius*zoom_*float(std::sqrt(camera_.distance*camera_.distance-1))*.91f};
    }

    static void axes(ImDrawList& draw,const Projection& project){
        constexpr const char* labels[]{"E","N","D"};
        constexpr ImU32 colors[]{IM_COL32(242,158,133,255),IM_COL32(139,226,173,255),IM_COL32(145,197,255,255)};
        const auto origin=project({0,0,0});
        draw.AddCircleFilled(origin,Appearance::px(2.3f),text);
        for(int i=0;i<3;++i){
            Direction n{};n[i]=1.18;
            const auto end=project(n);
            arrow(draw,origin,end,colors[i],Appearance::px(6),Appearance::px(1.35f));
            n[i]=1.32;
            centered(draw,project(n),labels[i],colors[i]);
        }
    }

    template<class Visible>
    static void draw_curve(ImDrawList& draw,const Curve& curve,const Projection& map,
                           ImU32 color,float width,Visible visible,bool dashed=false,bool show_back=false){
        for(std::size_t i=1;i<curve.size();++i){
            if(dashed&&(i%8>=4))continue;
            const bool front=visible(source_radiation::interpolate(curve[i-1],curve[i],.5));
            if(front||show_back)draw.AddLine(map(curve[i-1]),map(curve[i]),front?color:mix(0,color,.43),width);
        }
    }

    static void sphere_grid(ImDrawList& draw,const Projection& map,bool lower){
        using namespace source_radiation;
        const auto visible=[&](const Direction& n){return lower?map.visible_on_lower(n):map.front(n);};
        for(int j=lower?0:-2;j<=2;++j){
            const double lat=j*pi/6;
            const auto circle=closed_curve([&](double a){return Direction{std::cos(lat)*std::cos(a),std::cos(lat)*std::sin(a),std::sin(lat)};});
            draw_curve(draw,circle,map,j==0?IM_COL32(205,221,237,170):grid,Appearance::px(1),visible,false,!lower||j==0);
        }
        for(int i=0;i<12;++i){
            const double az=i*pi/6;
            Curve meridian;
            for(int j=lower?0:-24;j<=24;++j){
                const double lat=j*pi/48;
                meridian.push_back({std::cos(lat)*std::cos(az),std::cos(lat)*std::sin(az),std::sin(lat)});
            }
            draw_curve(draw,meridian,map,grid,Appearance::px(.8f),visible,false,!lower);
        }
    }

    static bool configured_plane(const workbench::Config& c){
        return c.mechanism==workbench::DoubleCouple||c.mechanism==workbench::Tensile||c.mechanism==workbench::Mixed;
    }

    static bool dc_spectrum(const source_radiation::RadiationGeometry& data){
        const auto& e=data.axes;
        return std::abs(e[1].moment)<source_radiation::node_tolerance&&
            std::abs(e[0].moment+e[2].moment)<source_radiation::node_tolerance;
    }

    static bool configured_dc(const workbench::Config& c){
        return c.mechanism==workbench::DoubleCouple||(c.mechanism==workbench::Mixed&&c.tensile_angle_deg==0);
    }

    void draw_focal(const Plot& plot,const workbench::Config& c){
        using namespace source_radiation;
        PlotClip clip(plot);
        auto& draw=clip.draw;
        const auto map=project(plot,false);
        const auto front=[&](const Direction& n){return map.front(n);};
        const float radius=plot.radius*zoom_*.91f;
        draw.AddCircleFilled(map.center,radius,IM_COL32(86,124,162,43),100);
        draw.AddCircle(map.center,radius,IM_COL32(149,187,223,145),100,Appearance::px(1.15f));
        sphere_grid(draw,map,false);

        if(configured_plane(c)){
            const auto frame=fault_frame(c.strike,c.source_dip);
            // A transparent disk shows the actual configured plane in space.
            const auto rim=great_circle(frame.opening);
            std::vector<ImVec2> plane;
            plane.reserve(rim.size()-1);
            for(std::size_t i=0;i+1<rim.size();++i)plane.push_back(map(rim[i]));
            double area=0;
            for(std::size_t i=0;i<plane.size();++i){
                const auto a=plane[i],b=plane[(i+1)%plane.size()];
                area+=double(a.x)*b.y-double(a.y)*b.x;
            }
            if(area<0)std::reverse(plane.begin(),plane.end());
            if(std::abs(area)>1)draw.AddConvexPolyFilled(plane.data(),int(plane.size()),IM_COL32(210,148,82,45));
            if(configured_dc(c)){
                const auto slip=slip_direction(frame,c.rake);
                draw_curve(draw,great_circle(slip),map,auxiliary,Appearance::px(1.6f),front,true,true);
            }else{
                arrow(draw,map({0,0,0}),map(scale(frame.opening,.86)),fault,Appearance::px(6),Appearance::px(1.3f));
                arrow(draw,map({0,0,0}),map(scale(frame.opening,-.86)),fault,Appearance::px(6),Appearance::px(1.3f));
            }
            draw_curve(draw,rim,map,fault,Appearance::px(1.8f),front,false,true);
        }
        const bool ambiguous_dc=!configured_plane(c)&&dc_spectrum(data_);
        if(!configured_dc(c)){
            std::size_t index=0;
            for(const auto& curve:data_.p_zero.curves){
                const auto color=ambiguous_dc?(index?auxiliary:fault):contour;
                draw_curve(draw,curve,map,color,Appearance::px(1.55f),front,ambiguous_dc&&index==1,true);
                ++index;
            }
            for(const auto& n:data_.p_zero.points)draw.AddCircleFilled(map(n),Appearance::px(3),contour);
        }
        if(dc_spectrum(data_)){
            constexpr const char* labels[]{"T","B","P"};
            for(std::size_t i=0;i<data_.axes.size();++i){
                auto n=data_.axes[i].direction;
                if(map.depth(n)>map.depth(scale(n,-1)))n=scale(n,-1);
                draw.AddCircleFilled(map(n),Appearance::px(3),text);
                const auto position=map(scale(n,1.07));
                centered(draw,{position.x+Appearance::px(5),position.y-Appearance::px(7)},labels[i]);
            }
        }
        axes(draw,map);
    }

    template<class Map,class Visible>
    void lower_details(ImDrawList& draw,Map map,Visible visible){
        using namespace source_radiation;
        const auto& nodes=mode_==Mode::S?data_.s_zero:data_.p_zero;
        const auto marker=mode_==Mode::S?shear_node:contour;
        for(const auto& arc:nodes.lower_arcs){
            if(!visible(interpolate(arc[0],arc[1],.5)))continue;
            const auto a=map(arc[0]),b=map(arc[1]);
            draw.AddLine(a,b,IM_COL32(22,25,32,210),Appearance::px(2.7f));
            draw.AddLine(a,b,marker,Appearance::px(1.25f));
        }
        for(const auto& n:nodes.lower_points)if(visible(n)){
            draw.AddCircleFilled(map(n),Appearance::px(3.7f),IM_COL32(20,23,28,255));
            draw.AddCircleFilled(map(n),Appearance::px(2.3f),marker);
        }
        if(mode_!=Mode::S||data_.s_zero.all)return;
        for(auto index:data_.polarization_sites){
            const auto& sample=data_.lower[index];
            if(sample.value.s<data_.s_scale*.09||!visible(sample.direction))continue;
            const auto n=sample.direction;
            const auto delta=scale(sample.value.shear,.12/sample.value.s);
            const auto a=unit(add(n,scale(delta,-.47))),b=unit(add(n,scale(delta,.53)));
            if(a[2]<0||b[2]<0)continue;
            arrow(draw,map(a),map(b),text,Appearance::px(4),Appearance::px(1.1f));
        }
    }

    void draw_lower(const Plot& plot){
        PlotClip clip(plot);
        auto& draw=clip.draw;
        const auto map=project(plot,true);
        projected_.clear();depths_.clear();colors_.clear();
        for(const auto& vertex:data_.lower){
            projected_.push_back(map(vertex.direction));depths_.push_back(float(map.depth(vertex.direction)));
            colors_.push_back(amplitude_color(vertex.value));
        }
        depth_faces_.clear();
        const auto collect=[&](const Face& face,bool sign){
            const float depth=(depths_[face[0]]+depths_[face[1]]+depths_[face[2]])/3;
            depth_faces_.push_back({face,depth,sign});
        };
        if(mode_==Mode::Polarity)for(const auto& face:data_.polarities)collect(face.vertices,face.positive);
        else for(const auto& face:data_.faces)collect(face,false);
        std::sort(depth_faces_.begin(),depth_faces_.end(),[](const auto& a,const auto& b){return a.depth>b.depth;});
        const auto flags=draw.Flags;
        draw.Flags&=~ImDrawListFlags_AntiAliasedFill;
        for(const auto& face:depth_faces_){
            const auto& v=face.vertices;
            if(mode_==Mode::Polarity)draw.AddTriangleFilled(projected_[v[0]],projected_[v[1]],projected_[v[2]],face.positive?positive:negative);
            else colored_face(draw,v,projected_,colors_);
        }
        draw.Flags=flags;
        sphere_grid(draw,map,true);
        lower_details(draw,map,[&](const Direction& n){return map.visible_on_lower(n);});
        axes(draw,map);
    }

    void draw_disk(const Plot& plot){
        using namespace source_radiation;
        PlotClip clip(plot);
        auto& draw=clip.draw;
        const auto xy=[&](const std::array<double,2>& p){
            return ImVec2{plot.center.x+float(p[0])*plot.radius,plot.center.y-float(p[1])*plot.radius};
        };
        projected_.clear();colors_.clear();
        for(const auto& sample:data_.lower){projected_.push_back(xy(sample.disk));colors_.push_back(amplitude_color(sample.value));}
        const auto flags=draw.Flags;
        draw.Flags&=~ImDrawListFlags_AntiAliasedFill;
        if(mode_==Mode::Polarity)for(const auto& face:data_.polarities){
            const auto& v=face.vertices;
            draw.AddTriangleFilled(projected_[v[0]],projected_[v[1]],projected_[v[2]],face.positive?positive:negative);
        }else for(const auto& face:data_.faces)colored_face(draw,face,projected_,colors_);
        draw.Flags=flags;
        lower_details(draw,[&](const Direction& n){return xy(equal_area(n));},[](const Direction&){return true;});
        draw.AddCircle(plot.center,plot.radius,text,96,Appearance::px(1.05f));
        const float r=plot.radius+ImGui::GetTextLineHeight()*.52f;
        centered(draw,{plot.center.x,plot.center.y-r},"N");
        centered(draw,{plot.center.x+r,plot.center.y},"E");
        centered(draw,{plot.center.x,plot.center.y+r},"S");
        centered(draw,{plot.center.x-r,plot.center.y},"W");
        if(plot.hovered){
            const auto mouse=ImGui::GetMousePos();
            const double x=(mouse.x-plot.center.x)/plot.radius,y=(plot.center.y-mouse.y)/plot.radius;
            if(x*x+y*y>1)return;
            const auto n=lower_hemisphere(x,y);
            const auto value=radiation(data_.tensor,n);
            const double az=std::atan2(n[0],n[1])*180/pi;
            ImGui::SetTooltip(u8"方位 %.1f° · 向下倾伏 %.1f°\nP %+.3f · |S| %.3f",az<0?az+360:az,
                std::asin(n[2])*180/pi,value.p/data_.p_scale,data_.s_zero.all?0:value.s/data_.s_scale);
        }
    }

    void legend(const workbench::Config& c){
        if(mode_==Mode::Polarity){
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(positive),u8"● 正极性 (+)");
            ImGui::SameLine();
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(negative),u8"● 负极性 (-)");
        }else{
            const bool s=mode_==Mode::S;
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(s?"|S|  0":"P  -1");
            ImGui::SameLine();
            const auto p=ImGui::GetCursorScreenPos();
            const float w=Appearance::px(104),h=ImGui::GetFrameHeight()*.46f;
            const float y=p.y+(ImGui::GetFrameHeight()-h)*.5f;
            auto& draw=*ImGui::GetWindowDrawList();
            if(!s)draw.AddRectFilledMultiColor({p.x,y},{p.x+w*.5f,y+h},negative,neutral,neutral,negative);
            draw.AddRectFilledMultiColor({p.x+(s?0:w*.5f),y},{p.x+w,y+h},neutral,s?shear:positive,s?shear:positive,neutral);
            ImGui::Dummy({w,ImGui::GetFrameHeight()});
            ImGui::SameLine();ImGui::TextUnformatted(s?"1":"+1");
            if(s){ImGui::SameLine();ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(shear_node),
                data_.s_zero.all?u8"各方向 S = 0":u8"紫色 S 节点 · 箭头为 S 偏振");}
        }
        ImGui::TextWrapped(u8"理论归一化远场辐射图，不代表实际接收振幅。二维采用下半球 Lambert 等面积投影，北向上。");
        if(configured_dc(c))
            ImGui::TextWrapped(u8"橙实线：指定断层面 · 蓝虚线：辅助面%s",mode_==Mode::S?"":u8" · 白线：P 零辐射");
        else if(configured_plane(c))
            ImGui::TextWrapped(u8"橙线：配置裂缝面 · %s",data_.p_zero.curves.empty()&&data_.p_zero.points.empty()?u8"无 P 波零辐射方向":u8"白线或白点：P 零辐射");
        else if(dc_spectrum(data_))
            ImGui::TextWrapped(u8"橙实线：节面 1 · 蓝虚线：节面 2（实际断层面未指定）");
        else if(data_.p_zero.curves.empty()&&data_.p_zero.points.empty())
            ImGui::TextDisabled(c.mechanism==workbench::Explosion?u8"各向同性：P 辐射方向因子恒定，无 P 波节面":u8"无 P 波零辐射方向");
        else ImGui::TextDisabled(u8"白线或白点：P 零辐射");
    }

    static void heading(const char* label,const char* english){
        ImGui::TextUnformatted(label);
        if(ImGui::CalcTextSize(label).x+ImGui::CalcTextSize(english).x+Appearance::px(16)<=
           ImGui::GetContentRegionAvail().x){
            ImGui::SameLine();
            ImGui::TextDisabled("%s",english);
        }else if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",english);
    }

public:
    int mode_index()const{return int(mode_);}
    std::array<double,3> view_state()const{return {camera_.yaw,camera_.pitch,zoom_};}
    const source_radiation::Components& sampled_tensor()const{return data_.tensor;}

    void draw(const workbench::Config& c,const std::optional<SymmetricMomentTensor>& tensor,float height){
        if(c.source_kind==1){
            const auto plot=canvas("##SurfaceLoad",Appearance::px(62),false);
            {
                PlotClip clip(plot);
                auto& d=clip.draw;
                const auto p=plot.center;
                const float w=std::min(plot.width*.3f,Appearance::px(136));
                d.AddLine({p.x-w,p.y+9},{p.x+w,p.y+9},text,Appearance::px(1.5f));
                if(std::isfinite(c.surface_pressure_pa)&&c.surface_pressure_pa!=0){
                    const ImVec2 a{p.x,p.y-plot.height*.4f},b{p.x,p.y+6};
                    if(c.surface_pressure_pa>0)arrow(d,a,b,fault,Appearance::px(7),Appearance::px(2));
                    else arrow(d,b,a,fault,Appearance::px(7),Appearance::px(2));
                }
            }
            ImGui::TextDisabled(u8"竖直地表牵引 · 箭头表示峰值方向 · D 正向向下");
            return;
        }
        const auto components=tensor?source_radiation::normalized(*tensor):std::nullopt;
        if(!components){ImGui::TextDisabled(u8"等待解析当前炮点矩张量");return;}
        data_.update(*components);
        constexpr const char* buttons[]{u8"P 波极性###RadiationPolarity",u8"P 波振幅###RadiationP",u8"S 波振幅###RadiationS"};
        for(int i=0;i<3;++i){
            if(i)ImGui::SameLine();
            const bool active=int(mode_)==i;
            if(active)ImGui::PushStyleColor(ImGuiCol_Button,ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            if(ImGui::Button(buttons[i]))mode_=Mode(i);
            if(active)ImGui::PopStyleColor();
        }
        if(ImGui::GetItemRectMax().x+ImGui::CalcTextSize(u8"重置视角").x+Appearance::px(24)<=
           ImGui::GetWindowPos().x+ImGui::GetWindowContentRegionMax().x)ImGui::SameLine();
        if(ImGui::Button(u8"重置视角###RadiationReset")){camera_=initial_camera();zoom_=1;}
        if(ImGui::IsItemHovered())ImGui::SetTooltip(u8"拖动任一三维图同步旋转 · 滚轮缩放 · 二维图固定北向");
        if(ImGui::BeginTable("RadiationViews",3,ImGuiTableFlags_SizingStretchSame|ImGuiTableFlags_BordersInnerV)){
            ImGui::TableNextColumn();heading(u8"(a) 完整震源球","Focal sphere");
            const auto focal=canvas("##Focal",height,true);
            ImGui::TableNextColumn();heading(u8"(b) 三维下半球","Lower hemisphere");
            const auto lower=canvas("##Lower",height,true);
            ImGui::TableNextColumn();
            if(mode_==Mode::Polarity)heading(u8"(c) 二维沙滩球","Beach ball");
            else if(mode_==Mode::P)heading(u8"(c) P 波振幅投影","P radiation");
            else heading(u8"(c) S 波振幅投影","S radiation");
            const auto disk=canvas("##Disk",height,false);
            ImGui::EndTable();
            // Read both orbit controls before drawing either three-dimensional view.
            draw_focal(focal,c);
            draw_lower(lower);
            draw_disk(disk);
        }
        legend(c);
    }

    void direction_summary(const workbench::Config& c,const std::optional<SymmetricMomentTensor>& tensor)const{
        using namespace workbench;
        using namespace source_radiation;
        ImGui::SeparatorText(u8"机制与方向");
        if(c.source_kind==1){ImGui::TextUnformatted(u8"竖直地表牵引");return;}
        constexpr const char* names[]{u8"各向同性爆炸源 (ISO)",u8"双力偶剪切源 (DC)",u8"纯张拉源",
            u8"剪切—张拉混合源",u8"自定义六分量"};
        if(c.mechanism>=Explosion&&c.mechanism<=FullMomentTensor)ImGui::TextUnformatted(names[c.mechanism]);
        if(!configured_plane(c))return;
        const bool slip=configured_dc(c)||(c.mechanism==Mixed&&c.tensile_angle_deg<90);
        const bool opening=!configured_dc(c);
        auto angles=u8"走向 "+display_number(c.strike)+u8"° · 倾角 "+display_number(c.source_dip)+u8"°";
        if(slip)angles+=u8" · 滑动角 "+display_number(c.rake)+u8"°";
        if(opening)angles+=u8" · 张拉角 "+display_number(c.mechanism==Tensile?90:c.tensile_angle_deg)+u8"°";
        ImGui::TextWrapped("%s",angles.c_str());
        if(!tensor)return;
        const auto frame=fault_frame(c.strike,c.source_dip);
        char vectors[192];
        if(slip){
            const auto n=slip_direction(frame,c.rake);
            std::snprintf(vectors,sizeof(vectors),u8" · 滑动 (%+.3f, %+.3f, %+.3f)",n[0],n[1],n[2]);
        }else vectors[0]=0;
        ImGui::TextWrapped(u8"END 法向 (%+.3f, %+.3f, %+.3f)%s",frame.opening[0],frame.opening[1],frame.opening[2],vectors);
        if(opening)ImGui::TextWrapped(u8"张开方向：两侧分别沿 ± 法向");
    }

    static void draw_hudson(const SymmetricMomentTensor& tensor){
        const auto components=source_radiation::normalized(tensor);
        if(!components)return;
        const auto p=source_radiation::hudson(*components);
        // Preserve the mixed-mechanism plot without using space in the triptych.
        if(!ImGui::TreeNode(u8"Hudson 图"))return;
        const float width=ImGui::GetContentRegionAvail().x,height=Appearance::px(110);
        const auto pos=ImGui::GetCursorScreenPos();
        const ImVec2 center{pos.x+width*.5f,pos.y+height*.5f};
        const float scale=std::min(width*.25f,height*.31f);
        const auto map=[&](double u,double v){return ImVec2{center.x+float(u)*scale,center.y-float(v)*scale};};
        const ImVec2 border[]{map(0,1),map(4./3,1./3),map(0,-1),map(-4./3,-1./3)};
        ImGui::Dummy({width,height});
        auto& draw=*ImGui::GetWindowDrawList();
        draw.AddConvexPolyFilled(border,4,neutral);
        draw.AddPolyline(border,4,text,ImDrawFlags_Closed,Appearance::px(1));
        draw.AddLine(map(-1,0),map(1,0),grid);
        draw.AddLine(map(0,-1),map(0,1),grid);
        const float pad=ImGui::GetTextLineHeight()*.5f;
        centered(draw,{center.x,map(0,1).y-pad},"ISO+");
        centered(draw,{center.x,map(0,-1).y+pad},"ISO-");
        centered(draw,{center.x,map(0,0).y+pad},"DC");
        centered(draw,{map(-1,0).x-pad,map(-1,0).y+pad},"CLVD+");
        centered(draw,{map(1,0).x+pad,map(1,0).y-pad},"CLVD-");
        draw.AddCircleFilled(map(p.u,p.v),Appearance::px(3.5f),fault);
        ImGui::TextDisabled("u = %+.3f   v = %+.3f",p.u,p.v);
        ImGui::TreePop();
    }
};

} // namespace wave3d::ui
