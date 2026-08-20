# K230 YOLO 训练说明

## 路径原则

C 盘空间紧张，所以脚本默认只把训练输出、权重、抽样数据集写到：

`E:\Data\baidu\safety_project`

默认路径：

- 原始数据集：`E:\Data\baidu\safety_project\datasets\fire_smoke`
- 抽样数据集：`E:\Data\baidu\safety_project\datasets\fire_smoke_subset`
- 预训练权重：`E:\Data\baidu\safety_project\models\yolov8n.pt`
- 训练输出：`E:\Data\baidu\safety_project\runs\k230_yolo`

## 推荐训练顺序

先检查数据：

```powershell
cd /d E:\Data\baidu\safety_project
python scripts\inspect_dataset.py
```

如果整集训练容易崩，先抽小集：

```powershell
cd /d E:\Data\baidu\safety_project
python scripts\make_yolo_subset.py
```

先跑 3 个 epoch 验证环境和显存：

```powershell
cd /d E:\Data\baidu\safety_project
python scripts\train_yolo_fire_smoke.py --preflight --data E:\Data\baidu\safety_project\datasets\fire_smoke_subset\data.yaml
```

小集能跑通后，再跑完整集：

```powershell
cd /d E:\Data\baidu\safety_project
python scripts\train_yolo_fire_smoke.py
```

如果 CUDA OOM：

```powershell
cd /d E:\Data\baidu\safety_project
python scripts\train_yolo_fire_smoke.py --batch 2
python scripts\train_yolo_fire_smoke.py --batch 2 --imgsz 416
```

导出 ONNX：

```powershell
cd /d E:\Data\baidu\safety_project
python scripts\export_onnx.py
```

## 后续数据集扩展方向

现在已有数据集只有：

- fire
- smoke

为了让作品更像“实验室巡检”，后续建议扩展到：

- 人员检测：person
- 安全帽/护目镜/实验服/手套：PPE 合规
- 危险动作：未佩戴防护、靠近危险区域
- 实验室目标：仪器、试剂瓶、明火、烟雾、门禁区域

K230 端最终建议先做轻量模型：

- 第一阶段：fire/smoke 两类，先部署跑通
- 第二阶段：加 person/PPE，形成巡检事件
- 第三阶段：P4 融合 K230 视觉结果、传感器风险指数和门禁状态
