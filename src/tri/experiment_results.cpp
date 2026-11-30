#include "experiment_results.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <stdexcept>
#include <string>
#include <string_view>

namespace wave3d::tri_experiment {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr std::array<std::string_view, 5> names{
    "I1_velocity_max_squared", "I2_divergence_autocorrelation", "I3_curl_autocorrelation",
    "I4_ps_magnitude_correlation", "I5_ps_squared_product"};
constexpr std::array<std::string_view, 5> units{"m^2/s^2", "s^-1", "s^-1", "s^-1", "s^-3"};
constexpr auto no_frame = std::numeric_limits<std::uint32_t>::max();
constexpr std::size_t candidate_limit = 8;

struct Peak {
    std::size_t flat;
    double value;
};

struct SearchResult {
    std::string_view status = "disabled";
    std::optional<Peak> peak;
    std::vector<Peak> candidates;
    std::array<std::optional<double>, 3> width;
    std::optional<Peak> sidelobe;
    std::size_t ties = 0;
};

PhysicalGridIndex3D unravel(const Grid3D& g, std::size_t i) {
    return {i % g.nx, i / g.nx % g.ny, i / (g.nx * g.ny)};
}

std::size_t flat_index(const Grid3D& g, std::size_t x, std::size_t y, std::size_t z) {
    return x + g.nx * (y + g.ny * z);
}

double seconds_since(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

bool inside(const SearchMask* mask, std::size_t i) {
    return !mask || (*mask)[i] != 0;
}

std::array<std::optional<double>, 3> profiles(const Grid3D& g, const std::vector<double>& image,
                                             const SearchMask* mask, const Peak& peak) {
    const auto center = unravel(g, peak.flat);
    const std::array<std::size_t, 3> index{center.x, center.y, center.z};
    const std::array<std::size_t, 3> extent{g.nx, g.ny, g.nz};
    const std::array<std::size_t, 3> stride{1, g.nx, g.nx * g.ny};
    const std::array<double, 3> spacing{g.dx_m, g.dy_m, g.dz_m};
    std::array<std::optional<double>, 3> result;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const double half = peak.value * 0.5;
        const auto crossing = [&](bool positive) -> std::optional<double> {
            const auto steps = positive ? extent[axis] - 1 - index[axis] : index[axis];
            double previous = peak.value;
            for (std::size_t step = 1; step <= steps; ++step) {
                const auto offset = stride[axis] * step;
                const auto i = positive ? peak.flat + offset : peak.flat - offset;
                if (!inside(mask, i)) return std::nullopt;
                const double value = image[i];
                if (value <= half) {
                    const double fraction = (previous - half) / (previous - value);
                    return (double(step - 1) + fraction) * spacing[axis];
                }
                previous = value;
            }
            return std::nullopt;
        };
        const auto low = crossing(false);
        const auto high = crossing(true);
        if (low && high) result[axis] = *low + *high;
    }
    return result;
}

SearchMask main_lobe(const Grid3D& g, const std::vector<double>& image,
                     const SearchMask* mask, const Peak& peak) {
    SearchMask included(image.size());
    std::vector<std::size_t> queue{peak.flat};
    included[peak.flat] = 1;
    const double half = 0.5 * peak.value;
    const auto plane = g.nx * g.ny;
    const auto visit = [&](std::size_t next) {
        if (!included[next] && inside(mask, next) && image[next] >= half) {
            included[next] = 1;
            queue.push_back(next);
        }
    };
    for (std::size_t q = 0; q < queue.size(); ++q) {
        const auto i = queue[q];
        const auto [x, y, z] = unravel(g, i);
        if (x > 0) visit(i - 1);
        if (x + 1 < g.nx) visit(i + 1);
        if (y > 0) visit(i - g.nx);
        if (y + 1 < g.ny) visit(i + g.nx);
        if (z > 0) visit(i - plane);
        if (z + 1 < g.nz) visit(i + plane);
    }
    return included;
}

bool local_maximum(const Grid3D& g, const std::vector<double>& image,
                   const SearchMask* mask, std::size_t i) {
    const auto [x, y, z] = unravel(g, i);
    const auto x_first = x ? x - 1 : 0;
    const auto y_first = y ? y - 1 : 0;
    const auto z_first = z ? z - 1 : 0;
    const auto x_last = std::min(g.nx - 1, x + 1);
    const auto y_last = std::min(g.ny - 1, y + 1);
    const auto z_last = std::min(g.nz - 1, z + 1);
    for (auto iz = z_first; iz <= z_last; ++iz) {
        for (auto iy = y_first; iy <= y_last; ++iy) {
            for (auto ix = x_first; ix <= x_last; ++ix) {
                const auto j = flat_index(g, ix, iy, iz);
                if (inside(mask, j) && (image[j] > image[i] || (image[j] == image[i] && j < i))) {
                    return false;
                }
            }
        }
    }
    return true;
}

SearchResult locate(const Grid3D& g, const std::vector<double>& image, const SearchMask* mask) {
    SearchResult out;
    if (image.empty()) return out;
    if (std::any_of(image.begin(), image.end(), [](double v) { return !std::isfinite(v) || v < 0; })) {
        out.status = "invalid_image";
        return out;
    }
    std::optional<Peak> maximum;
    for (std::size_t i = 0; i < image.size(); ++i) {
        if (!inside(mask, i)) continue;
        if (!maximum || image[i] > maximum->value) {
            maximum = Peak{i, image[i]};
            out.ties = 1;
        } else if (image[i] == maximum->value) {
            ++out.ties;
        }
    }
    if (!maximum || maximum->value == 0) {
        out.status = maximum ? "zero_signal" : "empty_mask";
        out.ties = 0;
        return out;
    }
    SearchMask lobe;
    if (out.ties == 1) {
        out.status = "ok";
        out.peak = maximum;
        out.width = profiles(g, image, mask, *maximum);
        lobe = main_lobe(g, image, mask, *maximum);
    } else {
        out.status = "tied_maximum";
    }
    const auto stronger = [](const Peak& a, const Peak& b) {
        return a.value != b.value ? a.value > b.value : a.flat < b.flat;
    };
    for (std::size_t i = 0; i < image.size(); ++i) {
        if (!inside(mask, i) || image[i] <= 0) continue;
        const Peak candidate{i, image[i]};
        const bool possible_candidate =
            out.candidates.size() < candidate_limit || stronger(candidate, out.candidates.back());
        const bool possible_sidelobe =
            !lobe.empty() && !lobe[i] && (!out.sidelobe || stronger(candidate, *out.sidelobe));
        if (!(possible_candidate || possible_sidelobe) || !local_maximum(g, image, mask, i)) continue;
        if (possible_candidate) {
            out.candidates.insert(std::lower_bound(out.candidates.begin(), out.candidates.end(),
                                                 candidate, stronger), candidate);
            if (out.candidates.size() > candidate_limit) out.candidates.pop_back();
        }
        if (possible_sidelobe) out.sidelobe = candidate;
    }
    return out;
}

std::ofstream output(const fs::path& path) {
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(path, std::ios::binary);
    out.imbue(std::locale::classic());
    out << std::setprecision(17);
    return out;
}

template<class T>
void write_vti(const fs::path& path, const Grid3D& g, std::string_view name,
               std::string_view type, const std::vector<T>& values) {
    const std::uint16_t endian_probe = 1;
    const auto endian = *reinterpret_cast<const unsigned char*>(&endian_probe) == 1
        ? "LittleEndian" : "BigEndian";
    const auto length = detail::checked_size_product(values.size(), sizeof(T), "VTI payload size overflow");
    if (length > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) {
        throw std::overflow_error("VTI payload is too large for a stream write");
    }
    const std::uint64_t vtk_length = length;
    auto out = output(path);
    const auto extents = [&](std::ostream& stream) {
        stream << "0 " << g.nx - 1 << " 0 " << g.ny - 1 << " 0 " << g.nz - 1;
    };
    out << "<?xml version=\"1.0\"?>\n<VTKFile type=\"ImageData\" version=\"1.0\" byte_order=\""
        << endian << "\" header_type=\"UInt64\">\n<ImageData WholeExtent=\"";
    extents(out);
    out << "\" Origin=\"0 0 0\" Spacing=\"" << g.dx_m << ' ' << g.dy_m << ' ' << g.dz_m
        << "\"><Piece Extent=\"";
    extents(out);
    out << "\"><PointData Scalars=\"" << name << "\"><DataArray type=\"" << type
        << "\" Name=\"" << name << "\" format=\"appended\" offset=\"0\"/></PointData>"
        << "<CellData/></Piece></ImageData>\n<AppendedData encoding=\"raw\">_";
    out.write(reinterpret_cast<const char*>(&vtk_length), sizeof(vtk_length));
    out.write(reinterpret_cast<const char*>(values.data()), static_cast<std::streamsize>(length));
    out << "</AppendedData>\n</VTKFile>\n";
    out.close();
}

void csv_field(std::ostream& out, const std::optional<double>& value) {
    if (value && std::isfinite(*value)) out << *value;
    out << ',';
}

void json_peak(std::ostream& out, const Grid3D& g, const Peak& peak,
               const std::vector<std::uint32_t>& frames, std::size_t count, double dt) {
    const auto index = unravel(g, peak.flat);
    const auto p = physical_index_to_point(g, index);
    const auto frame = frames[peak.flat];
    out << "{\"index\":[" << index.x << ',' << index.y << ',' << index.z
        << "],\"end_m\":[" << p.x_m << ',' << p.y_m << ',' << p.z_m
        << "],\"value\":" << peak.value << ",\"k\":";
    if (frame != no_frame) {
        out << frame << ",\"tau_s\":" << frame * dt << ",\"focus_s\":" << (double(count) - frame) * dt;
    } else {
        out << "null,\"tau_s\":null,\"focus_s\":null";
    }
    out << '}';
}

std::optional<double> at_truth_node(const Grid3D& g, const std::vector<double>& image,
                                    const std::optional<EvaluationTruth>& truth) {
    if (!truth || image.empty()) return std::nullopt;
    const auto c = physical_to_grid_coordinate(g, truth->position);
    const double v = image[g.physical_linear_index(
        std::size_t(std::llround(c.x)), std::size_t(std::llround(c.y)), std::size_t(std::llround(c.z)))];
    return std::isfinite(v) ? std::optional<double>{v} : std::nullopt;
}

void write_peak_csv(std::ostream& out, const Grid3D& g, const std::vector<std::uint32_t>& frames,
                    const SearchResult& loc, std::size_t count, double dt,
                    const std::optional<EvaluationTruth>& truth, std::optional<double> truth_value) {
    std::optional<PhysicalPoint3D> p;
    std::optional<PhysicalPoint3D> delta;
    std::optional<double> peak_value, tau, focus, k, metric_error, cell_error, ratio, horizontal;
    if (loc.peak) {
        p = physical_index_to_point(g, unravel(g, loc.peak->flat));
        peak_value = loc.peak->value;
        const auto frame = frames[loc.peak->flat];
        if (frame != no_frame) {
            k = frame;
            tau = frame * dt;
            focus = (double(count) - frame) * dt;
        }
        if (truth) {
            delta = PhysicalPoint3D{p->x_m - truth->position.x_m, p->y_m - truth->position.y_m,
                                   p->z_m - truth->position.z_m};
            metric_error = std::hypot(delta->x_m, delta->y_m, delta->z_m);
            horizontal = std::hypot(delta->x_m, delta->y_m);
            cell_error = std::hypot(delta->x_m / g.dx_m, delta->y_m / g.dy_m, delta->z_m / g.dz_m);
        }
        if (loc.sidelobe) ratio = loc.peak->value / loc.sidelobe->value;
    }
    const auto point_fields = [&](const std::optional<PhysicalPoint3D>& point) {
        if (point) out << point->x_m << ',' << point->y_m << ',' << point->z_m << ',';
        else out << ",,,";
    };
    out << loc.status << ',' << loc.ties << ',';
    point_fields(p);
    csv_field(out, peak_value);
    point_fields(delta);
    csv_field(out, metric_error);
    csv_field(out, cell_error);
    for (auto width : loc.width) csv_field(out, width);
    csv_field(out, ratio);
    point_fields(loc.sidelobe ? std::optional{physical_index_to_point(g, unravel(g, loc.sidelobe->flat))}
                              : std::nullopt);
    csv_field(out, loc.sidelobe ? std::optional{loc.sidelobe->value} : std::nullopt);
    csv_field(out, truth_value);
    csv_field(out, k);
    csv_field(out, tau);
    csv_field(out, focus);
    if (focus && truth) out << *focus - truth->onset_s;
    out << ',';
    if (focus && truth) out << *focus - (truth->onset_s + truth->delay_s);
    out << ',';
    if (horizontal) out << *horizontal;
    out << '\n';
}

} // namespace

