#pragma once

#include <charconv>
#include <cmath>
#include <string>
#include <string_view>

namespace wave3d::ui {

inline std::string display_number(double value, int significant_digits=6){
    if(!std::isfinite(value))return u8"—";
    if(value==0)return "0";

    char buffer[64];
    const auto result=std::to_chars(buffer,buffer+sizeof(buffer),value,
        std::chars_format::general,significant_digits);
    if(result.ec!=std::errc{})return u8"—";
    std::string number(buffer,result.ptr);
    const auto exponent_at=number.find('e');
    if(exponent_at==std::string::npos)return number;

    int exponent=0;
    const auto* exponent_begin=number.data()+exponent_at+1;
    if(*exponent_begin=='+')++exponent_begin;
    std::from_chars(exponent_begin,number.data()+number.size(),exponent);
    auto mantissa=number.substr(0,exponent_at);
    // Write common fractional values as decimals even when %g would use an exponent.
    if(exponent>=-6&&exponent<0){
        const bool negative=mantissa.front()=='-';
        if(negative)mantissa.erase(0,1);
        if(const auto point=mantissa.find('.');point!=std::string::npos)mantissa.erase(point,1);
        return std::string(negative?"-0.":"0.")+std::string(-exponent-1,'0')+mantissa;
    }
    return mantissa+u8" × 10^"+std::to_string(exponent);
}

inline std::string display_quantity(double value,std::string_view unit,int significant_digits=6){
    if(!std::isfinite(value)||unit.empty())return display_number(value,significant_digits);
    if(unit=="Pa"||unit=="m/s"||unit==u8"N·m"){
        struct Prefix {double scale;const char* symbol;};
        constexpr Prefix prefixes[]{
            {1e12,"T"},{1e9,"G"},{1e6,"M"},{1e3,"k"},{1,""},
            {1e-3,"m"},{1e-6,u8"µ"},{1e-9,"n"},{1e-12,"p"}
        };
        const double magnitude=std::abs(value);
        if(magnitude>=prefixes[8].scale&&magnitude<1e15){
            for(const auto& prefix:prefixes){
                if(magnitude>=prefix.scale)
                    return display_number(value/prefix.scale,significant_digits)+" "+prefix.symbol+std::string(unit);
            }
        }
    }
    return display_number(value,significant_digits)+" "+std::string(unit);
}

} // namespace wave3d::ui
