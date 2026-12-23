# 结果目录与历史字段

[接口参考](README.md) · [结果分析与续算](../guide/results.md) · [History](../../src/kernel/optcore/history.cpp) · [快照实现](../../src/kernel/postprocess/snapshots.cpp)

## 迭代编号

新运行在结果父目录下创建 `<label>_TYYYYMMDD_HHMMSS`。`--output outputs` 直接指定父目录，弯曲任务省略该参数时采用任务中的 `outputs/03_bending_actuator`。

| 时点 | 初始迭代 | 第 N 次迭代 |
| --- | --- | --- |
| 开始日志 `Starting optimization step` | 0 | N−1 |
| 有限元模型、工况结果、目标、视图和历史表 | 1 | N |
| 设计更新后的控制网与材料场 | 1 | N |
| 下一次求解的历史行 | 2 | N+1 |

初始控制网另存为第 0 步。第 N 步快照记录本次求解使用的设计，第 N 步设计检查点用于下一次求解。控制网重建可能改变下一步的离散布局。

## 文件索引

下列路径均相对于单次运行目录。`N` 为从 1 开始的步号，`i` 为从 0 开始的曲面序号。

| 路径 | 数据 |
| --- | --- |
| `scripts/MAIN_SCRIPT_FOR_RESTART.morph` | 文件任务的有效定义，续算使用该副本 |
| `scripts/morphopt_assets/` | 任务直接引用的 Python、INP、STL、STEP 文件及 CPGEO 曲面、BSP 曲面和 SIMP 材料场初始文件 |
| `scripts/native_task.txt` | C++ 编译任务的标签，续算使用对应算例程序 |
| `log/history_record.csv` | 每次完整迭代一行，末行决定默认续算起点 |
| `log/morphopt.log`、`log/torchfea.log` | 优化与有限元求解日志 |
| `log/femodel&results/femodel_N.tfea` | 该步有限元模型 |
| `log/femodel&results/result_<工况名>_iter_N.tres` | 对应工况的静力结果，按模型哈希配对 |
| `log/femodel&results/load_cases.json` | 工况顺序 |
| `log/femodel&results/design_gradient_N.npz` | 目标对设计组件的总导数 |
| `log/views/iteration_000001.vtm` 与同名目录 | 第 1 步的多块数据索引和数据文件，步号至少六位 |
| `log/geometry/<部件名>/Surface-i_iter-N.cpgeo` | 更新后的 CPGEO 模型。BSP 使用同名 `.npz` |
| `log/materials/<材料名>/simp_material_iter_N.npz` | SIMP 控制场及网格参数 |
| `log/geometryupdater/<部件名>/`、`log/materialupdater/<材料名>/` | 各组件更新器的步长与状态 |

更新器目录中的 `step_length_N.npz` 保存步长上限。二次代理使用 `objectives/<目标名>/surrogate_N.npz` 保存 SR1 历史，自适应形状策略使用 `update_strategy/adaptive_weights_N.json` 保存松弛量与罚项标定状态。

## 历史记录

| CSV 列 | 类型与含义 |
| --- | --- |
| `iteration` | 已完成的迭代步号 |
| `objective` | 当前平衡状态下的物理目标值 |
| `metrics` | JSON 对象，含命名指标和 `objective_0` 等目标指标 |
| `time` | JSON 对象，`init`、`fea`、`sens`、`update` 分别记录模型准备、静力求解、灵敏度和更新耗时，单位为秒 |
| `num_elements`、`num_nodes` | 当前模型的单元数与节点数 |
| `optimizers` | 各更新器提供的历史数据，字段随更新器和策略而定 |

以下片段接收 Python 启动器返回的 `run_dir`，读取每步的目标值、第一项目标指标和求解时间。先用 CSV 解析器处理引号和逗号，再解码嵌套 JSON。

```python
import csv
import json

with (run_dir / "log/history_record.csv").open(encoding="utf-8", newline="") as stream:
    for row in csv.DictReader(stream):
        metrics = json.loads(row["metrics"])
        times = json.loads(row["time"])
        print(int(row["iteration"]), float(row["objective"]),
              metrics.get("objective_0"), times["fea"])
```

四项计时覆盖计算阶段，快照写入和最终存档另占时间。中断时结果目录可能已有下一个步号的部分文件，已完成步数以 CSV 为准。