SearchMask receiver_search_mask(const Grid3D& g, const std::vector<PhysicalPoint3D>& receivers) {
    require_valid_grid_geometry(g);
    SearchMask mask(g.physical_cell_count());
    const auto r = g.radius();
    if (g.nx <= 2 * r || g.ny <= 2 * r || g.nz <= 2 * r) return mask;
    for (std::size_t z = r; z < g.nz - r; ++z) {
        for (std::size_t y = r; y < g.ny - r; ++y) {
            auto first = mask.begin() + flat_index(g, r, y, z);
            std::fill_n(first, g.nx - 2 * r, 1);
        }
    }
    for (const auto& receiver : receivers) {
        const auto c = physical_to_grid_coordinate(g, receiver);
        const auto low = [r](double v) { return std::size_t(std::max(0.0, std::ceil(v - r))); };
        const auto high = [r](double v, std::size_t n) {
            return std::size_t(std::min(double(n - 1), std::floor(v + r)));
        };
        for (auto z = low(c.z); z <= high(c.z, g.nz); ++z) {
            for (auto y = low(c.y); y <= high(c.y, g.ny); ++y) {
                for (auto x = low(c.x); x <= high(c.x, g.nx); ++x) {
                    const auto dx = x - c.x, dy = y - c.y, dz = z - c.z;
                    if (dx * dx + dy * dy + dz * dz <= double(r * r)) {
                        mask[flat_index(g, x, y, z)] = 0;
                    }
                }
            }
        }
    }
    return mask;
}

