#pragma once
#include "imgui_internal.h"
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <vector>

namespace workbench {
// ImGui normally keeps the noncentral dock at an absolute size and gives the
// central dock the remainder. Preserve this workspace's split ratios instead,
// including user-dragged splitters, without rebuilding windows or dock nodes.
class ProportionalDock {
    struct Split {ImGuiID first=0,second=0;int axis=-1;float ratio=.5f,first_size=0,second_size=0;};
    std::unordered_map<ImGuiID,Split> splits_;
    std::unordered_map<ImGuiID,float> minimum_widths_;
    struct Highlight {ImRect rect;ImU32 color;};
    std::vector<Highlight> highlights_;
    ImVec2 extent_{};bool initialized_=false,resized_=false;
    float minimum(const ImGuiDockNode* node,int axis)const{
        if(!node->IsSplitNode()){
            const auto found=minimum_widths_.find(node->ID);
            return axis==0&&found!=minimum_widths_.end()?std::max(ImGui::GetStyle().WindowMinSize.x,found->second):ImGui::GetStyle().WindowMinSize[axis];
        }
        const float a=minimum(node->ChildNodes[0],axis),b=minimum(node->ChildNodes[1],axis);
        return node->SplitAxis==axis?a+b+ImGui::GetStyle().DockingSeparatorSize:std::max(a,b);
    }
    bool undersized(const ImGuiDockNode* node)const{
        if(!node->IsSplitNode())return node->Size.x+.5f<minimum(node,0);
        return undersized(node->ChildNodes[0])||undersized(node->ChildNodes[1]);
    }
    // Project SizeRef before DockSpace. This mirrors the native central-node
    // remainder rule; it does not rebuild nodes or replace saved split ratios.
    void project(ImGuiDockNode* node,ImVec2 pos,ImVec2 size){
        node->Pos=pos;node->Size=node->SizeRef=size;node->WantLockSizeOnce=false;
        if(!node->IsSplitNode())return;
        auto* a=node->ChildNodes[0];auto* b=node->ChildNodes[1];const int axis=node->SplitAxis;
        const float space=size[axis]-ImGui::GetStyle().DockingSeparatorSize;
        const float ref=a->SizeRef[axis]+b->SizeRef[axis];
        float first=a->HasCentralNodeChild?space-b->SizeRef[axis]:b->HasCentralNodeChild?a->SizeRef[axis]:space*(ref>0?a->SizeRef[axis]/ref:.5f);
        first=std::clamp(std::floor(first+.5f),minimum(a,axis),space-minimum(b,axis));
        ImVec2 sa=size,sb=size,pb=pos;sa[axis]=first;sb[axis]=space-first;pb[axis]+=first+ImGui::GetStyle().DockingSeparatorSize;
        project(a,pos,sa);project(b,pb,sb);
    }
    void drag_horizontal(ImGuiDockNode* node){
        if(!node->IsSplitNode())return;
        auto* a=node->ChildNodes[0];auto* b=node->ChildNodes[1];
        if(node->SplitAxis==ImGuiAxis_X&&a->IsVisible&&b->IsVisible){
            const ImRect bb({a->Pos.x+a->Size.x,a->Pos.y},{b->Pos.x,b->Pos.y+b->Size.y});
            float first=a->Size.x,second=b->Size.x;
            ImGui::PushID(node->ID);
            const auto id=ImGui::GetID("##ConstrainedSplitter");
            const bool held=ImGui::SplitterBehavior(bb,id,ImGuiAxis_X,&first,&second,minimum(a,0),minimum(b,0),GImGui->WindowsBorderHoverPadding,.04f);
            const bool hovered=GImGui->HoveredId==id&&GImGui->HoveredIdTimer>=.04f;
            ImGui::PopID();
            if(first!=a->Size.x||second!=b->Size.x){
                a->SizeRef.x=first;b->SizeRef.x=second;
                project(node,node->Pos,node->Size);ImGui::MarkIniSettingsDirty();
            }
            if(held||hovered)highlights_.push_back({{{a->Pos.x+a->Size.x,a->Pos.y},{b->Pos.x,b->Pos.y+b->Size.y}},ImGui::GetColorU32(held?ImGuiCol_ResizeGripActive:ImGuiCol_ResizeGripHovered)});
        }
        drag_horizontal(a);drag_horizontal(b);
    }
    void adopt(ImGuiDockNode* node){
        if(!node->IsSplitNode())return;
        const auto* a=node->ChildNodes[0];const auto* b=node->ChildNodes[1];const int axis=node->SplitAxis;
        const float sum=a->SizeRef[axis]+b->SizeRef[axis];
        splits_[node->ID]={a->ID,b->ID,axis,sum>0?a->SizeRef[axis]/sum:.5f,a->Size[axis],b->Size[axis]};
        adopt(node->ChildNodes[0]);adopt(node->ChildNodes[1]);
    }
    void scale(ImGuiDockNode* node,ImVec2 size){
        if(!node->IsSplitNode())return;
        auto* a=node->ChildNodes[0];auto* b=node->ChildNodes[1];const int axis=node->SplitAxis;
        const auto found=splits_.find(node->ID);const bool known=found!=splits_.end()&&found->second.first==a->ID&&found->second.second==b->ID&&found->second.axis==axis;
        const float sum=a->Size[axis]+b->Size[axis];
        const float ratio=known?found->second.ratio:sum>0?a->Size[axis]/sum:.5f;
        const float available=std::max(0.f,size[axis]-ImGui::GetStyle().DockingSeparatorSize);
        const float min_a=minimum_widths_.empty()?std::min(available*.5f,ImGui::GetStyle().WindowMinSize[axis]):minimum(a,axis);
        const float min_b=minimum_widths_.empty()?min_a:minimum(b,axis);
        ImVec2 first=size,second=size;first[axis]=std::clamp(std::floor(available*ratio+.5f),min_a,available-min_b);second[axis]=available-first[axis];
        // Update references before DockSpace lays out the tree. The central
        // remainder now equals the proportionally sized second child.
        a->SizeRef=first;b->SizeRef=second;a->WantLockSizeOnce=b->WantLockSizeOnce=false;
        scale(a,first);scale(b,second);
    }
    void remember(ImGuiDockNode* node){
        if(!node->IsSplitNode())return;
        const auto* a=node->ChildNodes[0];const auto* b=node->ChildNodes[1];const int axis=node->SplitAxis;
        auto& saved=splits_[node->ID];const bool topology=saved.first!=a->ID||saved.second!=b->ID||saved.axis!=axis;
        const bool dragged=!resized_&&(std::abs(saved.first_size-a->Size[axis])>.5f||std::abs(saved.second_size-b->Size[axis])>.5f);
        if((topology||dragged)&&a->IsVisible&&b->IsVisible&&a->Size[axis]+b->Size[axis]>0)
            saved.ratio=a->Size[axis]/(a->Size[axis]+b->Size[axis]);
        saved.first=a->ID;saved.second=b->ID;saved.axis=axis;saved.first_size=a->Size[axis];saved.second_size=b->Size[axis];
        remember(node->ChildNodes[0]);remember(node->ChildNodes[1]);
    }
public:
    void reset(){splits_.clear();extent_={};initialized_=resized_=false;}
    void minimum_width(ImGuiID leaf,float width){minimum_widths_.clear();minimum_widths_[leaf]=width;}
    void additional_minimum_width(ImGuiID leaf,float width){minimum_widths_[leaf]=width;}
    float minimum_width(const ImGuiDockNode* root)const{return minimum(root,0);}
    void prepare(ImGuiDockNode* root,ImVec2 size){
        // Adopt saved geometry before the first DockSpace resizes it. Without
        // this, a restart at another window size keeps absolute sidebar widths
        // and loses the user's saved proportions on that first frame.
        if(!initialized_){adopt(root);extent_=root->Size;initialized_=true;}
        resized_=initialized_&&(std::abs(extent_.x-size.x)>.5f||std::abs(extent_.y-size.y)>.5f);
        if(resized_||(!minimum_widths_.empty()&&undersized(root)))scale(root,size);
    }
    void dock_space(ImGuiDockNode* root,ImVec2 size){
        if(minimum_widths_.empty()){ImGui::DockSpace(root->ID,size);return;}
        // ImGui 1.92.6 docking only supports a uniform WindowMinSize. Reuse its
        // SplitterBehavior for X, with subtree minima; leave native Y splitters
        // and the complete docking/tab/window machinery unchanged.
        highlights_.clear();project(root,ImGui::GetCursorScreenPos(),size);
        ImGui::PushStyleColor(ImGuiCol_Separator,ImGui::GetStyleColorVec4(ImGuiCol_Border));
        ImGui::PushStyleColor(ImGuiCol_SeparatorActive,ImGui::GetStyleColorVec4(ImGuiCol_ResizeGripActive));
        ImGui::PushStyleColor(ImGuiCol_SeparatorHovered,ImGui::GetStyleColorVec4(ImGuiCol_ResizeGripHovered));
        drag_horizontal(root);ImGui::PopStyleColor(3);
        ImGui::DockSpace(root->ID,size,ImGuiDockNodeFlags_NoResizeX);
        // Native base bars are drawn by DockSpace. Apply only its own hover /
        // active colors above that base (the input item lives in the parent).
        if(root->HostWindow)for(const auto& h:highlights_)root->HostWindow->DrawList->AddRectFilled(h.rect.Min,h.rect.Max,h.color);
    }
    void capture(ImGuiDockNode* root){remember(root);extent_=root->Size;initialized_=true;}
};
}
