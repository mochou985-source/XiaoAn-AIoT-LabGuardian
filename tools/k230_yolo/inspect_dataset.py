from __future__ import annotations

import argparse
from collections import Counter
from pathlib import Path


IMAGE_EXTS = {".jpg", ".jpeg", ".png", ".bmp"}


def iter_images(path: Path):
    for p in path.rglob("*"):
        if p.is_file() and p.suffix.lower() in IMAGE_EXTS:
            yield p


def inspect_yolo_dataset(root: Path) -> int:
    print(f"dataset: {root}")
    if not root.exists():
        print("ERROR: dataset root does not exist")
        return 2

    total_bad = 0
    for split in ("train", "val", "test"):
        img_dir = root / split / "images"
        label_dir = root / split / "labels"
        images = sorted(iter_images(img_dir)) if img_dir.exists() else []
        labels = sorted(label_dir.glob("*.txt")) if label_dir.exists() else []

        image_stems = {p.stem for p in images}
        label_stems = {p.stem for p in labels}
        missing_labels = sorted(image_stems - label_stems)
        orphan_labels = sorted(label_stems - image_stems)

        cls_counter: Counter[int] = Counter()
        empty_labels = 0
        bad_lines = 0
        bad_files: list[str] = []

        for label in labels:
            lines = label.read_text(encoding="utf-8", errors="ignore").splitlines()
            non_empty = [line.strip() for line in lines if line.strip()]
            if not non_empty:
                empty_labels += 1
                continue
            for line in non_empty:
                parts = line.split()
                if len(parts) != 5:
                    bad_lines += 1
                    bad_files.append(str(label))
                    continue
                try:
                    cls = int(float(parts[0]))
                    vals = [float(x) for x in parts[1:]]
                except ValueError:
                    bad_lines += 1
                    bad_files.append(str(label))
                    continue
                if cls < 0 or any(v < 0 or v > 1 for v in vals):
                    bad_lines += 1
                    bad_files.append(str(label))
                    continue
                cls_counter[cls] += 1

        total_bad += bad_lines + len(missing_labels) + len(orphan_labels)
        print()
        print(f"[{split}]")
        print(f"  images        : {len(images)}")
        print(f"  labels        : {len(labels)}")
        print(f"  objects       : {sum(cls_counter.values())}")
        print(f"  classes       : {dict(sorted(cls_counter.items()))}")
        print(f"  empty labels  : {empty_labels}")
        print(f"  missing labels: {len(missing_labels)}")
        print(f"  orphan labels : {len(orphan_labels)}")
        print(f"  bad lines     : {bad_lines}")
        if bad_files:
            print("  sample bad    :")
            for p in sorted(set(bad_files))[:8]:
                print(f"    {p}")

    return 1 if total_bad else 0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--data-root",
        default=r"E:\Data\baidu\safety_project\datasets\fire_smoke",
        help="YOLO dataset root containing train/val/test folders",
    )
    args = parser.parse_args()
    return inspect_yolo_dataset(Path(args.data_root))


if __name__ == "__main__":
    raise SystemExit(main())
