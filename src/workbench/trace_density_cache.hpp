#pragma once
#include "trace_preview.hpp"

namespace workbench {
// Owns only bounded row-major display pixels. No borrowed sample pointers.
class TraceDensityCache {
    std::vector<std::uint64_t> key_;
    std::size_t samples_=0;
    std::size_t builds_=0,appends_=0;
public:
    std::vector<float> pixels;
    double peak=0,raw_peak=0;
    void clear(){key_.clear();std::vector<float>().swap(pixels);samples_=0;peak=raw_peak=0;}
    std::size_t builds()const{return builds_;}
    std::size_t appends()const{return appends_;}
    bool update(const Record& record,std::uint64_t generation,const TraceSelection& selected,int component,
                const TracePreviewSettings& settings,std::size_t begin,std::size_t finish,int rows,bool normalize,TracePreviewCache& cache){
        const auto bits=[](double x){std::uint64_t b;std::memcpy(&b,&x,8);return b;};
        const auto& a=settings.agc;const auto cols=finish-begin;
        std::vector<std::uint64_t> key{std::uint64_t(reinterpret_cast<std::uintptr_t>(&record)),generation,record.positions.size(),
            record.storage_stride?record.storage_stride:record.samples,std::uint64_t(component),selected.key,begin,finish,
            settings.first_sample,settings.max_points,bits(record.dt),bits(record_first_time(record)),std::uint64_t(normalize),
            std::uint64_t(a.enabled),bits(a.window_ms),bits(a.strength),bits(a.max_boost),bits(a.noise_floor_percent)};
        const bool same=key==key_;
        if(same&&samples_==record.samples&&pixels.size()==cols*std::size_t(rows))return false;
        const bool append=same&&!normalize&&!a.enabled&&settings.first_sample==0&&record.samples<=settings.max_points&&
            std::size_t(rows)==record.samples&&samples_<record.samples&&pixels.size()==cols*samples_;
        const auto first_row=append?samples_:0;
        key_.clear(); // Never publish a partially built matrix after an exception.
        const auto cells=cols*std::size_t(rows);
        if(pixels.capacity()<cells)pixels.reserve(cells);
        pixels.resize(cells);peak=raw_peak=0;
        for(std::size_t i=begin;i<finish;++i){const auto value=cache.get(record,generation,selected.indices[i],component,settings,selected.key);
            peak=std::max(peak,value->peak);raw_peak=std::max(raw_peak,value->raw_peak);}
        const double first=record_first_time(record)+settings.first_sample*record.dt;
        const double low=first-.5*record.dt,span=(record.samples-settings.first_sample)*record.dt;
        for(std::size_t col=0;col<cols;++col){const auto value=cache.get(record,generation,selected.indices[begin+col],component,settings,selected.key);
            const double first_time=low+span*double(first_row)/rows;
            std::size_t cursor=std::size_t(std::lower_bound(value->times.begin(),value->times.end(),first_time)-value->times.begin());
            for(std::size_t row=first_row;row<std::size_t(rows);++row){
                const double start=low+span*double(row)/rows,end=low+span*double(row+1)/rows;
                while(cursor<value->times.size()&&value->times[cursor]<start)++cursor;
                double sample=0;bool found=false;
                while(cursor<value->times.size()&&value->times[cursor]<end){
                    if(!found||std::abs(value->values[cursor])>std::abs(sample))sample=value->values[cursor];found=true;++cursor;}
                // Sparse extrema retain their actual times; empty display bins
                // interpolate those times, never renumber the reduced samples.
                const double middle=(start+end)*.5;
                if(!found&&middle>=value->times.front()&&middle<=value->times.back()){
                    if(cursor==0)sample=value->values.front();else if(cursor>=value->times.size())sample=value->values.back();else{
                        const double f=(middle-value->times[cursor-1])/(value->times[cursor]-value->times[cursor-1]);
                        sample=value->values[cursor-1]+f*(value->values[cursor]-value->values[cursor-1]);}}
                pixels[row*cols+col]=normalize?(value->peak>0?float(sample/value->peak):0):float(sample);
            }
        }
        key_=std::move(key);samples_=record.samples;++builds_;if(append)++appends_;return true;
    }
};
}
