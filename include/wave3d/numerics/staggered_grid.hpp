#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace wave3d {

struct ExactRatio {
    std::int64_t numerator{0};
    std::int64_t denominator{1};

    [[nodiscard]] constexpr double value() const noexcept {
        return static_cast<double>(numerator) /
               static_cast<double>(denominator);
    }
};

inline constexpr std::size_t staggered_fd_radius = 6;
inline constexpr std::size_t staggered_fd_spatial_order = 12;

inline constexpr std::array<ExactRatio, staggered_fd_radius>
    staggered_first_derivative_exact{{
        {160083, 131072},
        {-12705, 131072},
        {22869, 1310720},
        {-5445, 1835008},
        {847, 2359296},
        {-63, 2883584},
    }};

inline constexpr std::array<double, staggered_fd_radius>
    staggered_first_derivative_coefficients{{
        staggered_first_derivative_exact[0].value(),
        staggered_first_derivative_exact[1].value(),
        staggered_first_derivative_exact[2].value(),
        staggered_first_derivative_exact[3].value(),
        staggered_first_derivative_exact[4].value(),
        staggered_first_derivative_exact[5].value(),
    }};

inline constexpr ExactRatio staggered_symbol_max_exact{1187803, 887040};
inline constexpr double staggered_symbol_max =
    staggered_symbol_max_exact.value();

[[nodiscard]] inline std::size_t spatial_radius(int order){
    if(order!=4&&order!=8&&order!=12)throw std::invalid_argument("Spatial order must be 4, 8 or 12");
    return std::size_t(order/2);
}
[[nodiscard]] inline std::array<double,6> spatial_coefficients(int order){
    (void)spatial_radius(order);
    if(order==4)return {{9./8,-1./24,0,0,0,0}};
    if(order==8)return {{1225./1024,-245./3072,49./5120,-5./7168,0,0}};
    return staggered_first_derivative_coefficients;
}
[[nodiscard]] inline double spatial_symbol_max(int order){
    if(order==12)return staggered_symbol_max; // preserve the original constant
    const auto coefficients=spatial_coefficients(order);double sum=0;
    for(double value:coefficients)sum+=std::abs(value);return sum;
}

[[nodiscard]] inline double staggered_symbol(double theta,int order=12) {
    if (!std::isfinite(theta)) {
        throw std::invalid_argument("Fourier angle must be finite");
    }
    double value = 0.0;
    const auto coefficients=spatial_coefficients(order);
    for (std::size_t index = 0; index < spatial_radius(order); ++index) {
        const auto half_offset = static_cast<double>(index) + 0.5;
        value += coefficients[index] *
                 std::sin(half_offset * theta);
    }
    return value;
}

[[nodiscard]] inline double staggered_spatial_phase_velocity_ratio(
    double points_per_wavelength,int order=12) {
    if (!std::isfinite(points_per_wavelength) ||
        !(points_per_wavelength > 2.0)) {
        throw std::invalid_argument(
            "points per wavelength must be finite and greater than two");
    }
    const auto theta =
        2.0 * std::acos(-1.0) / points_per_wavelength;
    return 2.0 * staggered_symbol(theta,order) / theta;
}

[[nodiscard]] inline double staggered_spatial_group_velocity_ratio(
    double points_per_wavelength,int order=12) {
    if (!std::isfinite(points_per_wavelength) ||
        !(points_per_wavelength > 2.0)) {
        throw std::invalid_argument(
            "points per wavelength must be finite and greater than two");
    }
    const auto theta =
        2.0 * std::acos(-1.0) / points_per_wavelength;
    double derivative = 0.0;
    const auto coefficients=spatial_coefficients(order);
    for (std::size_t index = 0; index < spatial_radius(order); ++index) {
        const auto half_offset = static_cast<double>(index) + 0.5;
        derivative += coefficients[index] *
                      half_offset * std::cos(half_offset * theta);
    }
    return 2.0 * derivative;
}

} // namespace wave3d
