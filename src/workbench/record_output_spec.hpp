#pragma once
#include <cstddef>
#include <string>
namespace workbench {
struct RecordOutputSpec {
    static constexpr int max_interval_us=32767;
    bool separate_components=false,per_shot=true;
    std::string directory;
    int interval_us=0; // Zero keeps one record sample per solver step.
    bool valid_interval()const{return interval_us>=0&&interval_us<=max_interval_us;}
    bool operator==(const RecordOutputSpec& b)const{return separate_components==b.separate_components&&per_shot==b.per_shot&&directory==b.directory&&interval_us==b.interval_us;}
    bool operator!=(const RecordOutputSpec& b)const{return !(*this==b);}
    std::size_t file_count(std::size_t shots,unsigned mask=7)const{
        const auto components=std::size_t(bool(mask&1))+bool(mask&2)+bool(mask&4);
        return shots&&components?(per_shot?shots:1)*(separate_components?components:1):0;
    }
};
}
