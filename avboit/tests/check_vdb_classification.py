# SPDX-License-Identifier: MIT
"""Compare classified proxy coverage and glass-split accumulation against the per-step brick reference."""
import numpy as np

from capture_utils import texture
from check_vdb_brick import uniform_frame
from check_vdb_compute import capture, root


def render(flags):
    # Reuse one capture directory. Only the relevant channels are kept in RAM.
    folder = capture("classified-brick-scratch", flags, sponza=False)
    mode = flags[flags.index("--vdb-mode") + 1] if "--vdb-mode" in flags else "smooth"
    label = {"smooth": "Smooth", "detailed": "Detailed", "slab": "View-plane slab",
             "vertex-low": "vertex Low / single draw", "reference": "per-step reference"}[mode]
    assert label + " lighting" in (folder / "run.log").read_text(), mode
    if mode == "slab":
        args = np.fromfile(folder / "native-brick-draw-args.u32", dtype="<u4")
        assert args.size == 10 and args[1] > 0 and args[6] > 0, args
        records = np.fromfile(folder / "native-slab-list.u32", dtype="<u4").reshape(-1, 4)
        slabs = records[-int(args[6]):]
        for block in np.unique(slabs[:, 0]):
            slices = slabs[slabs[:, 0] == block]
            assert np.all(slices[:, 1] == slices[0, 1]) and slices[0, 1] <= 1
            intervals = slices[:, 2:].view("<f4")
            intervals = intervals[np.argsort(intervals[:, 0])]
            assert np.all(intervals[:, 1] > intervals[:, 0])
            assert np.array_equal(intervals[1:, 0], intervals[:-1, 1])
    return [texture(folder / f"native-{name}.raw", "<f2", 4)[..., :3].astype(np.float32)
            for name in ("total-tau", "denominator", "back-numerator")]


def check():
    sequence = root / "build" / "uniform-vdb-brick" / "classifier"
    uniform_frame(sequence, (18, 22, 26))
    flags = ["--stress", "25", "--smoke-sequence", str(sequence), "--smoke-frame", "0",
             "--volume-step", ".0125", "--volume-extinction", "1", "--no-zero-depth",
             "--no-volume-early-out", "--no-taa"]
    for resolution in ("--volume-half-res", "--volume-full-res"):
        reference = render(flags + [resolution, "--vdb-mode", "reference"])
        assert reference[0].max() > .1 and reference[2].max() > 0
        default = render(flags + [resolution])
        for mode in ("smooth", "vertex-low", "detailed", "slab"):
            actual = render(flags + [resolution, "--vdb-mode", mode])
            # Atomic list ordering can reorder FP16 additions between otherwise identical draws.
            if mode in ("smooth", "vertex-low"):
                for a, b in zip(default, actual):
                    diff = np.abs(a - b)
                    assert diff.mean() < .0005 and diff.max() < .035, (resolution, mode, diff.max())
            assert all(np.isfinite(target).all() and (target >= 0).all() for target in actual)
            # Midpoint integration and the jittered reference lattice can differ by one step per run.
            one_step_tau = .5 * .0125
            diff = np.abs(actual[0] - reference[0])
            assert diff.mean() < one_step_tau and diff.max() < 4 * one_step_tau, (resolution, mode, diff.max())
            assert np.all(actual[0][reference[0] > 4 * one_step_tau] > 0)
            assert np.any(reference[2] > .05) and np.all(actual[2][reference[2] > .05] > 0)
    print("Q4 rendering modes preserve smoke and glass-split coverage at both resolutions.")


if __name__ == "__main__":
    check()
