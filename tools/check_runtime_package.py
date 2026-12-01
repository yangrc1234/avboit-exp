# SPDX-License-Identifier: MIT
"""Check relocated runtime output against the source build from unrelated cwd."""
import argparse
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", type=Path, default=ROOT / "dist/avboit-exp")
    parser.add_argument("--reference", type=Path, default=ROOT / "bin/avboit_viewer.exe")
    parser.add_argument(
        "--sponza", action="store_true", help="Also test separately installed package assets"
    )
    args = parser.parse_args()
    viewers = [args.reference.resolve(), args.package.resolve() / "bin/avboit_viewer.exe"]
    fixtures = [
        [],
        ["--stress", "24", "--volume-lod", "0"],
        [
            "--stress",
            "24",
            "--volume-lod",
            "1",
            "--smoke-sequence",
            "@plume",
            "--smoke-frame",
            "80",
            "--smoke-paused",
            "--no-taa",
        ],
        ["--sparse-blur", "--emissive-balls", "--no-smoke"],
        ["--fixed-z", "--depth-budget", "16", "--render-width", "641", "--render-height", "385"],
        ["--stress", "6", "--protect-background", "--background-threshold", ".1"],
        ["--calibration-board", "--glass-sphere", "--no-smoke"],
    ]
    if args.sponza:
        fixtures.append(
            ["--donut-scene", "--glass-sphere", "--rgb-glass", "--sphere-roughness", ".4"]
        )
    with tempfile.TemporaryDirectory(prefix="avboit-relocated-") as scratch:
        directory = Path(scratch)
        for fixture in fixtures:
            results = []
            for viewer in viewers:
                result = subprocess.run(
                    [
                        str(viewer),
                        "--headless",
                        *(
                            (
                                str(viewer.parent / "textures/jangafx-plume.avol")
                                if a == "@plume"
                                else a
                            )
                            for a in fixture
                        ),
                    ],
                    cwd=directory,
                    capture_output=True,
                )
                if result.returncode:
                    raise RuntimeError((result.stdout + result.stderr).decode(errors="replace"))
                results.append(
                    (
                        (directory / "native-raster.ppm").read_bytes(),
                        (directory / "native-lut.rgba8").read_bytes(),
                    )
                )
            same_image = results[0][0] == results[1][0]
            if "@plume" in fixture and not same_image:
                # Classified bricks arrive in atomic-list order. Packed HDR blending rounds
                # each addition, so two draws of the same frozen volume can differ slightly.
                left = results[0][0].split(b"\n", 3)
                right = results[1][0].split(b"\n", 3)
                if left[:3] == right[:3] and len(left[3]) == len(right[3]):
                    delta = bytes(abs(a - b) for a, b in zip(left[3], right[3]))
                    same_image = max(delta) <= 12 and sum(delta) <= 0.05 * len(delta)
            if not same_image or results[0][1] != results[1][1]:
                raise AssertionError(f"Relocated image/LUT mismatch: {fixture}")
            print(f'Relocated image and LUT match: {fixture or "calibration"}', flush=True)
        result = subprocess.run(
            [str(viewers[1]), "--headless", "--sponza-path", str(directory / "missing.gltf")],
            cwd=directory,
            capture_output=True,
        )
        if result.returncode == 0 or b"Sponza not found:" not in result.stdout + result.stderr:
            raise AssertionError("Missing explicit asset path must fail with a useful message")
        print("Missing-asset diagnostic passed")


if __name__ == "__main__":
    main()
