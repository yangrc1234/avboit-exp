# SPDX-License-Identifier: MIT
"""Verify the ordered shell's LUT exclusion, alpha blend and frost split on the GPU."""

from itertools import product
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

import numpy as np
from capture_utils import texture, view_depth


def main():
    root = Path(__file__).resolve().parents[2]
    with TemporaryDirectory() as tmp:
        folder = Path(tmp)

        def capture(*options):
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
                    *options,
                ],
                cwd=folder,
                check=True,
            )

        def read_lut():
            with (folder / "native-lut.rgba8").open("rb") as f:
                w, h, slices = map(int, np.fromfile(f, "<u4", 3))
                return np.fromfile(f, "u1").reshape(slices, h, w, 4)[..., :3]

        capture("--volume-extinction", "0.25")
        lut = read_lut()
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

        # Use the unobscured right shell to locate the *same geometry* in both dense-smoke captures.
        roi = np.s_[360:1080, 1600:2050]
        depth = texture(folder / "native-interface-depth.r32f", "<f4", 1)[roi][..., 0]
        y, x = np.nonzero(depth > 0)
        z = view_depth(depth[y, x])
        y, x = y + 360, x + 1600

        # Uniform opaque backing isolates transmission from surface light and the Gaussian footprint.
        # Take the centre of the single red pane (actor 3) and compare linear HDR against the bare backing.
        patch = np.s_[690:750, 2250:2290, :3]
        expected_t = np.array([0.90, 0.18, 0.07])

        def patch_rgb(name):
            return texture(folder / ("native-" + name), "<f2", 4)[patch].astype("f")

        sigma = texture(folder / "native-interface-sigma.r16f", "<f2", 1)
        assert np.all(sigma[patch[:2]] > 0)
        np.testing.assert_allclose(
            np.exp(-patch_rgb("total-tau.raw")).mean((0, 1)), expected_t, atol=0.001
        )
        def tint_edge():
            # Follow the green channel through the red / neutral seam, away from the outer silhouette.
            hdr = texture(folder / "native-composition.rgba16f", "<f2", 4)
            return hdr[720:1000, 2250:2270, 1].astype("f").mean(axis=1)

        cached = patch_rgb("background.rgba16f")
        frosted = patch_rgb("composition.rgba16f")
        soft_edge = tint_edge()
        capture("--no-frost", "--volume-extinction", "0.25")
        clear = patch_rgb("composition.rgba16f")
        sharp_edge = tint_edge()
        seam = int(np.argmax(np.diff(sharp_edge)))
        assert 10 < seam < len(sharp_edge) - 11
        jump = sharp_edge[seam + 1] - sharp_edge[seam]
        assert jump > .1
        assert soft_edge[seam] > sharp_edge[seam] + .1 * jump
        assert soft_edge[seam + 1] < sharp_edge[seam + 1] - .1 * jump
        capture("--hide-actor", "3", "--volume-extinction", "0.25")
        backing = patch_rgb("composition.rgba16f")
        assert np.min(backing) > 0.01
        for name, color in (("cached B", cached), ("clear", clear), ("frosted", frosted)):
            ratio = color / backing
            np.testing.assert_allclose(ratio, np.broadcast_to(expected_t, ratio.shape), atol=0.012)
            print(f"{name} pane: measured HDR transmission {ratio.mean((0, 1))}")

        # Interface selection depends on geometry and coverage even when smoke hides the shell.
        dense_frost = ("--volume-extinction", "128", "--volume-half-res", "--no-zero-depth")
        capture(*dense_frost)
        np.testing.assert_array_equal(
            texture(folder / "native-interface-depth.r32f", "<f4", 1)[roi][..., 0], depth
        )

        def shell_hdr():
            return texture(folder / "native-composition.rgba16f", "<f2", 4)[y, x, :3].astype("f")

        with_shell = shell_hdr()
        capture(*dense_frost, "--hide-actor", "2")
        frost_delta = np.abs(with_shell - shell_hdr()).max(axis=1)

        def snapshots(ys, xs):
            names = [
                "numerator.raw",
                "denominator.raw",
                "total-tau.raw",
                "back-numerator.raw",
                "composition.rgba16f",
            ]
            return {
                name: texture(folder / ("native-" + name), "<f2", 4)[ys, xs, :3] for name in names
            }

        for resolution, quads in product(
            ("--volume-half-res", "--volume-full-res"), ("--no-zero-depth", "--zero-depth")
        ):
            # Isolate ordered blending: hiding a frost interface would also change the smoke upsample.
            options = (
                "--volume-extinction",
                "128",
                "--no-frost",
                "--refraction-gain",
                "0",
                resolution,
                quads,
            )
            capture(*options)
            lut = read_lut()
            warp = np.fromfile(folder / "native-warp.u32", "<u4")
            v = np.clip(np.log1p(z) / np.log(81) * warp[0], 0, warp[0] - 0.0001)
            entry = warp[2 + v.astype(int)]
            mapped = (entry >> 3) + (v % 1) * (entry & 1)
            # All eight hardware filter taps are zero: no threshold or edge rounding ambiguity.
            x0 = np.floor((x + 0.5) * lut.shape[2] / 2560 - 0.5).astype(int)
            y0 = np.floor((y + 0.5) * lut.shape[1] / 1440 - 0.5).astype(int)
            z0 = mapped.astype(int)
            closed = np.ones_like(z0, dtype=bool)
            for dz, dy, dx in np.ndindex(2, 2, 2):
                closed &= (lut[np.minimum(z0 + dz, len(lut) - 1), y0 + dy, x0 + dx] == 0).all(
                    axis=1
                )
            assert closed.sum() > 5000, closed.sum()
            if resolution == "--volume-half-res" and quads == "--no-zero-depth":
                delta = frost_delta[closed]
                print(
                    f"Frost enabled, closed pixels: {np.count_nonzero(delta)}/{delta.size} changed, "
                    f"max HDR difference {delta.max():.5f}, mean {delta.mean():.5f}"
                )
            ys, xs = y[closed], x[closed]
            assert not texture(folder / "native-interface-depth.r32f", "<f4", 1)[ys, xs].any()
            shown = snapshots(ys, xs)
            capture(*options, "--hide-actor", "2")
            hidden = snapshots(ys, xs)
            for name in shown:
                assert np.array_equal(shown[name], hidden[name]), (
                    resolution,
                    name,
                    np.max(abs(shown[name] - hidden[name])),
                )
            print(
                f"{resolution} {quads}: {len(xs)} closed shell pixels matched with the actor hidden"
            )


if __name__ == "__main__":
    main()
