#pragma once
#include "model.hpp"
#include <algorithm>
#include <cstdint>
#include <string>

namespace workbench {
struct ShotPointDraft {
    std::uint64_t id=0;
    std::array<double,3> position{};
    bool enabled=true;
};

// Pending acquisition editor data, NOT an executable Controller sequence.
// Config retains the common physical source parameters and single-shot position.
// The existing controller can execute a regular X/Y grid, not this arbitrary list.
struct SourceSequenceDraft {
    static constexpr int maximum_shots=100; // Existing shot_count() budget.
    bool initialized=false,multiple=false,editing=false;
    std::vector<ShotPointDraft> points,working;
    std::uint64_t next_id=1,selected=0;

    void adopt(const Config& c){
        if(initialized)return;
        initialized=true;multiple=c.shots>1||c.shot_rows>1;
        if(!multiple)return;
        try{const auto n=shot_count(c);for(std::size_t i=0;i<n;++i)
            points.push_back({next_id++,{c.source[0]+int(i%c.shots)*c.shot_dx,c.source[1]+int(i/c.shots)*c.shot_dy,c.source[2]},true});
        }catch(const std::exception&){} // Invalid legacy geometry is not fabricated.
    }
    static std::size_t enabled_count(const std::vector<ShotPointDraft>& list){
        return std::count_if(list.begin(),list.end(),[](const auto& p){return p.enabled;});
    }
    void begin(){working=points;selected=0;editing=true;}
    void cancel(){working.clear();selected=0;editing=false;}
    void commit(){points=working;cancel();}
    std::size_t selection()const{
        const auto i=std::find_if(working.begin(),working.end(),[&](const auto& p){return p.id==selected;});
        return std::size_t(i-working.begin());
    }
    bool add(const std::array<double,3>& p){
        if(working.size()>=maximum_shots)return false;
        working.push_back({next_id++,p,true});selected=working.back().id;return true;
    }
    bool erase(){const auto i=selection();if(i>=working.size())return false;working.erase(working.begin()+i);selected=0;return true;}
    bool move(int direction){
        const auto i=selection();const auto next=std::ptrdiff_t(i)+direction;
        if(i>=working.size()||next<0||next>=std::ptrdiff_t(working.size()))return false;
        std::swap(working[i],working[std::size_t(next)]);return true;
    }
    bool generate(const std::array<double,3>& start,const std::array<double,3>& end,int count){
        if(count<1||count>maximum_shots)return false;
        for(int a=0;a<3;++a)if(!std::isfinite(start[a])||!std::isfinite(end[a]))return false;
        std::vector<ShotPointDraft> result;result.reserve(count);
        for(int i=0;i<count;++i){const double t=count==1?0:double(i)/(count-1);ShotPointDraft p;p.id=next_id++;
            for(int a=0;a<3;++a)p.position[a]=i==0?start[a]:i==count-1?end[a]:(1-t)*start[a]+t*end[a];
            result.push_back(p);}
        working=std::move(result);selected=0;return true;
    }
};
} // namespace workbench