void restrict_search_mask(const Grid3D& g, SearchMask& mask, const std::array<double, 6>& roi) {
    const auto extent = physical_domain_max(g);
    const double upper[]{extent.x_m, extent.y_m, extent.z_m};
    if (mask.size() != g.physical_cell_count()) throw std::invalid_argument("TRI mask/grid mismatch");
    for (int axis = 0; axis < 3; ++axis)
        if (!(roi[2 * axis] >= 0 && roi[2 * axis] <= roi[2 * axis + 1] && roi[2 * axis + 1] <= upper[axis]))
            throw std::invalid_argument("TRI search_box_m is inverted or outside the physical grid");
    for (std::size_t i = 0; i < mask.size(); ++i) {
        if (!mask[i]) continue;
        const auto p = unravel(g, i);
        const double coordinate[]{p.x * double(g.dx_m), p.y * double(g.dy_m), p.z * double(g.dz_m)};
        for (int axis = 0; axis < 3; ++axis)
            if (coordinate[axis] < roi[2 * axis] || coordinate[axis] > roi[2 * axis + 1]) mask[i] = 0;
    }
}

ResultTimings write_results(const fs::path& root, const Grid3D& g, const SearchMask& mask,
                            const ImagingResult& result, std::size_t count, double dt,
                            const std::optional<EvaluationTruth>& truth, const ResultOptions& options) {
    require_valid_grid_geometry(g);
    const auto n = g.physical_cell_count();
    const auto end = options.end_frame.value_or(count);
    if (mask.size() != n || count == 0 || count > no_frame || options.first_frame >= end ||
        end > no_frame || !std::isfinite(dt) || dt <= 0) {
        throw std::invalid_argument("Invalid TRI search mask or imaging clock");
    }
    const auto peak_start = Clock::now();
    std::array<std::array<SearchResult, 2>, 5> locations;
    for (std::size_t m = 0; m < names.size(); ++m) {
        const auto& image = result.images[m];
        const auto& frames = result.frames[m];
        const auto& peaks = result.instantaneous_maxima[m];
        const auto expected_peaks = m == 0 ? std::size_t{0} : image.size();
        if (image.size() != frames.size() || peaks.size() != expected_peaks ||
            (!image.empty() && image.size() != n)) {
            throw std::invalid_argument("TRI-M1 image, instantaneous maximum and frame buffers disagree");
        }
        locations[m][0] = locate(g, image, nullptr);
        locations[m][1] = locate(g, image, &mask);
        for (auto& loc : locations[m]) {
            if (loc.peak && (frames[loc.peak->flat] < options.first_frame ||
                             frames[loc.peak->flat] >= end)) {
                loc.status = "invalid_peak_frame";
                loc.peak.reset();
                loc.width = {};
                loc.sidelobe.reset();
            }
        }
    }
    const double peak_search_s = seconds_since(peak_start);
    const auto output_start = Clock::now();
    const auto imaging = root / "imaging";
    const auto evaluation = root / "evaluation";
    fs::create_directories(imaging);
    if (options.save_volumes) {
        fs::create_directories(imaging / "peak_time_indices");
        fs::create_directories(imaging / "instantaneous_maxima");
    }
    fs::create_directories(evaluation);
    write_vti(imaging / "search_mask.vti", g, "search_mask", "UInt8", mask);
    auto layout = output(imaging / "layout.json");
    layout << "{\n\"physical_origin_end_m\":[0,0,0],\"physical_shape_xyz\":[" << g.nx << ',' << g.ny << ','
           << g.nz << "],\"spacing_end_m\":[" << g.dx_m << ',' << g.dy_m << ',' << g.dz_m << "],\n"
           << "\"storage_order\":\"z,y,x (x contiguous)\",\"coordinates\":\"END (m)\",\n"
           << "\"mask_boundary_cells\":" << g.radius() << ",\"mask_receiver_radius_grid_cells\":" << g.radius()
           << ",\"mask_included_nodes\":" << std::count(mask.begin(), mask.end(), std::uint8_t{1})
           << ",\"mask_rule\":\"One spatial stencil radius from all six physical borders; exclude nodes within "
              "one radius of any receiver measured in grid-axis units\",\n"
           << "\"first_frame\":" << options.first_frame << ",\"last_frame\":" << end - 1
           << ",\"record_samples\":" << count << ",\"peak_frame_missing\":" << no_frame
           << ",\"dt_s\":" << dt << ",\"tail_imaged\":" << (end > count ? "true" : "false")
           << ",\"image_volumes_written\":" << (options.save_volumes ? "true" : "false")
           << ",\"mapped_time\":\"(N-k)*dt\",\n\"search_box_end_m\":";
    if (!options.roi) layout << "null";
    else {
        layout << '[';
        for (std::size_t i = 0; i < options.roi->size(); ++i)
            layout << (i ? "," : "") << (*options.roi)[i];
        layout << ']';
    }
    layout << ",\n"
           << "\"lobe_rule\":\"6-connected region at or above half the main peak in the search domain. "
              "Strongest positive 26-neighbor local maximum outside it is the sidelobe.\",\n"
           << "\"fwhm_rule\":\"First half-height crossing on each side of each axis, linearly interpolated; "
              "blank when truncated by grid or mask.\",\n\"methods\":[\n";
    auto csv = output(evaluation / "localization.csv");
    csv << "method,scope,status,tied_nodes,x_m,y_m,z_m,peak,dx_m,dy_m,dz_m,error_m,error_cells,"
           "fwhm_x_m,fwhm_y_m,fwhm_z_m,peak_to_sidelobe,sidelobe_x_m,sidelobe_y_m,sidelobe_z_m,"
           "sidelobe_value,nearest_truth_node_value,peak_k,reverse_tau_s,focus_mapped_s,"
           "focus_minus_true_onset_s,focus_minus_true_wavelet_center_s,horizontal_error_m\n";
    auto candidates = output(evaluation / "candidate_peaks.json");
    candidates << "{\"results\":[\n";
    for (std::size_t m = 0; m < names.size(); ++m) {
        const std::string name{names[m]};
        const bool enabled = !result.images[m].empty();
        if (enabled && options.save_volumes) {
            const auto file = name + ".vti";
            write_vti(imaging / file, g, name, "Float64", result.images[m]);
            write_vti(imaging / "peak_time_indices" / file, g, "peak_reverse_frame_index", "UInt32", result.frames[m]);
            if (m != 0) {
                write_vti(imaging / "instantaneous_maxima" / file, g, "max_instantaneous_attribute",
                          "Float64", result.instantaneous_maxima[m]);
            }
        }
        if (m != 0) layout << ",\n";
        layout << "{\"id\":\"I" << m+1 << "\",\"name\":\"" << name << "\",\"units\":\""
               << units[m] << "\",\"enabled\":" << (enabled ? "true" : "false") << '}';
        const auto truth_value = at_truth_node(g, result.images[m], truth);
        for (std::size_t scope = 0; scope < 2; ++scope) {
            const std::string_view label = scope == 0 ? "unmasked" : "masked";
            const auto& loc = locations[m][scope];
            csv << 'I' << m+1 << ',' << label << ',';
            write_peak_csv(csv, g, result.frames[m], loc, count, dt, truth, truth_value);
            if (m != 0 || scope != 0) candidates << ",\n";
            candidates << "{\"method\":\"I" << m+1 << "\",\"scope\":\"" << label
                       << "\",\"status\":\"" << loc.status << "\",\"tied_nodes\":" << loc.ties
                       << ",\"candidate_peaks\":[";
            for (std::size_t p = 0; p < loc.candidates.size(); ++p) {
                if (p != 0) candidates << ',';
                json_peak(candidates, g, loc.candidates[p], result.frames[m], count, dt);
            }
            candidates << "],\"sidelobe\":";
            if (loc.sidelobe) json_peak(candidates, g, *loc.sidelobe, result.frames[m], count, dt);
            else candidates << "null";
            candidates << '}';
        }
    }
    layout << "\n]}\n";
    candidates << "\n]}\n";
    layout.close();
    candidates.close();
    csv.close();
    return {peak_search_s, seconds_since(output_start)};
}

