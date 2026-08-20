from __future__ import annotations

import argparse
import random
import shutil
from pathlib import Path


IMAGE_EXTS = {".jpg", ".jpeg", ".png", ".bmp"}


def images_in(path: Path):
    return sorted(p for p in path.iterdir() if p.is_file() and p.suffix.lower() in IMAGE_EXTS)


def copy_split(src_root: Path, dst_root: Path, split: str, max_images: int, seed: int) -> None:
    src_img = src_root / split / "images"
    src_lab = src_root / split / "labels"
    dst_img = dst_root / split / "images"
    dst_lab = dst_root / split / "labels"
    dst_img.mkdir(parents=True, exist_ok=True)
    dst_lab.mkdir(parents=True, exist_ok=True)

    imgs = images_in(src_img)
    rng = random.Random(seed + hash(split) % 1000)
    rng.shuffle(imgs)
    chosen = imgs[: min(max_images, len(imgs))]

    for img in chosen:
        lab = src_lab / f"{img.stem}.txt"
        shutil.copy2(img, dst_img / img.name)
        if lab.exists():
            shutil.copy2(lab, dst_lab / lab.name)
        else:
            (dst_lab / f"{img.stem}.txt").write_text("", encoding="utf-8")
    print(f"{split}: copied {len(chosen)} images")


def main() -> int:
    parser = argparse.ArgumentParser(description="Create a smaller YOLO dataset subset for quick training tests.")
    parser.add_argument("--src", default=r"E:\Data\baidu\safety_project\datasets\fire_smoke")
    parser.add_argument("--dst", default=r"E:\Data\baidu\safety_project\datasets\fire_smoke_subset")
    parser.add_argument("--train", type=int, default=2000)
    parser.add_argument("--val", type=int, default=300)
    parser.add_argument("--test", type=int, default=200)
    parser.add_argument("--seed", type=int, default=42)
    args = parser.parse_args()

    src = Path(args.src)
    dst = Path(args.dst)
    if not src.exists():
        raise FileNotFoundError(src)
    dst.mkdir(parents=True, exist_ok=True)

    copy_split(src, dst, "train", args.train, args.seed)
    copy_split(src, dst, "val", args.val, args.seed)
    copy_split(src, dst, "test", args.test, args.seed)

    (dst / "data.yaml").write_text(
        "names:\n"
        "- fire\n"
        "- smoke\n"
        "nc: 2\n"
        f"path: {dst}\n"
        "train: train/images\n"
        "val: val/images\n"
        "test: test/images\n",
        encoding="utf-8",
    )
    print(f"subset ready: {dst}")
    print(f"data yaml   : {dst / 'data.yaml'}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
