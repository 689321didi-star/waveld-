"""Read Wave3D W3DR v1/v2 without NumPy or a second complete sample history.

The returned component arrays retain IEEE float32 bits. Callers must explicitly
reject/mask non-finite values before plotting; this reader performs no processing.
"""
import argparse
import array
import json
import math
import os
import struct
import sys
import zlib

HEADER = struct.Struct("<8sIIQQQIIddQIIIIQ")
MAX_METADATA = 1 << 20
MAX_BUDGET = 512 << 20
NATIVE_INTERPOLATION = "none (native samples copied)"
LINEAR_INTERPOLATION = "linear between available native samples; exact hits copied"


def _require(value, message):
    if not value:
        raise ValueError(message)


class _Metadata:
    def __init__(self, data):
        self.data = data
        self.offset = 0

    def take(self, count):
        _require(0 <= count <= len(self.data) - self.offset, "Truncated W3DR metadata")
        first = self.offset
        self.offset += count
        return memoryview(self.data)[first:self.offset]

    def number(self, code):
        codec = struct.Struct("<" + code)
        return codec.unpack(self.take(codec.size))[0]

    def real(self):
        value = self.number("d")
        _require(math.isfinite(value), "Non-finite W3DR metadata")
        return value

    def text(self):
        count = self.number("I")
        _require(count <= 65536, "W3DR name exceeds 64 KiB")
        value = bytes(self.take(count)).decode("utf-8", errors="strict")
        _require("\x00" not in value, "W3DR name contains NUL")
        return value

    def optional(self, receivers, factory):
        count = self.number("Q")
        _require(count in (0, receivers), "W3DR optional trace count is inconsistent")
        return [factory() for _ in range(count)]


