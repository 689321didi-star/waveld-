#pragma once

#include "source_radiation.hpp"
#include <cstdint>
#include <vector>

namespace wave3d::ui::source_radiation {

inline constexpr double node_tolerance=1e-12; // Relative to the largest tensor component.

inline Direction add(const Direction& a,const Direction& b){return {a[0]+b[0],a[1]+b[1],a[2]+b[2]};}
inline Direction scale(const Direction& a,double k){return {a[0]*k,a[1]*k,a[2]*k};}
inline double dot(const Direction& a,const Direction& b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
inline Direction cross(const Direction& a,const Direction& b){
    return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
}
inline double norm(const Direction& a){return std::sqrt(dot(a,a));}
inline Direction unit(const Direction& a){return scale(a,1/norm(a));}
inline Direction interpolate(const Direction& a,const Direction& b,double t){return add(scale(a,1-t),scale(b,t));}

inline Direction slip_direction(const FaultFrame& frame,double rake_deg){
    const double rake=rake_deg*pi/180;
    return add(scale(frame.strike,std::cos(rake)),scale(frame.down_dip,-std::sin(rake)));
}

inline Direction apply(const Components& m,const Direction& n){
    return {m[0]*n[0]+m[3]*n[1]+m[4]*n[2],m[3]*n[0]+m[1]*n[1]+m[5]*n[2],
            m[4]*n[0]+m[5]*n[1]+m[2]*n[2]};
}

struct Radiation {
    double p;
    Direction shear;
    double s;
};

inline Radiation radiation(const Components& m,const Direction& n){
    // Subtract a scalar multiple of I before taking the tangential projection.
    // It vanishes identically from S, including for an exactly isotropic source.
    const Components deviator{0,m[1]-m[0],m[2]-m[0],m[3],m[4],m[5]};
    const auto tangent=apply(deviator,n);
    const auto shear=add(tangent,scale(n,-dot(n,tangent)));
    return {p_amplitude(m,n),shear,norm(shear)};
}

inline std::array<double,2> equal_area(const Direction& lower){
    const double factor=1/std::sqrt(1+lower[2]);
    return {lower[0]*factor,lower[1]*factor};
}

struct PrincipalAxis {
    double moment;
    Direction direction;
};

inline std::array<PrincipalAxis,3> principal_axes(const Components& m){
    std::array<Direction,3> a{{{m[0],m[3],m[4]},{m[3],m[1],m[5]},{m[4],m[5],m[2]}}};
    std::array<Direction,3> axes{{{1,0,0},{0,1,0},{0,0,1}}};
    for(int iteration=0;iteration<32;++iteration){
        int p=0,q=1;
        for(int i=0;i<3;++i)for(int j=i+1;j<3;++j)
            if(std::abs(a[i][j])>std::abs(a[p][q])){p=i;q=j;}
        if(std::abs(a[p][q])<1e-15)break;
        const double angle=.5*std::atan2(2*a[p][q],a[q][q]-a[p][p]);
        const double c=std::cos(angle),s=std::sin(angle);
        const double pp=a[p][p],qq=a[q][q],pq=a[p][q];
        a[p][p]=c*c*pp+s*s*qq-2*s*c*pq;
        a[q][q]=s*s*pp+c*c*qq+2*s*c*pq;
        a[p][q]=a[q][p]=0;
        for(int k=0;k<3;++k)if(k!=p&&k!=q){
            const double kp=a[k][p],kq=a[k][q];
            a[k][p]=a[p][k]=c*kp-s*kq;
            a[k][q]=a[q][k]=s*kp+c*kq;
        }
        const auto axis=axes[p];
        axes[p]=add(scale(axis,c),scale(axes[q],-s));
        axes[q]=add(scale(axis,s),scale(axes[q],c));
    }
    std::array<PrincipalAxis,3> result{{{a[0][0],axes[0]},{a[1][1],axes[1]},{a[2][2],axes[2]}}};
    std::sort(result.begin(),result.end(),[](const auto& lhs,const auto& rhs){return lhs.moment>rhs.moment;});
    return result;
}

using Curve=std::vector<Direction>;
using Arc=std::array<Direction,2>;
struct Nodes {
    std::vector<Curve> curves;
    std::vector<Direction> points;
    std::vector<Arc> lower_arcs;
    std::vector<Direction> lower_points;
    bool all=false;
};

template<class Sample>
inline Curve closed_curve(Sample sample){
    constexpr int segments=144;
    Curve curve;
    curve.reserve(segments+1);
    for(int i=0;i<segments;++i)curve.push_back(sample(2*pi*i/segments));
    curve.push_back(curve.front());
    return curve;
}

inline Curve great_circle(const Direction& normal){
    const auto u=unit(cross(normal,std::abs(normal[2])>.8?Direction{1,0,0}:Direction{0,0,1}));
    const auto v=cross(unit(normal),u);
    return closed_curve([&](double angle){return add(scale(u,std::cos(angle)),scale(v,std::sin(angle)));});
}

inline std::vector<Direction> equator_p_nodes(const Components& m){
    // On D=0 the quadratic reduces to mean + a*cos(2t) + b*sin(2t).
    const double mean=(m[0]+m[1])*.5,a=(m[0]-m[1])*.5,b=m[3],radius=std::hypot(a,b);
    if(radius<=node_tolerance||std::abs(mean)>radius+node_tolerance)return {};
    const double phase=std::atan2(b,a),offset=std::acos(std::clamp(-mean/radius,-1.,1.));
    std::vector<Direction> roots;
    for(double sign:{-1.,1.}){
        const double t=.5*(phase+sign*offset);
        const Direction p{std::cos(t),std::sin(t),0};
        roots.push_back(p);roots.push_back(scale(p,-1));
    }
    return roots;
}

inline void extract_lower(Nodes& nodes,const std::vector<Direction>& rim_nodes={}){
    for(const auto& curve:nodes.curves)for(std::size_t i=1;i<curve.size();++i){
        auto a=curve[i-1],b=curve[i];
        if(std::abs(a[2])<node_tolerance)a[2]=0;
        if(std::abs(b[2])<node_tolerance)b[2]=0;
        if(a[2]<0&&b[2]<0)continue;
        if(a[2]<0||b[2]<0){
            auto rim=interpolate(a,b,a[2]/(a[2]-b[2]));
            rim[2]=0;
            rim=unit(rim);
            if(!rim_nodes.empty())rim=*std::max_element(rim_nodes.begin(),rim_nodes.end(),
                [&](const auto& x,const auto& y){return dot(x,rim)<dot(y,rim);});
            if(a[2]<0)a=rim;else b=rim;
        }
        nodes.lower_arcs.push_back({a,b});
    }
    for(auto n:nodes.points){
        if(std::abs(n[2])<node_tolerance)n[2]=0;
        if(n[2]>=0)nodes.lower_points.push_back(n);
    }
}

inline Nodes p_nodes(const std::array<PrincipalAxis,3>& e,const Components& m){
    Nodes result;
    const double hi=e[0].moment,mid=e[1].moment,lo=e[2].moment;
    if(lo< -node_tolerance&&hi>node_tolerance){
        if(std::abs(mid)<=node_tolerance){
            // The indefinite rank-two form factors into two planes, which need
            // not be orthogonal unless the two nonzero moments are opposites.
            for(double sign:{1.,-1.})
                result.curves.push_back(great_circle(add(scale(e[0].direction,std::sqrt(hi)),
                    scale(e[2].direction,sign*std::sqrt(-lo)))));
        }else{
            const auto& odd=mid>0?e[2]:e[0];
            const auto& same=mid>0?e[0]:e[2];
            for(double sign:{1.,-1.})result.curves.push_back(closed_curve([&](double angle){
                const double c=std::cos(angle),s=std::sin(angle);
                const auto n=add(scale(same.direction,c),scale(e[1].direction,s));
                const double h=std::abs(same.moment*c*c+mid*s*s),k=std::abs(odd.moment);
                return add(scale(n,std::sqrt(k/(h+k))),scale(odd.direction,sign*std::sqrt(h/(h+k))));
            }));
        }
    }else{
        const int pole=std::abs(hi)>=std::abs(lo)?0:2;
        const int other=2-pole;
        if(std::abs(mid)<=node_tolerance)result.curves.push_back(great_circle(e[pole].direction));
        else if(std::abs(e[other].moment)<=node_tolerance)
            result.points={e[other].direction,scale(e[other].direction,-1)};
    }
    extract_lower(result,equator_p_nodes(m));
    return result;
}

inline Nodes s_nodes(const std::array<PrincipalAxis,3>& e){
    Nodes result;
    const bool top=std::abs(e[0].moment-e[1].moment)<=node_tolerance;
    const bool bottom=std::abs(e[1].moment-e[2].moment)<=node_tolerance;
    result.all=top&&bottom;
    if(top!=bottom){
        const auto& axis=e[top?2:0].direction;
        result.curves.push_back(great_circle(axis));
        result.points={axis,scale(axis,-1)};
    }else if(!result.all){
        for(const auto& axis:e){
            result.points.push_back(axis.direction);
            result.points.push_back(scale(axis.direction,-1));
        }
    }
    extract_lower(result);
    return result;
}

struct Sample {
    Direction direction;
    std::array<double,2> disk;
    Radiation value;
};

struct PolarityFace {
    std::array<std::uint32_t,3> vertices;
    bool positive;
};

struct RadiationGeometry {
    using Face=std::array<std::uint32_t,3>;
    static constexpr int spokes=80,rings=28;
    Components tensor{};
    std::array<PrincipalAxis,3> axes{};
    Nodes p_zero,s_zero;
    double p_scale=1,s_scale=0;
    std::vector<Sample> lower;
    std::vector<Face> faces;
    std::vector<PolarityFace> polarities;
    std::vector<std::uint32_t> polarization_sites;

    void update(const Components& m){
        if(!lower.empty()&&tensor==m)return;
        tensor=m;
        axes=principal_axes(m);
        p_scale=std::max(std::abs(axes.front().moment),std::abs(axes.back().moment));
        s_scale=(axes.front().moment-axes.back().moment)*.5;
        p_zero=p_nodes(axes,m);
        s_zero=s_nodes(axes);
        lower.clear();faces.clear();polarities.clear();polarization_sites.clear();
        lower.reserve(1+rings*spokes+spokes*4);
        append({0,0,1});
        for(int j=1;j<=rings;++j)for(int i=0;i<spokes;++i){
            const double angle=2*pi*i/spokes,r=double(j)/rings;
            append(lower_hemisphere(r*std::cos(angle),r*std::sin(angle)));
            if(j%7==0&&j<rings&&i%10==0)polarization_sites.push_back(std::uint32_t(lower.size()-1));
        }
        for(int j=1;j<=rings;++j)for(int i=0;i<spokes;++i){
            const auto current=mesh_index(j,i),next=mesh_index(j,i+1);
            const auto previous=mesh_index(j-1,i),previous_next=mesh_index(j-1,i+1);
            add_face({previous,current,next});
            if(j>1)add_face({previous,next,previous_next});
        }
    }

private:
    static std::uint32_t mesh_index(int ring,int spoke){return ring?1+(ring-1)*spokes+spoke%spokes:0;}

    std::uint32_t append(Direction n){
        n[2]=std::max(0.,n[2]); // The analytic equator can round a few ulps above it.
        lower.push_back({n,equal_area(n),radiation(tensor,n)});
        return std::uint32_t(lower.size()-1);
    }

    std::uint32_t crossing(std::uint32_t i,std::uint32_t j){
        const auto a=lower[i].direction,b=lower[j].direction;
        double lo=0,hi=1;
        const bool sign=lower[i].value.p>=0;
        if(std::abs(lower[i].value.p)<=node_tolerance)return i;
        if(std::abs(lower[j].value.p)<=node_tolerance)return j;
        for(int iteration=0;iteration<24;++iteration){
            const double t=(lo+hi)*.5;
            // Normalization is positive and therefore cannot change the sign.
            if((p_amplitude(tensor,interpolate(a,b,t))>=0)==sign)lo=t;else hi=t;
        }
        return append(unit(interpolate(a,b,(lo+hi)*.5)));
    }

    void add_face(Face triangle){
        faces.push_back(triangle);
        std::array<std::array<std::uint32_t,4>,2> sides{};
        std::array<int,2> sizes{};
        for(int i=0;i<3;++i){
            const auto a=triangle[i],b=triangle[(i+1)%3];
            const bool sign=lower[a].value.p>=-node_tolerance;
            sides[sign][sizes[sign]++]=a;
            if(sign!=(lower[b].value.p>=-node_tolerance)){
                const auto node=crossing(a,b);
                sides[0][sizes[0]++]=node;
                sides[1][sizes[1]++]=node;
            }
        }
        for(int sign=0;sign<2;++sign)for(int i=1;i+1<sizes[sign];++i)
            polarities.push_back({{sides[sign][0],sides[sign][i],sides[sign][i+1]},sign!=0});
    }
};

} // namespace wave3d::ui::source_radiation
