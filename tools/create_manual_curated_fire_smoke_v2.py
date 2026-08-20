from __future__ import annotations

import csv
import shutil
from pathlib import Path

from create_curated_fire_smoke_dataset import (
    clean_boxes,
    iter_split_images,
    link_or_copy,
    make_review_sheet,
    read_yolo_label,
    write_yolo_label,
)


BASE = Path(r"E:\Data\baidu\safety_project\datasets\fire and smoke.yolov8")
EXTRA = Path(r"E:\Data\baidu\safety_project\datasets\smoke_fire_yolo_v1")
OUT = Path(r"E:\Data\baidu\safety_project\datasets\fire_smoke_curated_mix_v2_manual_final")

# Manually reviewed from the generated contact sheets. This is intentionally
# small: these are used as scenario supplements, not as a replacement for the
# stronger Roboflow base distribution.
MANUAL_EXTRA_STEMS = [
    "fire_000086",
    "fire_000109",
    "fire_000976",
    "fire_000999",
    "fire_001442",
    "fire_001545",
    "fire_001756",
    "fire_001772",
    "fire_00539",
    "fire_00863",
    "fire_00874",
    "fire_00956",
    "fire_00989",
    "fire_01133",
    "fire_01139",
    "smoke_000021",
    "smoke_000078",
    "smoke_000099",
    "smoke_000150",
    "smoke_000469",
    "smoke_000592",
    "smoke_000610",
    "smoke_000711",
    "smoke_000790",
    "smoke_000797",
    "smoke_000976",
    "smoke_001015",
    "smoke_001091",
    "smoke_001092",
    "smoke_001103",
    "smoke_001125",
    "smoke_001142",
    "smoke_001160",
    "smoke_001211",
]


def find_extra_by_stem(stem: str) -> tuple[str, Path, Path] | None:
    for split in ("train", "valid"):
        for img, lab in iter_split_images(EXTRA, split):
            if img.stem == stem:
                return split, img, lab
    return None


def main() -> None:
    if OUT.exists():
        raise SystemExit(f"Output already exists, refusing to overwrite: {OUT}")
    OUT.mkdir(parents=True)
    rows: list[dict] = []
    report: list[str] = [
        "LabGuardian manual curated fire/smoke dataset v2",
        "",
        f"base={BASE}",
        f"extra={EXTRA}",
        f"out={OUT}",
        "",
    ]

    base_images = 0
    base_boxes = 0
    base_dropped = 0
    for split in ("train", "valid", "test"):
        for img, lab in iter_split_images(BASE, split):
            boxes, dropped = clean_boxes(read_yolo_label(lab))
            dst_img = OUT / split / "images" / img.name
            dst_lab = OUT / split / "labels" / f"{img.stem}.txt"
            link_or_copy(img, dst_img)
            write_yolo_label(dst_lab, boxes)
            base_images += 1
            base_boxes += len(boxes)
            base_dropped += dropped
            rows.append({"source": "roboflow_base", "split": split, "image": str(img), "out_image": str(dst_img), "boxes": len(boxes), "dropped": dropped})

    added = 0
    missing: list[str] = []
    for stem in MANUAL_EXTRA_STEMS:
        hit = find_extra_by_stem(stem)
        if not hit:
            missing.append(stem)
            continue
        src_split, img, lab = hit
        boxes, dropped = clean_boxes(read_yolo_label(lab))
        if not boxes:
            continue
        dst_stem = f"ms_manual_{added:03d}_{img.stem}"
        dst_img = OUT / "train" / "images" / f"{dst_stem}{img.suffix.lower()}"
        dst_lab = OUT / "train" / "labels" / f"{dst_stem}.txt"
        link_or_copy(img, dst_img)
        write_yolo_label(dst_lab, boxes)
        rows.append(
            {
                "source": "modelscope_manual",
                "split": "train",
                "source_split": src_split,
                "image": str(img),
                "out_image": str(dst_img),
                "boxes": len(boxes),
                "dropped": dropped,
            }
        )
        added += 1

    (OUT / "data.yaml").write_text(
        f"path: {OUT.as_posix()}\n"
        "train: train/images\n"
        "val: valid/images\n"
        "test: test/images\n\n"
        "nc: 2\n"
        "names: ['fire', 'smoke']\n",
        encoding="utf-8",
    )
    with (OUT / "curation_manifest.csv").open("w", newline="", encoding="utf-8") as f:
        fields = sorted({k for r in rows for k in r})
        writer = csv.DictWriter(f, fieldnames=fields)
        writer.writeheader()
        writer.writerows(rows)

    report += [
        f"base_images: {base_images}",
        f"base_boxes_cleaned: {base_boxes}",
        f"base_boxes_dropped_or_clipped_out: {base_dropped}",
        f"modelscope_manual_added_train_images: {added}",
        f"missing_manual_stems: {', '.join(missing) if missing else 'none'}",
    ]
    (OUT / "curation_report.txt").write_text("\n".join(report) + "\n", encoding="utf-8")
    make_review_sheet(OUT, OUT / "selected_modelscope_preview.jpg", max_items=80)
    print(f"done: {OUT}")


if __name__ == "__main__":
    main()
