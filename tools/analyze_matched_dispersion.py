#!/usr/bin/env python3
"""Analyze matched periodic-3D plane-wave traces, using Python's standard library.

Inputs: wave3d_p.csv, v2_p.csv, wave3d_s.csv, v2_s.csv; columns
time_s,r0,r1,r2. Original samples are neither filtered nor resampled. The
positive propagation phase is arg(X_near * conj(X_far)), where the DFT uses
exp(-i omega t). Only the initial 10-Hz integer cycle uses the continuum
speed; all subsequent cycles are obtained by continuous phase unwrapping.

The 0.02-percentage-point limit measures agreement with the independently
evaluated discrete plane-wave symbol. It is not a physical solver acceptance
threshold. A failure is reported, never repaired by changing the limit.
"""

import argparse
import cmath
import csv
import json
import math
import struct
import sys
from pathlib import Path


TAU = 2.0 * math.pi
EXPECTED_DT = struct.unpack("<f", struct.pack("<f", 0.00025))[0]
H = 10.0
# Fit coordinates are offsets from integer index 256, with 200-m spacing.
# Both velocity fields are colocated to integer receiver nodes. The S source
# stress is on the x-half face at 2565 m, so its true distances are instead
# 195/395/595 m. This constant coordinate shift cannot change the fitted k.
DISTANCES = (200.0, 400.0, 600.0)
FREQUENCIES = tuple(10.0 + i * 0.1 for i in range(451))
TARGETS = (20.0, 40.0, 50.0)
LIMIT_PP = 0.02
MIN_SNR_DB = 40.0
MIN_RELATIVE_SPECTRUM = 1.0e-5
MAX_EDGE_ENERGY_FRACTION = 1.0e-8
C12 = (160083 / 131072, -12705 / 131072, 22869 / 1310720,
       -5445 / 1835008, 847 / 2359296, -63 / 2883584)
C8 = tuple(struct.unpack("<f", struct.pack("<f", value))[0]
           for value in (1225 / 1024, -245 / 3072, 49 / 5120, -5 / 7168))
CASES = (("wave3d_p", "wave3d", "P", 3000.0, C12),
         ("v2_p", "v2", "P", 3000.0, C8),
         ("wave3d_s", "wave3d", "S", 1500.0, C12),
         ("v2_s", "v2", "S", 1500.0, C8))


def require(condition, message):
    if not condition:
        raise ValueError(message)


def validate_samples(times, traces, label):
    require(len(times) >= 11, label + ": too few original samples")
    require(len(traces) == 3 and all(len(t) == len(times) for t in traces),
            label + ": expected three equally long receiver traces")
    require(all(math.isfinite(t) for t in times), label + ": nonfinite clock")
    dt = times[1] - times[0]
    require(abs(dt - EXPECTED_DT) <= 1.0e-15,
            label + ": dt must equal double(float(0.00025)), not a rounded clock")
    require(times[0] == 0.0 or abs(times[0] - dt) <= 1e-15,
            label + ": first original velocity sample must be at dt (or a supplied true initial state at zero)")
    for i, actual in enumerate(times):
        expected = times[0] + i * dt
        require(abs(actual - expected) <= 2.0e-13 * max(1.0, abs(expected)),
                label + ": clock is not uniform at sample " + str(i))
    for receiver, trace in enumerate(traces):
        require(all(math.isfinite(value) for value in trace),
                label + ": nonfinite receiver " + str(receiver))
        if times[0] == 0.0:
            require(trace[0] == 0.0, label + ": supplied initial field is not zero")
        require(max(abs(value) for value in trace) > 0.0,
                label + ": all-zero receiver " + str(receiver))
    return dt


