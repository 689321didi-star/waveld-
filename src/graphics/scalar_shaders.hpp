#pragma once
#include <string>

namespace wave3d::graphics::shaders {
inline constexpr const char* fullscreen_vertex=R"GLSL(#version 330 core
void main(){
    vec2 corner=vec2((gl_VertexID<<1)&2,gl_VertexID&2);
    gl_Position=vec4(corner*2.0-1.0,0.0,1.0);
}
)GLSL";

// Shared transfer code is injected after each #version directive below. The
// solver's physical samples and clocks never pass through these display maps.
inline constexpr const char* transfer_source=R"GLSL(
uniform int uComponent,uComposition,uMaterialPalette,uMaterialEnabled,uUnipolarMagnitude,uDensityTransfer;
uniform vec3 uPalette[5];
uniform vec2 uMaterialRange;
uniform float uMaterialBrightness,uGamma,uGain,uScale,uOpacity,uThreshold;
uniform float uVolumeGain,uVolumeOpacity,uVolumeThreshold,uModelOpacity;
uniform float uYaw,uPitch,uZoom;
uniform vec2 uPan,uResolution;
uniform int uRaySamples;
uniform vec3 uExtent;
vec3 palette(float value){
    float normalized=(uComponent==3&&uUnipolarMagnitude!=0)?value:value*.5+.5;
    float t=clamp(normalized,0.0,1.0)*4.0;int k=min(int(t),3);
    return mix(uPalette[k],uPalette[k+1],t-float(k));
}
vec3 material_color(float value){
    float span=uMaterialRange.y-uMaterialRange.x;
    float tolerance=max(1e-6,abs(uMaterialRange.y)*1e-6);
    float q=span>tolerance?clamp((value-uMaterialRange.x)/span,0.0,1.0):.5;
    vec3 low,high;float t=q;
    if(uMaterialPalette==0){low=vec3(.09,.13,.17);high=vec3(.43,.53,.60);}
    else if(uMaterialPalette==1){
        if(q<.5){low=vec3(.13,.28,.33);high=vec3(.48,.65,.46);t=q*2.0;}
        else{low=vec3(.48,.65,.46);high=vec3(.78,.52,.31);t=(q-.5)*2.0;}
    }else if(uMaterialPalette==2){low=vec3(.12);high=vec3(.85);}
    else if(uMaterialPalette==3){float p=q*4.0;int k=min(int(p),3);low=uPalette[k];high=uPalette[k+1];t=p-float(k);}
    else{low=vec3(.97,.96,.93);high=vec3(.79,.84,.85);}
    return mix(low,high,t)*uMaterialBrightness;
}
bool finite_value(float value){return !isnan(value)&&!isinf(value);}
vec3 rotate_ray(vec3 value){
    float cp=cos(uPitch),sp=sin(uPitch),cy=cos(uYaw),sy=sin(uYaw);
    float yy=cp*value.y-sp*value.z,zz=sp*value.y+cp*value.z;
    return vec3(cy*value.x+sy*zz,yy,-sy*value.x+cy*zz);
}
)GLSL";

inline const std::string slice_source=
    std::string("#version 330 core\n")+transfer_source+R"GLSL(
uniform sampler2D uScalar2D;
out vec4 output_color;
void main(){
    ivec2 pixel=ivec2(gl_FragCoord.xy);
    vec2 sample_value=texelFetch(uScalar2D,pixel,0).rg;
    bool model=uMaterialEnabled!=0&&uComposition!=1;
    if(uComposition==2){output_color=model&&finite_value(sample_value.g)?vec4(material_color(sample_value.g),1):vec4(0);return;}
    if(!finite_value(sample_value.r)||!finite_value(uScale)){output_color=vec4(0);return;}
    float value=sample_value.r/max(uScale,1e-10)*uGain;
    float alpha=abs(value)<uThreshold?0.0:min(1.0,pow(abs(value),uGamma)*1.8)*uOpacity;
    alpha=clamp(alpha,0.0,1.0);
    vec3 wave=palette(value);
    if(model){
        if(!finite_value(sample_value.g)){output_color=vec4(0);return;}
        output_color=vec4(mix(material_color(sample_value.g),wave,alpha),1);
    }else output_color=vec4(wave,alpha);
}
)GLSL";

inline const char* slice_fragment=slice_source.c_str();

inline const std::string volume_source=
    std::string("#version 330 core\n")+transfer_source+R"GLSL(
