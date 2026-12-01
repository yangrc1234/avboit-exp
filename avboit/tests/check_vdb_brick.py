# SPDX-License-Identifier: MIT
"""Splitting a uniform medium into more physical Q4 bricks must preserve optical depth."""
from pathlib import Path
import struct

import numpy as np

from capture_utils import texture
from check_vdb_compute import capture, root


def uniform_frame(folder: Path, dimensions, empty=False):
    folder.mkdir(parents=True, exist_ok=True)
    count = int(np.prod([(n + 3) // 4 for n in dimensions]))
    table = np.zeros(2 * ((count + 1) // 2), dtype="<u2")
    if not empty:
        # Two different record addresses and affine encodings of density 0.5.
        table[:count] = 1 + np.arange(count) % 2
    header = struct.pack("<8I", 1, *dimensions, 8, 8 + len(table) // 2, 0, 0)
    records = struct.pack("<ee", 0.25, 1.0) + bytes([0x55]) * 64
    records += struct.pack("<ee", 0.5, 0.5) + bytes(64)
    payload = header + table.tobytes() + records
    asset = folder / "uniform.avol"
    asset.write_bytes(
        struct.pack("<4s4IfI", b"AVOL", 1, 1, dimensions[0], 1, 60.0, len(payload) // 4)
        + payload
        + bytes(12)
    )
    return asset


if __name__ == "__main__":
    samples = []
    for label, size, empty in (
        ("coarse", (16, 16, 16), False),
        ("fine", (32, 32, 32), False),
        ("empty", (16, 16, 16), True),
    ):
        folder = root / "build" / "uniform-vdb-brick" / label
        asset = uniform_frame(folder, size, empty)
        flags = [
            "--vdb-mode",
            "reference",
            "--smoke-sequence",
            str(asset),
            "--smoke-frame",
            "0",
            "--volume-step",
            ".0125",
            "--volume-extinction",
            "1",
            "--no-volume-early-out",
            "--no-zero-depth",
        ]
        result = capture("single-brick-uniform-" + label, flags, sponza=False)
        samples.append(
            texture(result / "native-total-tau.raw", "<f2", 4)[..., 0].astype(np.float32)
        )
    coarse, fine, empty = samples
    assert np.isfinite(coarse).all() and coarse.max() > 0.1 and not empty.any()
    assert np.array_equal(coarse > 0, fine > 0)
    assert np.allclose(coarse, fine, atol=0.003, rtol=0.003)
    print("Uniform density, partial bricks, Q4 decoding and empty frame passed.")
