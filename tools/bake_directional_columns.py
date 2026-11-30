# SPDX-License-Identifier: MIT
"""Bake 8-cubed, six-direction optical columns for a smoke sequence."""
import argparse
from pathlib import Path
import struct

import numpy as np

from bake_smoke_ao import density_grid


def columns(density):
    if any(n % 8 for n in density.shape):
        raise ValueError("Source dimensions must be multiples of eight")
    z, y, x = (n // 8 for n in density.shape)
    result = []
    for axis in (2, 1, 0):  # X+, X-, Y+, Y-, Z+, Z-
        neg = np.cumsum(density, axis=axis) - .5 * density
        pos = density.sum(axis=axis, keepdims=True) - neg
        for field in (pos, neg):
            result.append(field.reshape(8, z, 8, y, 8, x).mean(axis=(1, 3, 5)) / density.shape[axis])
    return np.stack(result)


def bake(sequence):
    count = int((sequence / "sequence.txt").read_text().split()[0])
    paths = [sequence / f"{i+1}.bin" for i in range(count)]
    column_scale = max(1e-8, max(float(columns(density_grid(p)).max()) for p in paths))
    header = struct.Struct("<4s4If")
    with (sequence / "columns.r8").open("wb") as oc:
        oc.write(header.pack(b"VOC2", count, 8, 8, 48, column_scale))
        for path in paths:
            oc.write(np.rint(columns(density_grid(path)) * (255 / column_scale)).clip(0, 255).astype("u1").tobytes())
    print(f"{count} frames, 3072 bytes of directional occlusion per frame")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sequence", type=Path)
    bake(parser.parse_args().sequence)