uniform sampler3D uScalar3D;
uniform vec3 uScalarDims;
uniform int uPerspective;
uniform float uCameraDistance,uAspect,uVolumeSampling,uVolumeSharpness,uOpticalScale;
uniform int uShowBoundaries;
uniform float uBoundaryOpacity;
uniform vec3 uPhysicalLow,uPhysicalHigh;
out vec4 output_color;
vec2 volume_sample(vec3 q){
    vec3 node=clamp(q,0.0,1.0)*(uScalarDims-1.0);
    return texture(uScalar3D,(node+.5)/uScalarDims).rg;
}
void main(){
    output_color=vec4(0);
    bool only_model=uComposition==2;
    if(!only_model&&!finite_value(uScale))return;
    vec2 uv=(gl_FragCoord.xy-.5)/(uResolution-1.0);
    vec3 start=rotate_ray(vec3((uv-.5-uPan)*2.0/uZoom,-2));
    vec3 direction=rotate_ray(vec3(0,0,1));
    if(uPerspective!=0){
        uv=gl_FragCoord.xy/uResolution;
        vec3 forward=normalize(vec3(cos(uPitch)*sin(uYaw),sin(uPitch),cos(uPitch)*cos(uYaw)));
        vec3 right=normalize(cross(vec3(0,1,0),forward));
        vec3 up=cross(forward,right);
        vec2 screen=(uv-.5)*1.3;screen.x*=uAspect;
        start=uPan.x*right+uPan.y*up+uCameraDistance*forward;
        direction=normalize(-forward+screen.x*right+screen.y*up);
    }
    float near_t=-1e10,far_t=1e10;
    for(int axis=0;axis<3;++axis){
        if(abs(direction[axis])<1e-7){if(abs(start[axis])>uExtent[axis]*.5)return;}
        else{
            float a=(-uExtent[axis]*.5-start[axis])/direction[axis];
            float b=(uExtent[axis]*.5-start[axis])/direction[axis];
            near_t=max(near_t,min(a,b));far_t=min(far_t,max(a,b));
        }
    }
    if(uPerspective!=0)near_t=max(near_t,0.0);
    if(near_t>=far_t)return;
    int samples=clamp(uRaySamples,32,256);
    if(uPerspective!=0){
        vec3 path=abs(direction*(far_t-near_t)/uExtent);
        samples=int(clamp(ceil(length(path.xzy*uScalarDims)*uVolumeSampling),192.0,1024.0));
    }
    float delta=(far_t-near_t)/float(samples),alpha=0.0;
    float cutoff=uVolumeThreshold<0.0?uThreshold:uVolumeThreshold;
    vec3 color=vec3(0);
    for(int step=0;step<1024;++step){
        if(step>=samples||alpha>=.98)break;
        float t=near_t+(float(step)+.5)*delta;
        vec3 q=(start+t*direction)/uExtent+.5;
        vec3 texture_q=uPerspective!=0?vec3(q.x,q.z,1.0-q.y):q.xzy;
        bool boundary=uShowBoundaries!=0&&(any(lessThan(texture_q,uPhysicalLow))||any(greaterThan(texture_q,uPhysicalHigh)));
        vec2 field=volume_sample(texture_q);
        float value=0.0;
        if(!only_model){if(!finite_value(field.r))return;value=field.r/max(uScale,1e-10)*uGain*uVolumeGain;}
        if(uPerspective==0&&uMaterialEnabled==0&&uDensityTransfer==0){
            if(abs(value)<cutoff)continue;
            float a=min(.35,pow(abs(value),uGamma)*.08*uOpacity*uVolumeOpacity*(96.0/float(samples)))*(1.0-alpha);
            color+=a*palette(value);alpha+=a;
        }else{
            float magnitude=abs(value);
            float visible=clamp((magnitude-uThreshold)/max(1.0-uThreshold,1e-6),0.0,1.0);
            float wave_density;
            if(uPerspective!=0)
                wave_density=only_model||magnitude<=cutoff?0.0:pow(pow(visible,uGamma),uVolumeSharpness)*uVolumeOpacity*uOpacity*28.0*uOpticalScale;
            else wave_density=only_model||magnitude<=cutoff?0.0:pow(visible,uGamma)*uVolumeOpacity*uOpacity*28.0;
            float model_density=boundary?uBoundaryOpacity*1.8:(uMaterialEnabled==0||uComposition==1)?0.0:uModelOpacity*3.0;
            float density=wave_density+model_density;
            if(density<=0.0)continue;
            vec3 mixed=vec3(0);
            if(wave_density>0.0){
                float mapped=(uComponent==3&&uUnipolarMagnitude==0)?abs(value)*2.0-1.0:value;
                mixed=palette(mapped)*wave_density;
            }
            if(model_density>0.0){
                if(boundary)mixed+=vec3(.78,.53,.20)*model_density;
                else{if(!finite_value(field.g))return;mixed+=material_color(field.g)*model_density;}
            }
            float a=(1.0-exp(-density*delta))*(1.0-alpha);
            color+=a*mixed/density;alpha+=a;
        }
    }
    if(alpha>0.0)color/=alpha;
    output_color=vec4(color,alpha);
}
)GLSL";
inline const char* volume_fragment=volume_source.c_str();
}

namespace wave3d::graphics {
inline constexpr const char* scalar_vertex_shader=shaders::fullscreen_vertex;
inline const char* scalar_slice_shader=shaders::slice_fragment;
inline const char* scalar_volume_shader=shaders::volume_fragment;
}
