from __future__ import annotations

import subprocess
import sys
from pathlib import Path


ROOT = Path(r"E:\Data\baidu\safety_project")
TRAIN_SCRIPT = ROOT / "scripts" / "train_yolo_fire_smoke.py"


def main() -> int:
    subprocess.run(
        [
            sys.executable,
            str(TRAIN_SCRIPT),
            "--resume",
            "--batch",
            "1",
            "--imgsz",
            "416",
            "--low-mem",
        ],
        cwd=str(ROOT),
        check=True,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
