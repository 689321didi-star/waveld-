#pragma once

#include "wave3d/core/coordinates.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace wave3d::tri_experiment {

using SearchMask = std::vector<std::uint8_t>;

struct ImagingResult {
    std::array<std::vector<double>, 5> images;
    std::array<std::vector<std::uint32_t>, 5> frames;
    std::array<std::vector<double>, 5> instantaneous_maxima;
};

struct EvaluationTruth {
    PhysicalPoint3D position;
    double onset_s;
    double delay_s;
};

struct ResultTimings {
    double peak_search_s;
    double output_s;
};

struct ResultOptions {
    std::size_t first_frame = 0;
    std::optional<std::size_t> end_frame; // Exclusive. Defaults to the sample count.
    bool save_volumes = true;
    // xmin, xmax, ymin, ymax, zmin, zmax in local END metres.
    std::optional<std::array<double, 6>> roi;
};

SearchMask receiver_search_mask(const Grid3D&, const std::vector<PhysicalPoint3D>&);
void restrict_search_mask(const Grid3D&, SearchMask&, const std::array<double, 6>&);
ResultTimings write_results(const std::filesystem::path&, const Grid3D&, const SearchMask&,
                            const ImagingResult&, std::size_t frames, double dt_s,
                            const std::optional<EvaluationTruth>&, const ResultOptions& = {});
void check_locator();

} // namespace wave3d::tri_experiment
