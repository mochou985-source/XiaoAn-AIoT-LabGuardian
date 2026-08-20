from __future__ import annotations

import argparse
import os
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser(description="Train a lightweight YOLO fire/smoke model for K230 follow-up deployment.")
    parser.add_argument("--data", default=r"E:\Data\baidu\safety_project\datasets\fire_smoke\data.yaml")
    parser.add_argument(
        "--model",
        default=r"E:\Data\baidu\safety_project\models\yolov8n.pt",
        help="Put pretrained weights on E: drive. Use yolov8n.pt first; try yolov8s.pt only after n runs stably.",
    )
    parser.add_argument("--epochs", type=int, default=80)
    parser.add_argument("--imgsz", type=int, default=512, help="512 is safer for 6GB GPU and K230 deployment. Try 640 later.")
    parser.add_argument("--batch", type=int, default=4, help="Use 2 if CUDA OOM still happens.")
    parser.add_argument("--device", default="0", help="0 for NVIDIA GPU, cpu for CPU.")
    parser.add_argument("--workers", type=int, default=0, help="0 is slower but most stable on Windows.")
    parser.add_argument("--project", default=r"E:\Data\baidu\safety_project\runs\k230_yolo")
    parser.add_argument("--name", default="fire_smoke_yolov8n_512")
    parser.add_argument("--patience", type=int, default=25)
    parser.add_argument("--resume", action="store_true")
    parser.add_argument("--low-mem", action="store_true", help="Disable heavy augmentations for low system-memory recovery.")
    parser.add_argument("--preflight", action="store_true", help="Run 3 epochs only to verify environment and memory.")
    args = parser.parse_args()

    # Keep generated files away from C: drive.
    work_root = Path(r"E:\Data\baidu\safety_project")
    (work_root / "runs").mkdir(parents=True, exist_ok=True)
    (work_root / "models").mkdir(parents=True, exist_ok=True)
    os.chdir(work_root)

    # Reduce CUDA memory fragmentation on small laptop GPUs.
    os.environ.setdefault("PYTORCH_CUDA_ALLOC_CONF", "expandable_segments:True")
    # Avoid duplicated OpenMP runtime crashes in some Windows conda environments.
    os.environ.setdefault("KMP_DUPLICATE_LIB_OK", "TRUE")

    from ultralytics import YOLO
    import torch

    data = Path(args.data)
    if not data.exists():
        raise FileNotFoundError(f"data.yaml not found: {data}")

    print(f"torch          : {torch.__version__}")
    print(f"cuda available : {torch.cuda.is_available()}")
    if torch.cuda.is_available():
        print(f"gpu            : {torch.cuda.get_device_name(0)}")
        free, total = torch.cuda.mem_get_info()
        print(f"gpu memory     : free={free/1024**3:.2f}GB total={total/1024**3:.2f}GB")

    epochs = 3 if args.preflight else args.epochs
    name = args.name + ("_preflight" if args.preflight else "")

    if args.resume:
        last_pt = Path(args.project) / args.name / "weights" / "last.pt"
        if not last_pt.exists():
            raise FileNotFoundError(f"resume checkpoint not found: {last_pt}")
        safe_pt = last_pt.with_name("last_resume_safe.pt")
        import torch
        ckpt = torch.load(str(last_pt), map_location="cpu")
        train_args = dict(ckpt.get("train_args") or {})
        train_args["batch"] = max(1, args.batch)
        train_args["amp"] = False
        train_args["cache"] = False
        train_args["workers"] = 0
        train_args["imgsz"] = args.imgsz
        if args.low_mem:
            train_args["mosaic"] = 0.0
            train_args["erasing"] = 0.0
            train_args["auto_augment"] = None
            train_args["scale"] = 0.1
            train_args["translate"] = 0.02
            train_args["degrees"] = 0.0
        train_args["project"] = args.project
        train_args["name"] = args.name
        train_args["save_dir"] = str(Path(args.project) / args.name)
        ckpt["train_args"] = train_args
        torch.save(ckpt, str(safe_pt))
        print(f"resuming from  : {safe_pt}")
        print(f"resume batch   : {train_args['batch']}")
        print(f"resume amp     : {train_args['amp']}")
        # Ultralytics resume reuses the checkpoint args and may still run an
        # extra AMP self-check model. On 6GB laptop GPUs this check can OOM
        # before real training starts, so force the check result to False.
        import ultralytics.engine.trainer as trainer_mod
        import ultralytics.utils.checks as checks_mod
        checks_mod.check_amp = lambda model: False
        trainer_mod.check_amp = lambda model: False
        model = YOLO(str(safe_pt))
        # Disable AMP during resume to avoid Ultralytics' extra AMP check model
        # allocation causing CUDA OOM on 6GB laptop GPUs.
        model.train(resume=True, amp=False)
        out = Path(args.project) / args.name / "weights" / "best.pt"
        print(f"\nBest model: {out}")
        return 0

    model_path = Path(args.model)
    if not model_path.exists():
        raise FileNotFoundError(
            f"pretrained weights not found: {model_path}\n"
            "Put yolov8n.pt under E:\\Data\\baidu\\safety_project\\models, "
            "or pass --model with an existing local .pt path."
        )

    model = YOLO(str(model_path))
    model.train(
        data=str(data),
        epochs=epochs,
        imgsz=args.imgsz,
        batch=args.batch,
        device=args.device,
        workers=args.workers,
        project=args.project,
        name=name,
        exist_ok=True,
        resume=args.resume,
        cache=False,
        amp=True,
        cos_lr=True,
        close_mosaic=10,
        mosaic=0.15,
        mixup=0.0,
        copy_paste=0.0,
        hsv_h=0.015,
        hsv_s=0.6,
        hsv_v=0.35,
        degrees=5.0,
        translate=0.08,
        scale=0.35,
        fliplr=0.5,
        lr0=0.001,
        lrf=0.01,
        warmup_epochs=3,
        patience=args.patience,
        save=True,
        val=True,
        plots=True,
        verbose=True,
    )

    out = Path(args.project) / name / "weights" / "best.pt"
    print(f"\nBest model: {out}")
    print("If CUDA OOM occurs: rerun with --batch 2, then --imgsz 416 if needed.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