void check_locator() {
    const Grid3D g{15, 15, 15, 2, 3, 4, 2, {}, {}, {}, 4};
    const auto n = g.physical_cell_count();
    const auto require = [](bool passed) {
        if (!passed) throw std::runtime_error("TRI-M1 locator control failed");
    };
    std::vector<double> field(n);
    const SearchMask empty(n);
    const auto mask = receiver_search_mask(g, {{10, 15, 8}});
    const auto source = g.physical_linear_index(7, 8, 9);
    const auto station = g.physical_linear_index(5, 5, 2);
    const auto secondary = g.physical_linear_index(4, 5, 9);
    require(locate(g, field, nullptr).status == "zero_signal");
    require(locate(g, field, &empty).status == "empty_mask");
    require(mask[station] == 0 && mask[source] == 1 &&
            mask[g.physical_linear_index(0, 8, 9)] == 0);
    field[source] = 8;
    field[station] = 12;
    field[secondary] = 3;
    const auto raw = locate(g, field, nullptr);
    const auto screened = locate(g, field, &mask);
    require(raw.peak && screened.peak && raw.peak->flat == station && screened.peak->flat == source);
    require(screened.width == std::array<std::optional<double>, 3>{2, 3, 4});
    require(screened.sidelobe && screened.sidelobe->flat == secondary);
    field[secondary] = 8;
    const auto tied = locate(g, field, &mask);
    require(tied.status == "tied_maximum" && !tied.peak && tied.ties == 2);
    field[0] = std::numeric_limits<double>::quiet_NaN();
    require(locate(g, field, &mask).status == "invalid_image");
}

} // namespace wave3d::tri_experiment
