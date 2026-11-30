#include "wave3d/cuda/forward_session.hpp"
#include "wave3d_reference/cuda/forward_session.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>

struct CaseResult {
    std::vector<float> values;
    std::size_t coefficient_bytes{}, cpml_bytes{}, trace_bytes{};
};
#define SOLVER_NAMESPACE wave3d
#define CASE_FUNCTION run_optimized
#define OPTIMIZED_CASE
#include "solver_case.inc"
#undef OPTIMIZED_CASE
#undef SOLVER_NAMESPACE
#undef CASE_FUNCTION
#define SOLVER_NAMESPACE wave3d_reference
#define CASE_FUNCTION run_reference
#include "solver_case.inc"
#undef SOLVER_NAMESPACE
#undef CASE_FUNCTION

struct EdgeCaseResult {
    std::vector<float> values;
    std::size_t cells=0,plane_cells=0,positive_zeros=0,negative_zeros=0;
};
#define SOLVER_NAMESPACE wave3d
#define EDGE_CASE_FUNCTION run_optimized_edge
#define OPTIMIZED_EDGE_CASE
#include "solver_edge_case.inc"
#undef OPTIMIZED_EDGE_CASE
#undef SOLVER_NAMESPACE
#undef EDGE_CASE_FUNCTION
#define SOLVER_NAMESPACE wave3d_reference
#define EDGE_CASE_FUNCTION run_reference_edge
#include "solver_edge_case.inc"
#undef SOLVER_NAMESPACE
#undef EDGE_CASE_FUNCTION

int main() {
    try {
        for (int test = 0; test < 10; ++test) {
            const bool free_top = (test & 1) != 0;
            const bool heterogeneous = test >= 2;
            const std::size_t steps = test >= 8 ? 521 : test >= 6 ? 1 : test >= 4 ? 257 : 521;
            const auto expected = run_reference(free_top, heterogeneous, heterogeneous, steps, test >= 4, test >= 8);
            const auto actual = run_optimized(free_top, heterogeneous, heterogeneous, steps, test >= 4, test >= 8);
            if (expected.values.size() != actual.values.size()) throw std::runtime_error("Comparison size mismatch");
            std::size_t mismatches = 0;
            double maximum_error = 0;
            for (std::size_t i = 0; i < actual.values.size(); ++i) {
                if (!std::isfinite(actual.values[i]) || !std::isfinite(expected.values[i]))
                    throw std::runtime_error("Non-finite field/state/trace");
                if (std::memcmp(&actual.values[i], &expected.values[i], sizeof(float))) ++mismatches;
                maximum_error = std::max(maximum_error, std::abs(double(actual.values[i]) - expected.values[i]));
            }
            std::printf("case=%d free=%d heterogeneous=%d values=%zu bit_mismatches=%zu max_error=%.9g\n",
                test, free_top, heterogeneous, actual.values.size(), mismatches, maximum_error);
            std::printf("device coefficient %zu -> %zu; CPML %zu -> %zu; trace %zu -> %zu bytes\n",
                expected.coefficient_bytes, actual.coefficient_bytes, expected.cpml_bytes, actual.cpml_bytes,
                expected.trace_bytes, actual.trace_bytes);
            if (mismatches) throw std::runtime_error("Reference differs at float bit level");
            if (actual.coefficient_bytes >= expected.coefficient_bytes || actual.cpml_bytes >= expected.cpml_bytes ||
                actual.trace_bytes > expected.trace_bytes || (steps > 256 && actual.trace_bytes == expected.trace_bytes))
                throw std::runtime_error("Memory reduction missing");
        }
        const std::array<std::array<std::size_t,3>,3> geometries{{{{1,1,1}},{{5,7,9}},{{33,3,3}}}};
        std::size_t edge_tests=0;
        for(const auto& physical:geometries)for(const bool free_top:{false,true}){
            const auto expected=run_reference_edge(physical,free_top),actual=run_optimized_edge(physical,free_top);
            if(expected.cells!=actual.cells||expected.values.size()!=actual.values.size()||actual.values.size()!=actual.cells*27*3)
                throw std::runtime_error("Edge regression snapshot layout mismatch");
            if(!actual.positive_zeros||!actual.negative_zeros||actual.positive_zeros!=expected.positive_zeros||actual.negative_zeros!=expected.negative_zeros)
                throw std::runtime_error("Edge regression did not seed both signed-zero patterns");
            if(actual.cells%256==0||actual.plane_cells%256==0)throw std::runtime_error("Edge regression lost its partial block/plane fixture");
            std::size_t mismatches=0,first_mismatch=actual.values.size();double maximum_error=0;
            for(std::size_t i=0;i<actual.values.size();++i){
                if(!std::isfinite(actual.values[i])||!std::isfinite(expected.values[i]))throw std::runtime_error("Non-finite edge field/CPML state");
                if(std::memcmp(&actual.values[i],&expected.values[i],sizeof(float))){++mismatches;first_mismatch=std::min(first_mismatch,i);}
                maximum_error=std::max(maximum_error,std::abs(double(actual.values[i])-expected.values[i]));
            }
            std::printf("edge=%zu physical=%zux%zux%zu free=%d steps=3 cells=%zu cells_mod256=%zu plane_mod256=%zu seeded_plus_zero=%zu seeded_minus_zero=%zu values=%zu bit_mismatches=%zu max_error=%.9g\n",
                edge_tests,physical[0],physical[1],physical[2],int(free_top),actual.cells,actual.cells%256,actual.plane_cells%256,
                actual.positive_zeros,actual.negative_zeros,actual.values.size(),mismatches,maximum_error);
            if(mismatches){const auto step=first_mismatch/(actual.cells*27),field=(first_mismatch/actual.cells)%27,index=first_mismatch%actual.cells;
                std::uint32_t expected_bits=0,actual_bits=0;std::memcpy(&expected_bits,&expected.values[first_mismatch],sizeof(float));std::memcpy(&actual_bits,&actual.values[first_mismatch],sizeof(float));
                std::fprintf(stderr,"First edge mismatch step=%zu field=%zu (0..8 wave,9..26 CPML) index=%zu expected_bits=%08x actual_bits=%08x\n",step+1,field,index,expected_bits,actual_bits);
                throw std::runtime_error("Edge oracle differs at float bit level");}
            ++edge_tests;
        }
        std::printf("Solver memory regression passed: original 10 cases + %zu tiny/partial-block/signed-zero cases, every step compares all nine fields and 18 CPML memories\n",edge_tests);
        return 0;
    } catch (const std::exception& error) { std::fprintf(stderr, "%s\n", error.what()); return 1; }
}
