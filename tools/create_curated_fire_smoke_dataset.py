from __future__ import annotations

import argparse
import csv
import math
import os
import shutil
from collections import Counter
from pathlib import Path

from PIL import Image, ImageDraw


IMG_EXTS = {".jpg", ".jpeg", ".png", ".bmp"}
CLASS_NAMES = ["fire", "smoke"]


def read_yolo_label(path: Path) -> list[tuple[int, float, float, float, float]]:
    boxes: list[tuple[int, float, float, float, float]] = []
    if not path.exists():
        return boxes
    for line in path.read_text(encoding="utf-8", errors="ignore").splitlines():
        parts = line.strip().split()
        if len(parts) < 5:
            continue
        try:
            cls = int(float(parts[0]))
            x, y, w, h = map(float, parts[1:5])
        except ValueError:
            continue
        boxes.append((cls, x, y, w, h))
    return boxes


def clean_boxes(
    boxes: list[tuple[int, float, float, float, float]],
    *,
    min_area: float = 0.00008,
) -> tuple[list[tuple[int, float, float, float, float]], int]:
    cleaned: list[tuple[int, float, float, float, float]] = []
    dropped = 0
    for cls, x, y, w, h in boxes:
        if cls not in (0, 1) or w <= 0 or h <= 0:
            dropped += 1
            continue
        x1 = max(0.0, x - w / 2.0)
        y1 = max(0.0, y - h / 2.0)
        x2 = min(1.0, x + w / 2.0)
        y2 = min(1.0, y + h / 2.0)
        nw = x2 - x1
        nh = y2 - y1
        if nw <= 0 or nh <= 0 or nw * nh < min_area:
            dropped += 1
            continue
        cleaned.append((cls, (x1 + x2) / 2.0, (y1 + y2) / 2.0, nw, nh))
    return cleaned, dropped