def _metadata(data, receivers, version=1):
    d = _Metadata(data)
    grid_keys = ("nx", "ny", "nz", "halo", "x_lower", "x_upper",
                 "y_lower", "y_upper", "z_lower", "z_upper")
    grid = {key: d.number("Q") for key in grid_keys}
    for key in ("dx", "dy", "dz"):
        value = d.real()
        _require(value >= 0 and struct.unpack("<f", struct.pack("<f", value))[0] == value,
                 "W3DR grid spacing is not an original finite float32")
        grid[key] = value
    dimensions = [grid[key] for key in ("nx", "ny", "nz")]
    _require(all(dimensions) or not any(dimensions), "Partially unknown W3DR grid")
    if all(dimensions):
        _require(all(grid[key] > 0 for key in ("dx", "dy", "dz")), "Nonpositive known grid spacing")
    source_keys = ("x", "y", "z", "storage_x", "storage_y", "storage_z", "origin_time",
                   "m_xx", "m_yy", "m_zz", "m_xy", "m_xz", "m_yz",
                   "frequency", "delay", "peak_rate")
    source = {key: d.real() for key in source_keys}
    sampling = {"mode": d.number("I"), "stride": d.number("Q"),
                "interval_s": d.real(), "target_samples": d.number("Q")}
    _require(sampling["mode"] in (0, 1, 2) and sampling["interval_s"] >= 0,
             "Unknown W3DR sampling specification")
    if sampling["mode"] == 1:
        _require(sampling["stride"] > 0, "Invalid W3DR integer sampling stride")
    if sampling["mode"] == 2:
        _require(sampling["interval_s"] > 0, "Invalid W3DR interval")
    m = {"grid": grid, "source": source, "output_sampling": sampling}
    for key in ("amplitude_unit_code", "segy_revision", "segy_format", "shot_id",
                "energy_source_id", "shot_index_x", "shot_index_y"):
        m[key] = d.number("i")
    _require(m["shot_index_x"] >= 0 and m["shot_index_y"] >= 0, "Invalid W3DR shot lattice index")
    m["world_origin"] = (d.real(), d.real())
    m["cmp_bin"] = (d.real(), d.real())
    _require(m["cmp_bin"] == (0, 0) or all(n > 0 for n in m["cmp_bin"]),
             "CMP widths must be positive or both unknown")
    m["component_name"] = d.text()
    m["amplitude_unit"] = d.text()
    m["positions"] = [(d.real(), d.real(), d.real()) for _ in range(receivers)]
    m["trace_ids"] = d.optional(receivers, lambda: d.number("i"))
    m["trace_first_times"] = d.optional(receivers, d.real)
    m["trace_intervals"] = d.optional(receivers, d.real)
    m["cmp_indices"] = d.optional(receivers, lambda: (d.number("i"), d.number("i")))
    m["record_kind"] = d.number("I")
    m["original_dt"] = d.real()
    m["original_first_time"] = d.real()
    m["original_samples"] = d.number("Q")
    complete = d.number("I")
    _require(m["record_kind"] in (0, 1) and complete in (0, 1), "Unknown W3DR provenance flags")
    _require(m["original_dt"] > 0 and m["original_samples"] > 0, "Invalid original W3DR clock")
    m["output_complete"] = bool(complete)
    m["interpolation"] = d.text()
    m["spatial_order"], m["propagation_precision"], m["source_kind"] = 12, 0, 0
    if version == 2:
        _require(d.number("I") == 1, "Unknown W3DR solver metadata extension")
        m["spatial_order"], m["propagation_precision"], m["source_kind"] = d.number("I"), d.number("I"), d.number("I")
        _require(m["spatial_order"] in (4, 8, 12) and m["propagation_precision"] in (0, 1) and m["source_kind"] in (0, 1), "Unsupported W3DR solver or source type")
        if m["source_kind"] == 1:
            keys = ("x", "y", "z", "width_x_m", "width_y_m", "traction_z_pa", "frequency_hz", "delay_s")
            s = {key: d.real() for key in keys}
            _require(s["z"] == 0 and s["width_x_m"] > 0 and s["width_y_m"] > 0 and s["frequency_hz"] > 0 and s["delay_s"] >= 0, "Invalid W3DR surface traction")
            _require(grid["z_lower"] == 0 and (source["x"], source["y"], source["z"]) == (s["x"], s["y"], s["z"]), "Surface traction geometry mismatch")
            _require(grid["halo"] >= m["spatial_order"] // 2 and all(dimensions), "Surface traction requires a known supported grid")
            for axis in ("x", "y"):
                half = s["width_" + axis + "_m"] / 2
                _require(s[axis] - half >= 0 and s[axis] + half <= (grid["n" + axis] - 1) * grid["d" + axis], "Surface contact extends outside physical grid")
            m["surface_load"] = s
    _require(d.offset == len(data), "Unexpected trailing W3DR metadata")
    return m


def _object_bytes(value):
    size = sys.getsizeof(value)
    if isinstance(value, dict):
        return size + sum(_object_bytes(k) + _object_bytes(v) for k, v in value.items())
    if isinstance(value, (tuple, list)):
        return size + sum(_object_bytes(v) for v in value)
    return size


def read_w3dr(path, budget=MAX_BUDGET):
    """Return metadata and {component_index: array('f')} in receiver-major order.

    Each component contains R*T values: array[receiver*T + sample]. The budget
    covers sample arrays and parsed metadata; no filtering, gain or interpolation
    is performed by the reader. Units/components may explicitly be unknown.
    """
    _require(0 < budget <= MAX_BUDGET, "W3DR budget must be within 1..512 MiB")
    with open(path, "rb") as source:
        raw_header = source.read(HEADER.size)
        _require(len(raw_header) == 96, "Truncated W3DR fixed header")
        (magic, version, header_size, metadata_size, receivers, samples, mask, flags,
         dt, first_time, payload_size, metadata_crc, payload_crc, header_crc,
         reserved32, reserved64) = HEADER.unpack(raw_header)
        _require(magic == b"W3DRAW1\x00" and version in (1, 2) and header_size == 96,
                 "Unknown W3DR magic, version or fixed header size")
        header = bytearray(raw_header)
        header[80:84] = b"\x00" * 4
        _require(zlib.crc32(header) == header_crc, "W3DR fixed header CRC32 mismatch")
        _require(reserved32 == reserved64 == 0 and not flags & ~31, "Unknown W3DR header flags")
        _require(0 < receivers <= 4096 and samples > 0 and mask and not mask & ~7,
                 "Invalid W3DR receiver/sample/component count")
        _require(math.isfinite(dt) and dt > 0 and math.isfinite(first_time), "Invalid W3DR clock")
        channels = [c for c in range(3) if mask & (1 << c)]
        _require(payload_size == len(channels) * receivers * samples * 4, "W3DR payload count mismatch")
        _require(0 < metadata_size <= MAX_METADATA, "W3DR metadata exceeds 1 MiB")
        _require(96 + metadata_size + payload_size <= budget and 96 + 2 * metadata_size <= budget,
                 "W3DR data/metadata exceeds the read budget")
        _require(os.fstat(source.fileno()).st_size == 96 + metadata_size + payload_size,
                 "W3DR file length mismatch or trailing data")
        raw_metadata = source.read(metadata_size)
        _require(len(raw_metadata) == metadata_size and zlib.crc32(raw_metadata) == metadata_crc,
                 "W3DR metadata CRC32 mismatch")
        metadata = _metadata(raw_metadata, receivers, version)
        del raw_metadata
        _require(payload_size + _object_bytes(metadata) + 96 <= budget,
                 "Parsed W3DR metadata and sample arrays exceed the Python read budget")
        _require(not flags & 8 or 1 <= metadata["amplitude_unit_code"] <= 9,
                 "Known W3DR amplitude has an invalid unit code")
        if flags & 2:
            _require(all(t == first_time for t in metadata["trace_first_times"]), "Inconsistent uniform trace origins")
            _require(all(t == dt for t in metadata["trace_intervals"]), "Inconsistent uniform trace intervals")
        _require(all(t > 0 for t in metadata["trace_intervals"]), "Invalid W3DR per-trace interval")
        if metadata["record_kind"] == 0:
            _require(struct.pack("<d", metadata["original_dt"]) == struct.pack("<d", dt)
                     and struct.pack("<d", metadata["original_first_time"]) == struct.pack("<d", first_time)
                     and metadata["original_samples"] == samples, "Native W3DR provenance disagrees with fixed clock")
            _require(metadata["output_complete"] == bool(flags & 1)
                     and metadata["interpolation"] == NATIVE_INTERPOLATION, "Invalid native W3DR provenance")
        else:
            spec = metadata["output_sampling"]
            expected = (metadata["original_dt"] if spec["mode"] == 0 else
                        metadata["original_dt"] * spec["stride"] if spec["mode"] == 1 else spec["interval_s"])
            _require(flags & 2 and metadata["original_first_time"] == metadata["original_dt"]
                     and first_time == metadata["original_dt"] and dt == expected,
                     "Resampled W3DR clock disagrees with original sampling specification")
            _require(metadata["interpolation"] in (NATIVE_INTERPOLATION, LINEAR_INTERPOLATION), "Unknown W3DR interpolation")
            target = spec["target_samples"]
            _require(not target or samples <= target, "W3DR output count exceeds its target")
            _require(metadata["output_complete"] == (samples == target if target else bool(flags & 1)),
                     "W3DR output completion is inconsistent")
        values = {}
        crc = 0
        for component in channels:
            data = array.array("f", [0.0]) * (receivers * samples)
            _require(data.itemsize == 4, "Python platform does not provide IEEE float32 arrays")
            view = memoryview(data).cast("B")
            for start in range(0, len(view), 65536):
                block = view[start:min(start + 65536, len(view))]
                _require(source.readinto(block) == len(block), "Truncated W3DR sample payload")
                crc = zlib.crc32(block, crc)
            view.release()
            if sys.byteorder != "little":
                data.byteswap()
            values[component] = data
        _require(crc == payload_crc, "W3DR sample payload CRC32 mismatch")
        _require(not source.read(1), "Trailing W3DR data")
    return {"dt": dt, "first_time": first_time, "samples": samples,
            "receivers": receivers, "component_mask": mask,
            "source_complete": bool(flags & 1), "uniform_time": bool(flags & 2),
            "component_known": bool(flags & 4), "amplitude_unit_known": bool(flags & 8),
            "coordinates_in_metres": bool(flags & 16), "metadata": metadata,
            "values": values}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("path")
    args = parser.parse_args()
    result = read_w3dr(args.path)
    metadata = result["metadata"]
    print(json.dumps({"record_kind": "native" if metadata["record_kind"] == 0 else "resampled",
                      "dt": result["dt"], "first_time": result["first_time"],
                      "receivers": result["receivers"], "samples": result["samples"],
                      "components": list(result["values"]), "unit": metadata["amplitude_unit"],
                      "source_complete": result["source_complete"],
                      "output_complete": metadata["output_complete"]}, indent=2))


if __name__ == "__main__":
    main()
