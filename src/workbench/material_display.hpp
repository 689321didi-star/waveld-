#pragma once
#include "WavePalettes.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace workbench {
inline constexpr const char* material_palette_names=
    "Dark Titanium\0Geological Map\0Grayscale Velocity\0WaveStyle Synced\0Scientific White\0";

struct MaterialDisplayOptions {
    int component=0, palette=4, wave_palette=1;
    float brightness=1;
    bool automatic_range=true;
    float min=0, max=5000;
};

inline void validate_material_options(const MaterialDisplayOptions& options) {
    if(options.component<0||options.component>2)
        throw std::invalid_argument("Material component must be Vp, Vs or density");
    if(options.palette<0||options.palette>4||options.wave_palette<0||options.wave_palette>13)
        throw std::invalid_argument("Material palette is outside the supported range");
    if(!std::isfinite(options.brightness)||options.brightness<0||options.brightness>1)
        throw std::invalid_argument("Material brightness must be finite and between 0 and 1");
    if(!options.automatic_range&&(!std::isfinite(options.min)||!std::isfinite(options.max)||options.max<=options.min))
        throw std::invalid_argument("Material range must be finite, with maximum above minimum");
}

// Match V2's physical-unit transfer, including a neutral color for uniform material.
// This function changes display values only; it never changes model properties.
inline float material_normalized(float value,float minimum,float maximum) {
    if(!std::isfinite(value)||!std::isfinite(minimum)||!std::isfinite(maximum)||maximum<minimum)
        throw std::invalid_argument("Material values and range must be finite and ordered");
    const double span=double(maximum)-minimum;
    const double tolerance=std::max(1e-6,std::abs(double(maximum))*1e-6);
    return span>tolerance?float(std::clamp((double(value)-minimum)/span,0.0,1.0)):.5f;
}

// These five material styles follow the read-only V2 transfer shader.
// Returning RGB floats lets textures and legends use the same mapping.
inline std::array<float,3> material_color(float normalized,int palette,int wave_palette=1,float brightness=1) {
    if(!std::isfinite(normalized)||!std::isfinite(brightness)||brightness<0||brightness>1||
       palette<0||palette>4||wave_palette<0||wave_palette>13)
        throw std::invalid_argument("Invalid material color parameters");
    const float q=std::clamp(normalized,0.f,1.f);
    const auto mix=[](std::array<float,3> a,std::array<float,3> b,float t) {
        for(int channel=0;channel<3;++channel)a[channel]+=(b[channel]-a[channel])*t;
        return a;
    };
    std::array<float,3> color{};
    switch(palette) {
    case 0:color=mix({.09f,.13f,.17f},{.43f,.53f,.6f},q);break;
    case 1:color=q<.5f?mix({.13f,.28f,.33f},{.48f,.65f,.46f},q*2):
                            mix({.48f,.65f,.46f},{.78f,.52f,.31f},(q-.5f)*2);break;
    case 2:color.fill(.12f+(.85f-.12f)*q);break;
    case 3:{const auto& stops=Seismic::wavePalette(wave_palette);const float t=q*4;
        const int index=std::min(int(t),3);color=mix(stops[index],stops[index+1],t-index);break;}
    default:color=mix({.97f,.96f,.93f},{.79f,.84f,.85f},q);break;
    }
    for(auto& channel:color)channel*=brightness;
    return color;
}
}
