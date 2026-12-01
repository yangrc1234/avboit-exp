# SPDX-License-Identifier: MIT
"""Verify the ordered shell's LUT exclusion, alpha blend and frost split on the GPU."""

from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

import numpy as np
from capture_utils import texture


def main():
    root = Path(__file__).resolve().parents[2]
    with TemporaryDirectory() as tmp:
        folder = Path(tmp)
        subprocess.run(
            [
                root / "bin/avboit_viewer.exe",
                "--headless",
                "--stress",
                "35",
                "--accum-half",
                "--no-taa",
                "--render-width",
                "2560",
                "--render-height",
                "1440",
            ],
            cwd=folder,
            check=True,
        )
        with (folder / "native-lut.rgba8").open("rb") as f:
            w, h, slices = map(int, np.fromfile(f, "<u4", 3))
            lut = np.fromfile(f, "u1").reshape(slices, h, w, 4)[..., :3]
        # Rays through the AVBOIT control, the isolated ordered pair, and the foreground smoke volume.
        assert lut[:, 83:97, 90:99].min() < 255
        assert lut[:, 83:97, 156:165].min() == 255
        assert lut[:, 83:97, 220:229].min() < 255

        def center(name):
            return texture(folder / f"native-{name}.raw", "<f2", 4)[360:1080, 1160:1400, 0].astype(
                "f"
            )

        tau, d = center("total-tau"), center("denominator")
        assert (tau > 0.03).mean() > 0.5
        # T_scene = 1. Over-blending D must give 1 - product(1-alpha), while tau adds.
        assert np.max(np.abs(d + np.expm1(-tau))) < 0.005
        assert (center("back-numerator") > 0).mean() > 0.2


if __name__ == "__main__":
    main()