def read_trace_csv(path):
    times, traces = [], [[], [], []]
    with path.open("r", encoding="utf-8-sig", newline="") as handle:
        reader = csv.DictReader(handle)
        require(reader.fieldnames == ["time_s", "r0", "r1", "r2"],
                str(path) + ": expected header time_s,r0,r1,r2")
        for row_number, row in enumerate(reader, 2):
            require(None not in row and all(row[key] is not None for key in reader.fieldnames),
                    str(path) + ": malformed CSV row " + str(row_number))
            try:
                values = [float(row[key]) for key in reader.fieldnames]
            except (TypeError, ValueError) as error:
                raise ValueError(str(path) + ": invalid numeric row " + str(row_number)) from error
            times.append(values[0])
            for receiver in range(3):
                traces[receiver].append(values[receiver + 1])
    dt = validate_samples(times, traces, path.name)
    return times, traces, dt


def dft_traces(traces, dt, frequencies, first_time=0.0):
    """Double-precision direct DFT; oscillator is reset every 256 samples."""
    scales = [max(abs(value) for value in trace) for trace in traces]
    normalized = [tuple(value / scale for value in trace)
                  for trace, scale in zip(traces, scales)]
    samples = tuple(zip(*normalized))
    result = []
    for frequency in frequencies:
        increment = cmath.rect(1.0, -TAU * frequency * dt)
        oscillator = cmath.rect(1.0, -TAU * frequency * first_time)
        sums = [0.0j, 0.0j, 0.0j]
        for index, values in enumerate(samples):
            if index and index % 256 == 0:
                oscillator = cmath.rect(1.0, -TAU * frequency * (first_time + index * dt))
            sums[0] += values[0] * oscillator
            sums[1] += values[1] * oscillator
            sums[2] += values[2] * oscillator
            oscillator *= increment
        result.append(tuple(sums))
    return result, normalized, scales


def unwrap(values, initial_expected):
    output = [values[0] + TAU * round((initial_expected - values[0]) / TAU)]
    for value in values[1:]:
        previous = output[-1]
        output.append(value + TAU * round((previous - value) / TAU))
    return output


def linear_fit(x, y):
    mx, my = sum(x) / len(x), sum(y) / len(y)
    slope = sum((a - mx) * (b - my) for a, b in zip(x, y)) / sum((a - mx) ** 2 for a in x)
    intercept = my - slope * mx
    residual = math.sqrt(sum((b - (intercept + slope * a)) ** 2 for a, b in zip(x, y)) / len(x))
    return slope, intercept, residual


def derivative5(values, index, step, stride=1):
    if index < 2 * stride or index + 2 * stride >= len(values):
        return None
    return (values[index - 2 * stride] - 8 * values[index - stride]
            + 8 * values[index + stride] - values[index + 2 * stride]) / (12 * step * stride)


def theoretical_dispersion(coefficients, dt, frequency, speed):
    """Fixed omega, solve the principal propagating axis branch for k."""
    courant = speed * dt / H
    target = math.sin(math.pi * frequency * dt) / courant
    def symbol(theta):
        return sum(c * math.sin((i + 0.5) * theta) for i, c in enumerate(coefficients))
    require(0.0 < frequency * dt < 0.5 and target < symbol(math.pi),
            "Frequency has no principal propagating axis mode")
    lower, upper = 0.0, math.pi
    for _ in range(80):
        middle = (lower + upper) * 0.5
        if symbol(middle) < target:
            lower = middle
        else:
            upper = middle
    theta = (lower + upper) * 0.5
    d_symbol = sum(c * (i + 0.5) * math.cos((i + 0.5) * theta)
                   for i, c in enumerate(coefficients))
    value = courant * symbol(theta)
    return {"k_rad_m": theta / H,
            "phase_error_percent": 100 * (TAU * frequency * H / (speed * theta) - 1),
            "group_error_percent": 100 * (2 * d_symbol / math.sqrt(1 - value * value) - 1)}


