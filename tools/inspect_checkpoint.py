"""Inspect W3DC v1 metadata and independently verify both CRC32 checksums."""
import argparse
import json
from pathlib import Path
import struct
import zlib


def inspect(path):
    with Path(path).open("rb") as source:
        header = bytearray(source.read(192))
        if len(header) != 192 or header[:8] != b"W3DCHK1\0":
            raise ValueError("Invalid checkpoint header")
        u32 = lambda offset: struct.unpack_from("<I", header, offset)[0]
        u64 = lambda offset: struct.unpack_from("<Q", header, offset)[0]
        real = lambda offset: struct.unpack_from("<d", header, offset)[0]
        if u32(8) != 1 or u32(12) != 192:
            raise ValueError("Unknown checkpoint version")
        expected_crc = u32(116)
        struct.pack_into("<I", header, 116, 0)
        if zlib.crc32(header) != expected_crc:
            raise ValueError("Header CRC mismatch")
        if not 24 <= u64(104) <= 65560:
            raise ValueError("Invalid context length")
        context = source.read(u64(104))
        if len(context) != u64(104) or struct.unpack_from("<Q", context, 16)[0] != len(context) - 24:
            raise ValueError("Invalid context")
        crc, count = zlib.crc32(context), len(context)
        while block := source.read(65536):
            crc, count = zlib.crc32(block, crc), count + len(block)
        if count != u64(64) or crc != u32(112):
            raise ValueError("Payload length/CRC mismatch")
        return {"version": 1, "completed_steps": u64(16), "total_steps": u64(24),
                "allocated_cells": u64(32), "receivers": u64(40), "dt_s": real(48),
                "spatial_order": u32(56), "propagation_precision": u32(60),
                "input_sha256": bytes(header[72:104]).hex(), "allocated": [u64(120), u64(128), u64(136)],
                "halo": u64(144), "copied_receiver_values": u64(152),
                "stress_time_s": real(160), "velocity_time_s": real(168), "source_kind": u32(176),
                "time_order": u32(180), "shot_id": struct.unpack_from("<Q", context, 0)[0],
                "output_cursor": struct.unpack_from("<Q", context, 8)[0],
                "output_identity": context[24:].decode("utf-8"), "file_bytes": 192 + count, "crc_verified": True}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkpoint")
    print(json.dumps(inspect(parser.parse_args().checkpoint), indent=2, ensure_ascii=False))
