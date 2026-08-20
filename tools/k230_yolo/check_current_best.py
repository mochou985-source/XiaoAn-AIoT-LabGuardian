from __future__ import annotations

from pathlib import Path


ROOT = Path(r"E:\Data\baidu\safety_project")
RUN = ROOT / "runs" / "k230_yolo" / "fire_smoke_yolov8n_512"
BEST = RUN / "weights" / "best.pt"
LAST = RUN / "weights" / "last.pt"
RESULTS = RUN / "results.csv"


def main() -> int:
    print(f"run dir : {RUN}")
    for p in (BEST, LAST, RESULTS):
        if p.exists():
            print(f"exists  : {p} ({p.stat().st_size / 1024 / 1024:.2f} MB)")
        else:
            print(f"missing : {p}")

    if RESULTS.exists():
        lines = RESULTS.read_text(encoding="utf-8", errors="ignore").strip().splitlines()
        if len(lines) >= 2:
            print("\nlast result row:")
            print(lines[-1])

    if BEST.exists():
        import torch

        ckpt = torch.load(str(BEST), map_location="cpu")
        print("\ncheckpoint ok")
        print(f"epoch        : {ckpt.get('epoch')}")
        print(f"best_fitness : {ckpt.get('best_fitness')}")
        args = ckpt.get("train_args") or {}
        print(f"data         : {args.get('data')}")
        print(f"imgsz        : {args.get('imgsz')}")
        print(f"classes      : fire, smoke")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