def analyze_traces(times, traces, dt, frequencies, speed, coefficients):
    spectra, normalized, scales = dft_traces(traces, dt, frequencies, times[0])
    step = frequencies[1] - frequencies[0]
    require(all(abs((b - a) - step) < 1e-11 for a, b in zip(frequencies, frequencies[1:])),
            "Analysis frequency grid is not uniform")
    pairs = ((0, 1), (1, 2), (0, 2))
    phases = []
    for near, far in pairs:
        wrapped = [cmath.phase(value[near] * value[far].conjugate()) for value in spectra]
        phases.append(unwrap(wrapped, TAU * frequencies[0] * (DISTANCES[far] - DISTANCES[near]) / speed))
    ks, residuals = [], []
    for index in range(len(frequencies)):
        slope, _, residual = linear_fit(DISTANCES, (0.0, phases[0][index], phases[2][index]))
        ks.append(slope)
        residuals.append(residual)
    edge_count = max(1, min(len(times) // 4, int(round(0.1 / dt))))
    edges = []
    for trace in normalized:
        energy = sum(value * value for value in trace)
        tail = trace[-edge_count:]
        edges.append({"head_energy_fraction": sum(value * value for value in trace[:edge_count]) / energy,
                      "tail_energy_fraction": sum(value * value for value in tail) / energy,
                      "tail_rms_normalized": math.sqrt(sum(value * value for value in tail) / edge_count),
                      "tail_mean_normalized": sum(tail) / edge_count})
    peak_spectrum = [max(abs(value[r]) for value in spectra) for r in range(3)]
    rows = []
    for index, frequency in enumerate(frequencies):
        k = ks[index]
        require(math.isfinite(k) and k > 0, "Unwrapped propagation has nonpositive/nonfinite k")
        phase_error = 100 * (TAU * frequency / (speed * k) - 1)
        dk = derivative5(ks, index, step)
        dk_wide = derivative5(ks, index, step, 2)
        group_error = 100 * (TAU / (speed * dk) - 1) if dk is not None and dk > 0 else None
        group_wide = 100 * (TAU / (speed * dk_wide) - 1) if dk_wide is not None and dk_wide > 0 else None
        theory = theoretical_dispersion(coefficients, dt, frequency, speed)
        pair_ks = [phases[p][index] / (DISTANCES[far] - DISTANCES[near]) for p, (near, far) in enumerate(pairs)]
        pair_errors = [100 * (TAU * frequency / (speed * value) - 1) for value in pair_ks]
        snrs, relative = [], []
        for receiver in range(3):
            amplitude = abs(spectra[index][receiver])
            noise = edges[receiver]["tail_rms_normalized"] * math.sqrt(len(times))
            snrs.append(20 * math.log10(amplitude / noise) if amplitude > 0 and noise > 0 else None)
            relative.append(amplitude / peak_spectrum[receiver] if peak_spectrum[receiver] > 0 else 0)
        finite_snrs = [value for value in snrs if value is not None]
        rows.append({"frequency_hz": frequency, "k_fit_rad_m": k,
                     "phase_error_percent": phase_error, "group_error_percent": group_error,
                     "theory_phase_error_percent": theory["phase_error_percent"],
                     "theory_group_error_percent": theory["group_error_percent"],
                     "phase_minus_theory_pp": phase_error - theory["phase_error_percent"],
                     "group_minus_theory_pp": None if group_error is None else group_error - theory["group_error_percent"],
                     "group_stencil_sensitivity_pp": None if group_wide is None or group_error is None else group_error - group_wide,
                     "pair01_phase_error_percent": pair_errors[0], "pair12_phase_error_percent": pair_errors[1],
                     "pair02_phase_error_percent": pair_errors[2], "pair_phase_spread_pp": max(pair_errors) - min(pair_errors),
                     "phase_fit_rms_rad": residuals[index],
                     "phase_cycle_closure_rad": phases[0][index] + phases[1][index] - phases[2][index],
                     "minimum_spectral_snr_db": min(finite_snrs) if finite_snrs else None,
                     "minimum_relative_spectral_amplitude": min(relative)})
    diagnostics = {"samples": len(times), "first_time_s": times[0], "last_time_s": times[-1],
                   "dt_s": dt, "trace_peak_absolute": scales, "edge_window_samples": edge_count,
                   "edge_window_s": edge_count * dt, "edges": edges,
                   "initial_phase_cycles": [round((phase[0] - cmath.phase(spectra[0][near] * spectra[0][far].conjugate())) / TAU)
                                            for phase, (near, far) in zip(phases, pairs)]}
    return rows, diagnostics


def target_checks(rows, diagnostics):
    results = []
    edge_ok = all(edge[side] <= MAX_EDGE_ENERGY_FRACTION for edge in diagnostics["edges"]
                  for side in ("head_energy_fraction", "tail_energy_fraction"))
    for frequency in TARGETS:
        row = min(rows, key=lambda value: abs(value["frequency_hz"] - frequency))
        require(abs(row["frequency_hz"] - frequency) < 1e-8, "Target frequency is absent")
        snr = row["minimum_spectral_snr_db"]
        # None means zero measured late-window RMS, not an invented finite SNR.
        checks = {"phase_matches_theory": abs(row["phase_minus_theory_pp"]) <= LIMIT_PP,
                  "group_matches_theory": row["group_minus_theory_pp"] is not None and abs(row["group_minus_theory_pp"]) <= LIMIT_PP,
                  "adjacent_pairs_consistent": row["pair_phase_spread_pp"] <= LIMIT_PP,
                  "group_stencil_stable": row["group_stencil_sensitivity_pp"] is not None and abs(row["group_stencil_sensitivity_pp"]) <= LIMIT_PP,
                  "spectral_amplitude_supported": row["minimum_relative_spectral_amplitude"] >= MIN_RELATIVE_SPECTRUM,
                  "late_window_snr_supported": snr is None or snr >= MIN_SNR_DB,
                  "record_edges_quiet": edge_ok,
                  "phase_cycles_consistent": abs(row["phase_cycle_closure_rad"]) < 1e-6}
        results.append(dict(row, checks=checks, measurement_supported=all(checks.values())))
    return results


def write_csv(path, columns, rows):
    with path.open("w", encoding="utf-8", newline="") as handle:
        writer = csv.DictWriter(handle, fieldnames=columns)
        writer.writeheader()
        writer.writerows(rows)


def run_analysis(input_dir, output_dir):
    output_dir.mkdir(parents=True, exist_ok=True)
    metadata_path = input_dir / "experiment.json"
    metadata = None
    if metadata_path.exists():
        with metadata_path.open("r", encoding="utf-8-sig") as handle:
            metadata = json.load(handle)
        require(metadata.get("grid") in ([1024, 8, 8], [1024, 16, 16]),
                "Experiment metadata differs from matched design: grid")
        for key, value in (("spacing_m", H), ("dt_s", EXPECTED_DT),
                           ("vp_m_s", 3000), ("vs_m_s", 1500), ("density_kg_m3", 2200),
                           ("source_frequency_hz", 20), ("source_delay_s", 0.12),
                           ("source_plane_index", 256), ("receiver_indices", [276, 296, 316]),
                           ("receiver_distances_m", list(DISTANCES))):
            require(metadata.get(key) == value, "Experiment metadata differs from matched design: " + key)
        require(isinstance(metadata.get("steps"), int) and metadata["steps"] > 0,
                "Invalid experiment step count")
        runs = {item["name"]: item for item in metadata.get("runs", [])}
        require(all(stem in runs and runs[stem].get("planar_exact") is True for stem, *_ in CASES),
                "Harness did not certify exact plane invariance for all four runs")
    datasets, clocks = {}, None
    all_rows, case_metrics = [], {}
    for stem, program, mode, speed, coefficients in CASES:
        times, traces, dt = read_trace_csv(input_dir / (stem + ".csv"))
        if metadata is not None:
            require(len(times) == metadata["steps"] + (1 if times[0] == 0 else 0),
                    stem + ": original sample count differs from experiment steps")
        if clocks is None:
            clocks = times
        else:
            require(times == clocks, "The four original clocks are not identical: " + stem)
        datasets[stem] = traces
        rows, diagnostics = analyze_traces(times, traces, dt, FREQUENCIES, speed, coefficients)
        targets = target_checks(rows, diagnostics)
        case_metrics[stem] = {"program": program, "mode": mode, "speed_m_s": speed,
                              "geometry": {"fit_reference_offsets_m": list(DISTANCES),
                                           "receiver_x_m": [2760.0, 2960.0, 3160.0],
                                           "source_plane_x_m": 2560.0 if mode == "P" else 2565.0,
                                           "source_to_receiver_distances_m": [distance if mode == "P" else distance - 5 for distance in DISTANCES],
                                           "velocity_collocation": "two staggered samples averaged to integer receiver nodes",
                                           "receiver_spacing_m": 200.0,
                                           "constant_coordinate_shift_preserves_k": True},
                              "coefficients_used_for_theory": list(coefficients),
                              "diagnostics": diagnostics, "targets": targets,
                              "measurement_supported": all(value["measurement_supported"] for value in targets)}
        all_rows.extend(dict(program=program, mode=mode, **row) for row in rows)
    comparisons = []
    for mode in ("p", "s"):
        for left, right in zip(case_metrics["wave3d_" + mode]["targets"], case_metrics["v2_" + mode]["targets"]):
            comparisons.append({"mode": mode.upper(), "frequency_hz": left["frequency_hz"],
                                "wave3d_minus_v2_phase_error_pp": left["phase_error_percent"] - right["phase_error_percent"],
                                "wave3d_minus_v2_group_error_pp": None if left["group_error_percent"] is None or right["group_error_percent"] is None else left["group_error_percent"] - right["group_error_percent"],
                                "both_measurements_supported": left["measurement_supported"] and right["measurement_supported"]})
    metrics = {"schema": "wave3d-matched-dispersion-1", "measurement_limit_pp": LIMIT_PP,
               "experiment": metadata,
               "method": {"frequency_grid_hz": [10, 55, 0.1], "dft": "unwindowed original traces; exp(-i omega t)",
                          "phase": "arg(near * conj(far)); continuum speed selects only the first 10-Hz integer cycle; subsequent continuous unwrapping",
                          "wave_number": "OLS unwrapped phase against index-256 reference offsets 200/400/600 m; shared receiver spacing is 200 m, and S true source distances are 195/395/595 m",
                          "group": "2pi/(dk/df); centered five-point derivative at 0.1 Hz, checked against a 0.2-Hz stencil",
                          "snr": "spectral amplitude divided by late-0.1s RMS*sqrt(N), a white-noise proxy; not coherence or a statistical confidence bound",
                          "phase_reference": "positive error means propagation faster than continuum",
                          "scope": "homogeneous interior plane waves, same dt/h/source; not CPML/interface/source-radiation acceptance",
                          "spectral_snr_floor_db": MIN_SNR_DB, "relative_spectrum_floor": MIN_RELATIVE_SPECTRUM,
                          "edge_energy_fraction_limit": MAX_EDGE_ENERGY_FRACTION,
                          "no_threshold_retuning": True},
               "cases": case_metrics, "comparisons": comparisons,
               "measurement_supported": all(value["measurement_supported"] for value in case_metrics.values())}
    write_csv(output_dir / "dispersion.csv", list(all_rows[0]), all_rows)
    columns = ["time_s"] + [stem + "_r" + str(receiver) for stem, *_ in CASES for receiver in range(3)]
    def overlay():
        for sample, time in enumerate(clocks):
            row = {"time_s": time}
            for stem, *_ in CASES:
                for receiver in range(3):
                    row[stem + "_r" + str(receiver)] = datasets[stem][receiver][sample]
            yield row
    write_csv(output_dir / "trace_overlay.csv", columns, overlay())
    with (output_dir / "metrics.json").open("w", encoding="utf-8") as handle:
        json.dump(metrics, handle, ensure_ascii=False, indent=2, allow_nan=False)
        handle.write("\n")
    return metrics


def phase_prefix_check(input_dir, output_dir):
    """Independent, predeclared 1.4/1.8/2.2-s original-prefix check.

    This diagnostic never selects a preferred prefix, changes the principal
    record, or alters its phase/group gates. Nominal seconds choose the
    nearest original step count; actual final timestamps are reported.
    """
    durations = (1.4, 1.8, 2.2)
    cases, original_clock = {}, None
    for stem, program, mode, speed, coefficients in CASES:
        times, traces, dt = read_trace_csv(input_dir / (stem + ".csv"))
        if original_clock is None:
            original_clock = times
        else:
            require(times == original_clock, "Prefix check: original clocks differ in " + stem)
        measurements = []
        for duration in durations:
            # A dt-first record contains exactly 'steps' samples; an input
            # with a genuine initial state additionally contains that state.
            steps = int(round(duration / dt))
            count = steps + (1 if times[0] == 0.0 else 0)
            require(count <= len(times), stem + ": missing original prefix for " + str(duration) + " seconds")
            prefix_times = times[:count]
            prefix_traces = [trace[:count] for trace in traces]
            rows, _ = analyze_traces(prefix_times, prefix_traces, dt, FREQUENCIES, speed, coefficients)
            selected = []
            for frequency in TARGETS:
                row = min(rows, key=lambda value: abs(value["frequency_hz"] - frequency))
                require(abs(row["frequency_hz"] - frequency) < 1e-8, "Prefix target frequency missing")
                selected.append({"frequency_hz": frequency, "phase_error_percent": row["phase_error_percent"],
                                 "phase_minus_theory_pp": row["phase_minus_theory_pp"],
                                 "k_fit_rad_m": row["k_fit_rad_m"]})
            measurements.append({"requested_duration_s": duration, "original_steps": steps,
                                 "original_samples": count, "actual_last_time_s": prefix_times[-1],
                                 "targets": selected})
        targets = []
        for index, frequency in enumerate(TARGETS):
            values = [item["targets"][index]["phase_error_percent"] for item in measurements]
            spread = max(values) - min(values)
            theory_differences = [item["targets"][index]["phase_minus_theory_pp"] for item in measurements]
            targets.append({"frequency_hz": frequency, "phase_error_percent_by_prefix": values,
                            "phase_spread_pp": spread, "phase_window_converged": spread <= LIMIT_PP,
                            "phase_minus_theory_pp_by_prefix": theory_differences,
                            "all_prefixes_match_theory": all(abs(value) <= LIMIT_PP for value in theory_differences)})
        cases[stem] = {"program": program, "mode": mode, "prefixes": measurements, "targets": targets}
    converged = all(target["phase_window_converged"] for case in cases.values() for target in case["targets"])
    theory_agrees = all(target["all_prefixes_match_theory"] for case in cases.values() for target in case["targets"])
    result = {"schema": "wave3d-phase-window-convergence-1", "measurement_limit_pp": LIMIT_PP,
              "requested_original_prefixes_s": list(durations),
              "method": "unwindowed original samples; no added t=0, no filtering/resampling; same DFT/phase unwrapping and k fit as principal analysis",
              "scope": "phase-speed window convergence only; principal phase/group gates and group-convergence conclusion are unchanged",
              "cases": cases, "phase_window_converged": converged,
              "all_prefixes_match_phase_theory": theory_agrees,
              "phase_measurement_supported": converged and theory_agrees}
    output_dir.mkdir(parents=True, exist_ok=True)
    with (output_dir / "phase_window_convergence.json").open("w", encoding="utf-8") as handle:
        json.dump(result, handle, ensure_ascii=False, indent=2, allow_nan=False)
        handle.write("\n")
    return result


def self_test():
    # Analytic translated Gaussian packets have exactly the continuum phase
    # and group speed. Sampling uses the same float-promoted clock as inputs.
    frequencies = tuple(10.0 + i * 0.5 for i in range(91))
    times = [i * EXPECTED_DT for i in range(6001)]
    checks, largest = 0, 0.0
    for speed in (1500.0, 3000.0):
        traces = [[(1.0 + receiver * 0.3) * math.exp(-0.5 * ((t - 0.12 - distance / speed) / 0.008) ** 2)
                   for t in times] for receiver, distance in enumerate(DISTANCES)]
        for trace in traces:
            trace[0] = 0.0
        validate_samples(times, traces, "analytic Gaussian")
        rows, diagnostics = analyze_traces(times, traces, EXPECTED_DT, frequencies, speed, C12)
        for row in rows[4:-4]:
            for key in ("phase_error_percent", "group_error_percent", "pair_phase_spread_pp", "phase_cycle_closure_rad"):
                value = abs(row[key])
                largest = max(largest, value)
                require(value < 1e-6, "Analytic Gaussian sign/cycle/derivative check failed: " + key)
                checks += 1
        require(any(abs(value) >= 1 for value in diagnostics["initial_phase_cycles"]),
                "Self-test did not exercise the initial integer phase cycle")
        checks += 1
    bad_times = list(times)
    bad_times[20] += 1e-5
    rejected = False
    try:
        validate_samples(bad_times, traces, "invalid clock")
    except ValueError:
        rejected = True
    require(rejected, "Nonuniform clock was accepted")
    # Dropping a supplied zero initial state must not invent a new t=0
    # sample. Check the complex DFT itself: receiver cross phases alone
    # would hide an erroneous common absolute-time phase shift.
    dt_times = times[1:]
    dt_traces = [trace[1:] for trace in traces]
    validate_samples(dt_times, dt_traces, "original dt-first Gaussian")
    full_dft, _, _ = dft_traces(traces, EXPECTED_DT, TARGETS, times[0])
    dt_dft, _, _ = dft_traces(dt_traces, EXPECTED_DT, TARGETS, dt_times[0])
    for expected, actual in zip(full_dft, dt_dft):
        for a, b in zip(expected, actual):
            require(abs(a - b) <= 1e-10 * max(1.0, abs(a)),
                    "The original dt-first clock changed the absolute DFT phase")
            checks += 1
    print(json.dumps({"self_test": "passed", "checks": checks + 1,
                      "maximum_phase_group_or_pair_error": largest,
                      "method": "analytic delayed Gaussian, two speeds, multi-cycle phase, no files/GPU"}))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input-dir", type=Path)
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--phase-prefix-check", action="store_true",
                        help="also diagnose fixed 1.4/1.8/2.2-s original-prefix phase convergence; do not change original gates")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        if args.input_dir is None and args.output_dir is None:
            return 0
    if args.input_dir is None or args.output_dir is None:
        parser.error("--input-dir and --output-dir are required for trace analysis")
    try:
        metrics = run_analysis(args.input_dir, args.output_dir)
        prefix = phase_prefix_check(args.input_dir, args.output_dir) if args.phase_prefix_check else None
    except (ValueError, OSError, OverflowError) as error:
        print("Matched dispersion analysis rejected: " + str(error), file=sys.stderr)
        return 2
    supported = metrics["measurement_supported"]
    print(json.dumps({"measurement_supported": supported,
                      "measurement_limit_pp": LIMIT_PP,
                      "phase_prefix_supported": None if prefix is None else prefix["phase_measurement_supported"],
                      "metrics": str(args.output_dir / "metrics.json")}))
    return 0 if supported else 1


if __name__ == "__main__":
    sys.exit(main())
