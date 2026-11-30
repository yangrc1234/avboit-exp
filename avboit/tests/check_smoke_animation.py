# SPDX-License-Identifier: MIT
"""Check animation density and shadow captures across frames."""
from pathlib import Path
import subprocess
import json
import numpy as np
from PIL import Image
from capture_utils import texture

root = Path(__file__).resolve().parents[2]
out = root / "build/smoke-animation"
report = {}
for frame in (0.0, 3.5, 15.0, 30.5, 31.5):
    folder = out / str(frame)
    folder.mkdir(parents=True, exist_ok=True)
    args = [
        str(root / "bin/avboit_viewer.exe"),
        "--headless",
        "--sponza",
        "--stress",
        "24",
        "--baked-smoke",
        "--smoke-frame",
        str(frame),
        "--no-taa",
        "--no-zero-depth",
        "--volume-full-res",
        "--accum-half",
        "--volume-step",
        "0.1",
        "--volume-extinction",
        "8",
    ]
    p = subprocess.run(args, cwd=folder, capture_output=True, timeout=180)
    (folder / "run.log").write_bytes(p.stdout + p.stderr)
    assert p.returncode == 0, (frame, p.stderr)
    image = Image.open(folder / "native-raster.ppm")
    image.save(folder / "scene.png")
    tau = texture(folder / "native-total-tau.raw", "<f2", 4)
    assert all(np.isfinite(texture(folder / f"native-light-tau-{i}.f16", "<f2", 1)).all() for i in range(3))
    assert np.isfinite(tau).all()
    report[str(frame)] = dict(mean_tau=float(tau[..., :3].astype(np.float32).mean()))
assert report["0.0"]["mean_tau"] != report["15.0"]["mean_tau"]
(out / "report.json").write_text(json.dumps(report, indent=2))
print(json.dumps(report, indent=2))