def write_yolo_label(path: Path, boxes: list[tuple[int, float, float, float, float]]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    lines = [f"{cls} {x:.6f} {y:.6f} {w:.6f} {h:.6f}" for cls, x, y, w, h in boxes]
    path.write_text("\n".join(lines) + ("\n" if lines else ""), encoding="utf-8")


def link_or_copy(src: Path, dst: Path) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    if dst.exists():
        dst.unlink()
    try:
        os.link(src, dst)
    except OSError:
        shutil.copy2(src, dst)


def iter_split_images(root: Path, split: str) -> list[tuple[Path, Path]]:
    img_dir = root / split / "images"
    lab_dir = root / split / "labels"
    items: list[tuple[Path, Path]] = []
    if not img_dir.exists():
        return items
    for img in sorted(img_dir.iterdir()):
        if img.suffix.lower() in IMG_EXTS:
            lab = lab_dir / f"{img.stem}.txt"
            if lab.exists():
                items.append((img, lab))
    return items


def rgb_features(img_path: Path) -> tuple[float, float, float, float, float]:
    im = Image.open(img_path).convert("RGB").resize((128, 128))
    pix = list(im.getdata())
    n = max(1, len(pix))
    green = sum(1 for r, g, b in pix if g > r * 1.12 and g > b * 1.12 and g > 70) / n
    sky = sum(1 for r, g, b in pix if b > 110 and g > 90 and r < 175 and b > r * 1.12) / n
    dark = sum(1 for r, g, b in pix if r + g + b < 120) / n
    orange = sum(1 for r, g, b in pix if r > 150 and 35 < g < 180 and b < 110 and r > g * 1.15) / n
    white = sum(1 for r, g, b in pix if r > 215 and g > 215 and b > 215) / n
    return green, sky, dark, orange, white


def dhash(img_path: Path, hash_size: int = 8) -> int:
    im = Image.open(img_path).convert("L").resize((hash_size + 1, hash_size))
    bits = 0
    pixels = list(im.getdata())
    for row in range(hash_size):
        for col in range(hash_size):
            left = pixels[row * (hash_size + 1) + col]
            right = pixels[row * (hash_size + 1) + col + 1]
            bits = (bits << 1) | (1 if left > right else 0)
    return bits


def hamming(a: int, b: int) -> int:
    return (a ^ b).bit_count()


def modelscope_score(img_path: Path, lab_path: Path) -> tuple[float, dict[str, float | int]]:
    raw = read_yolo_label(lab_path)
    boxes, dropped = clean_boxes(raw)
    if not boxes:
        return -999.0, {"dropped": dropped}
    areas = [w * h for _, _, _, w, h in boxes]
    med = sorted(areas)[len(areas) // 2]
    max_area = max(areas)
    cls = Counter(c for c, *_ in boxes)
    n = len(boxes)
    green, sky, dark, orange, white = rgb_features(img_path)

    # Purposefully conservative: keep near/mid-range, readable fire/smoke evidence,
    # avoid forest/sky-heavy far shots and huge smoke-column labels.
    score = 0.0
    score += 0.95 if cls[1] else 0.0  # compensate Roboflow's weak smoke coverage
    score += 0.55 if cls[0] else 0.0
    score += 0.70 if 0.006 <= med <= 0.14 else -0.80
    score += 0.45 if 0.015 <= max_area <= 0.38 else -0.70
    score += 0.35 if 1 <= n <= 6 else -0.12 * max(0, n - 6)
    score += 0.45 if orange > 0.012 else 0.0
    score += 0.25 if dark > 0.18 else 0.0
    score -= 2.0 * max(0.0, green - 0.13)
    score -= 2.0 * max(0.0, sky - 0.16)
    score -= 1.2 * max(0.0, white - 0.22)
    if max_area > 0.48:
        score -= 1.4
    if n > 10:
        score -= 1.2
    meta = {
        "boxes": n,
        "fire_boxes": cls[0],
        "smoke_boxes": cls[1],
        "median_area": med,
        "max_area": max_area,
        "green": green,
        "sky": sky,
        "dark": dark,
        "orange": orange,
        "white": white,
        "dropped": dropped,
    }
    return score, meta


def select_modelscope(root: Path, split: str, limit: int, min_score: float) -> list[dict]:
    ranked: list[dict] = []
    for img, lab in iter_split_images(root, split):
        score, meta = modelscope_score(img, lab)
        if score < min_score:
            continue
        ranked.append({"score": score, "img": img, "lab": lab, "meta": meta, "hash": dhash(img)})
    ranked.sort(key=lambda x: x["score"], reverse=True)

    selected: list[dict] = []
    smoke_quota = math.ceil(limit * 0.55)
    fire_quota = limit - smoke_quota
    smoke_count = 0
    fire_count = 0

    def too_similar(item: dict) -> bool:
        return any(hamming(item["hash"], other["hash"]) <= 7 for other in selected)

    for item in ranked:
        if len(selected) >= limit:
            break
        if too_similar(item):
            continue
        has_smoke = item["meta"].get("smoke_boxes", 0) > 0
        has_fire = item["meta"].get("fire_boxes", 0) > 0
        if has_smoke and smoke_count < smoke_quota:
            selected.append(item)
            smoke_count += 1
        elif has_fire and fire_count < fire_quota:
            selected.append(item)
            fire_count += 1

    # Fill any remaining slots from best diverse items.
    for item in ranked:
        if len(selected) >= limit:
            break
        if item in selected or too_similar(item):
            continue
        selected.append(item)
    return selected


def copy_dataset(base: Path, extra: Path, out: Path, train_extra: int, valid_extra: int, min_score: float) -> None:
    if out.exists():
        raise SystemExit(f"Output already exists, refusing to overwrite: {out}")
    out.mkdir(parents=True)

    manifest_rows: list[dict] = []
    summary = Counter()

    for split in ("train", "valid", "test"):
        for img, lab in iter_split_images(base, split):
            boxes, dropped = clean_boxes(read_yolo_label(lab))
            dst_img = out / split / "images" / img.name
            dst_lab = out / split / "labels" / f"{img.stem}.txt"
            link_or_copy(img, dst_img)
            write_yolo_label(dst_lab, boxes)
            summary[f"{split}_base_images"] += 1
            summary[f"{split}_base_boxes"] += len(boxes)
            summary[f"{split}_base_dropped"] += dropped
            manifest_rows.append(
                {
                    "source": "roboflow_base",
                    "split": split,
                    "image": str(img),
                    "out_image": str(dst_img),
                    "score": "",
                    "boxes": len(boxes),
                    "dropped": dropped,
                }
            )

    for split, limit in (("train", train_extra), ("valid", valid_extra)):
        selected = select_modelscope(extra, split, limit, min_score)
        for idx, item in enumerate(selected):
            img = item["img"]
            lab = item["lab"]
            boxes, dropped = clean_boxes(read_yolo_label(lab))
            stem = f"ms_{split}_{idx:04d}_{img.stem}"
            dst_img = out / split / "images" / f"{stem}{img.suffix.lower()}"
            dst_lab = out / split / "labels" / f"{stem}.txt"
            link_or_copy(img, dst_img)
            write_yolo_label(dst_lab, boxes)
            summary[f"{split}_modelscope_images"] += 1
            summary[f"{split}_modelscope_boxes"] += len(boxes)
            summary[f"{split}_modelscope_dropped"] += dropped
            row = {
                "source": "modelscope_selected",
                "split": split,
                "image": str(img),
                "out_image": str(dst_img),
                "score": f"{item['score']:.4f}",
                "boxes": len(boxes),
                "dropped": dropped,
            }
            row.update({k: item["meta"].get(k, "") for k in ["fire_boxes", "smoke_boxes", "median_area", "max_area", "green", "sky", "orange"]})
            manifest_rows.append(row)

    yaml_text = (
        f"path: {out.as_posix()}\n"
        "train: train/images\n"
        "val: valid/images\n"
        "test: test/images\n\n"
        "nc: 2\n"
        "names: ['fire', 'smoke']\n"
    )
    (out / "data.yaml").write_text(yaml_text, encoding="utf-8")

    with (out / "curation_manifest.csv").open("w", newline="", encoding="utf-8") as f:
        fieldnames = sorted({k for row in manifest_rows for k in row.keys()})
        writer = csv.DictWriter(f, fieldnames=fieldnames)
        writer.writeheader()
        writer.writerows(manifest_rows)

    report = ["LabGuardian curated fire/smoke dataset", "", f"base={base}", f"extra={extra}", f"out={out}", ""]
    report += [f"{k}: {v}" for k, v in sorted(summary.items())]
    (out / "curation_report.txt").write_text("\n".join(report) + "\n", encoding="utf-8")
    make_review_sheet(out, out / "selected_modelscope_preview.jpg")


def make_review_sheet(out: Path, dest: Path, max_items: int = 60) -> None:
    manifest = out / "curation_manifest.csv"
    rows = []
    with manifest.open(encoding="utf-8") as f:
        for row in csv.DictReader(f):
            if row.get("source", "").startswith("modelscope") and row.get("split") == "train":
                rows.append(row)
    rows = sorted(rows, key=lambda r: float(r.get("score") or 0.0), reverse=True)[:max_items]
    cols, cell_w, cell_h = 5, 250, 200
    sheet = Image.new("RGB", (cols * cell_w, math.ceil(len(rows) / cols) * cell_h), (28, 28, 28))
    sd = ImageDraw.Draw(sheet)
    colors = {0: (255, 80, 40), 1: (80, 180, 255)}
    for idx, row in enumerate(rows):
        img_path = Path(row["out_image"])
        lab_path = img_path.parent.parent / "labels" / f"{img_path.stem}.txt"
        im = Image.open(img_path).convert("RGB")
        w_img, h_img = im.size
        dr = ImageDraw.Draw(im)
        for cls, x, y, w, h in read_yolo_label(lab_path):
            x1 = (x - w / 2) * w_img
            y1 = (y - h / 2) * h_img
            x2 = (x + w / 2) * w_img
            y2 = (y + h / 2) * h_img
            color = colors.get(cls, (255, 255, 0))
            dr.rectangle([x1, y1, x2, y2], outline=color, width=max(2, w_img // 300))
            dr.text((max(0, x1), max(0, y1 - 12)), CLASS_NAMES[cls], fill=color)
        im.thumbnail((cell_w, cell_h - 34))
        r, c = divmod(idx, cols)
        sheet.paste(im, (c * cell_w + (cell_w - im.width) // 2, r * cell_h + 2))
        sd.text((c * cell_w + 4, r * cell_h + cell_h - 30), f'{idx:03d} s={row.get("score", "manual")} b={row["boxes"]}', fill=(240, 240, 240))
        sd.text((c * cell_w + 4, r * cell_h + cell_h - 15), img_path.name[:30], fill=(215, 215, 215))
    sheet.save(dest, quality=88)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--base", default=r"E:\Data\baidu\safety_project\datasets\fire and smoke.yolov8")
    ap.add_argument("--extra", default=r"E:\Data\baidu\safety_project\datasets\smoke_fire_yolo_v1")
    ap.add_argument("--out", default=r"E:\Data\baidu\safety_project\datasets\fire_smoke_curated_mix_v1")
    ap.add_argument("--train-extra", type=int, default=220)
    ap.add_argument("--valid-extra", type=int, default=44)
    ap.add_argument("--min-score", type=float, default=2.15)
    args = ap.parse_args()
    copy_dataset(Path(args.base), Path(args.extra), Path(args.out), args.train_extra, args.valid_extra, args.min_score)
    print(f"done: {args.out}")


if __name__ == "__main__":
    main()
