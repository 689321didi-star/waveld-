"""Independent Python/C++ W3DR interoperability and corruption checks."""
import importlib.util
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib


def main():
    sys.dont_write_bytecode = True
    spec = importlib.util.spec_from_file_location("read_w3dr", Path(__file__).resolve().parents[1] / "tools" / "read_w3dr.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    with tempfile.TemporaryDirectory(prefix="wave3d-python-w3dr-") as directory:
        path = Path(directory) / "cpp_raw.w3dr"
        subprocess.run([sys.argv[1], "--write-fixture", str(path)], check=True)
        record = module.read_w3dr(path)
        assert record["receivers"] == 3 and record["samples"] == 521
        assert record["dt"] == float(struct.unpack("<f", struct.pack("<f", .2))[0]) * 1e-3
        assert record["first_time"] == record["dt"] and not record["source_complete"]
        assert record["metadata"]["component_name"] == "Velocity 原始"
        assert record["metadata"]["world_origin"] == (500000.123456789, 4000000.987654321)
        assert record["metadata"]["trace_ids"] == [-3, 17, 405]
        assert record["metadata"]["output_sampling"]["stride"] == 3
        patterns = [0x80000000, 0x3f800001, 0x00000001, 0x7f7fffff, 0xff7fffff,
                    0x7fc12345, 0x7f800001, 0x7f800000, 0xff800000]
        for component, values in record["values"].items():
            actual = struct.unpack("<" + "I" * len(values), values.tobytes())
            assert all(value == patterns[(i + component) % len(patterns)] for i, value in enumerate(actual))
        original = path.read_bytes()
        for offset in (48, 96, len(original) - 1):
            broken = bytearray(original)
            broken[offset] ^= 1
            path.write_bytes(broken)
            try:
                module.read_w3dr(path)
            except ValueError:
                pass
            else:
                raise AssertionError("Python reader accepted CRC corruption")
        broken = bytearray(original)
        struct.pack_into("<I", broken, 8, 99)
        struct.pack_into("<I", broken, 80, 0)
        struct.pack_into("<I", broken, 80, zlib.crc32(broken[:96]))
        path.write_bytes(broken)
        try:
            module.read_w3dr(path)
        except ValueError:
            pass
        else:
            raise AssertionError("Python reader accepted an unknown version")
        surface_path = Path(directory) / "cpp_surface.w3dr"
        subprocess.run([sys.argv[1], "--write-surface-fixture", str(surface_path)], check=True)
        surface = module.read_w3dr(surface_path)
        assert surface["metadata"]["source_kind"] == 1
        assert surface["metadata"]["surface_load"]["traction_z_pa"] == -10000
        assert surface["metadata"]["surface_load"]["width_x_m"] == 43.1
        # Corrupt contact geometry while repairing both CRCs: the reader must
        # reject physical metadata, not merely notice checksum damage.
        invalid_surface = bytearray(surface_path.read_bytes())
        metadata_size = struct.unpack_from("<Q", invalid_surface, 16)[0]
        struct.pack_into("<d", invalid_surface, 96 + metadata_size - 40, 1e6)
        struct.pack_into("<I", invalid_surface, 72, zlib.crc32(invalid_surface[96:96 + metadata_size]))
        struct.pack_into("<I", invalid_surface, 80, 0)
        struct.pack_into("<I", invalid_surface, 80, zlib.crc32(invalid_surface[:96]))
        surface_path.write_bytes(invalid_surface)
        try:
            module.read_w3dr(surface_path)
        except ValueError:
            pass
        else:
            raise AssertionError("Python reader accepted an out-of-grid surface contact")
        sampled_path = Path(directory) / "cpp_resampled.w3dr"
        subprocess.run([sys.argv[1], "--write-sampled-fixture", str(sampled_path)], check=True)
        sampled = module.read_w3dr(sampled_path)
        assert sampled["metadata"]["record_kind"] == 1
        assert sampled["dt"] == .0002505 and sampled["samples"] == 300
        assert sampled["first_time"] == record["dt"]
        assert sampled["metadata"]["original_dt"] == record["dt"]
        assert sampled["metadata"]["original_samples"] == 521
        assert sampled["metadata"]["output_complete"] and not sampled["source_complete"]
        for component, values in sampled["values"].items():
            for receiver in range(3):
                for index in (0, 1, 255, 256, 299):
                    expected = index * .0002505 / record["dt"] + component * 1000 + .125
                    assert abs(values[receiver * 300 + index] - expected) < 1e-3
    print("PASS independent Python W3DR reader: C++ IEEE bits, binary64 clocks, UTF-8, survey metadata and CRCs")


if __name__ == "__main__":
    main()
