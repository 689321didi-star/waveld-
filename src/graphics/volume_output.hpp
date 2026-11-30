#pragma once
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace wave3d::graphics {
struct VolumeOutputSize {int width=0,height=0;};
// Resolution follows framebuffer density; perspective aspect follows the
// logical image rectangle separately, so non-uniform density cannot stretch it.
inline VolumeOutputSize volume_output_size(double width,double height,double scale_x,double scale_y){
    if(!std::isfinite(width)||!std::isfinite(height)||!std::isfinite(scale_x)||!std::isfinite(scale_y)||
       width<=0||height<=0||scale_x<=0||scale_y<=0)
        throw std::invalid_argument("Volume viewport and framebuffer scale must be finite and positive");
    const double pixels_x=width*scale_x,pixels_y=height*scale_y;
    if(!std::isfinite(pixels_x)||!std::isfinite(pixels_y))throw std::overflow_error("Volume output size overflow");
    const auto bounded=[](double value){return std::clamp(int(std::floor(value)),2,1536);};
    if(std::max(pixels_x,pixels_y)>1536.0){
        // Set the limiting axis exactly: floor(w*(1536/w)) can otherwise
        // incorrectly lose a pixel to floating-point cancellation.
        if(pixels_x>=pixels_y)return {1536,bounded(1536.0*(pixels_y/pixels_x))};
        return {bounded(1536.0*(pixels_x/pixels_y)),1536};
    }
    return {bounded(pixels_x),bounded(pixels_y)};
}
}
