#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>

// SEG-Y rev1, SEG Technical Standards Committee, tables 2 and 3.
// https://seg.org/wp-content/uploads/2025/11/seg_y_rev1.pdf
namespace workbench::segy {
inline std::uint16_t u16(const unsigned char* p){return std::uint16_t(p[0])*256+p[1];}
inline std::uint32_t u32(const unsigned char* p){return(std::uint32_t(p[0])<<24)|(std::uint32_t(p[1])<<16)|(std::uint32_t(p[2])<<8)|p[3];}
inline int i16(const unsigned char* p){const auto n=u16(p);return n<32768?int(n):int(n)-65536;}
inline std::int32_t i32(const unsigned char* p){const auto n=u32(p);std::int32_t value;std::memcpy(&value,&n,4);return value;}
inline double scalar(int n){return n<0?1.0/-double(n):n>0?double(n):1.0;}
inline int sample_bytes(int format){
    switch(format){case 1:case 2:case 5:return 4;case 3:return 2;case 8:return 1;
    default:throw std::invalid_argument("Unsupported SEG-Y sample format; use IBM/IEEE float or int32/int16/int8");}
}
inline float decode(const unsigned char* p,int format){
    if(format==5){const auto bits=u32(p);float value;std::memcpy(&value,&bits,4);
        if(!std::isfinite(value))throw std::invalid_argument("SEG-Y contains a non-finite IEEE sample");return value;}
    double value=0;
    switch(format){
    case 1:{const auto bits=u32(p);value=std::ldexp(double(bits&0xffffffu)/16777216.0,4*(int((bits>>24)&127)-64));if(bits>>31)value=-value;break;}
    case 2:value=i32(p);break;
    case 3:value=i16(p);break;
    case 8:value=p[0]<128?int(p[0]):int(p[0])-256;break;
    default:throw std::invalid_argument("Unsupported SEG-Y sample format");
    }
    if(!std::isfinite(value)||std::abs(value)>std::numeric_limits<float>::max())
        throw std::overflow_error("SEG-Y sample exceeds float32 storage range");
    return float(value);
}
inline int component(int identification){return identification==14?0:identification==13?1:identification==12?2:-1;}
inline int identification(int component){return component==0?14:component==1?13:component==2?12:0;}
inline bool known_unit(int code){return code>=1&&code<=9;}
inline const char* unit_name(int code){
    static constexpr const char* names[]{"Unknown","Pa","V","mV","A","m","m/s","m/s^2","N","W"};
    return known_unit(code)?names[code]:names[0];
}
}
