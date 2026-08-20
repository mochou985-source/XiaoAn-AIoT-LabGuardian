from __future__ import annotations

import subprocess
import sys
from pathlib import Path


ROOT = Path(r"E:\Data\baidu\safety_project")
SUBSET_YAML = ROOT / "datasets" / "fire_smoke_subset" / "data.yaml"
SUBSET_SCRIPT = ROOT / "scripts" / "make_yolo_subset.py"
TRAIN_SCRIPT = ROOT / "scripts" / "train_yolo_fire_smoke.py"


def run(cmd: list[str]) -> None:
    print("\n$", " ".join(cmd))
    subprocess.run(cmd, cwd=str(ROOT), check=True)


def main() -> int:
    if not SUBSET_YAML.exists():
        print("fire_smoke_subset not found, creating it first...")
        run([sys.executable, str(SUBSET_SCRIPT)])

    run([
        sys.executable,
        str(TRAIN_SCRIPT),
        "--preflight",
        "--data",
        str(SUBSET_YAML),
    ])
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
