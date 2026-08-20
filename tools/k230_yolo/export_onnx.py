from __future__ import annotations

import argparse
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser(description="Export trained YOLO model to ONNX for K230 conversion workflow.")
    parser.add_argument(
        "--weights",
        default=r"E:\Data\baidu\safety_project\runs\k230_yolo\fire_smoke_yolov8n_512\weights\best.pt",
    )
    parser.add_argument("--imgsz", type=int, default=512)
    parser.add_argument("--opset", type=int, default=12)
    parser.add_argument("--simplify", action="store_true")
    args = parser.parse_args()

    from ultralytics import YOLO

    weights = Path(args.weights)
    if not weights.exists():
        raise FileNotFoundError(f"weights not found: {weights}")

    model = YOLO(str(weights))
    result = model.export(
        format="onnx",
        imgsz=args.imgsz,
        opset=args.opset,
        simplify=args.simplify,
        dynamic=False,
    )
    print(f"ONNX exported: {result}")
    print("Next step for K230: convert ONNX to kmodel with the CanMV/K230 nncase toolchain.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
