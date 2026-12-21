# 结果分析与续算

[使用指南](README.md) · [结果目录](../reference/archive.md) · [运行参数](../reference/cli.md)

## 迭代历史

从 **文件 → 打开优化结果目录** 选择同时包含 `log/` 和 `scripts/` 的单次运行目录。也可以将 `run` 输出的实际路径赋给 `run_dir` 后打开。

```sh
run_dir="outputs/03_bending_actuator_TYYYYMMDD_HHMMSS"
morphopt-ui --result "$run_dir"
```

结果页初始选择最新完成的迭代。先在历史表中选择目标和指标，再按同一步号核对几何与变形。弯曲算例中，目标越小，正压与负压的转角差越大。

| 分析目的 | 对照对象 |
| --- | --- |
| 某一步目标的物理含义 | 同步号的历史记录、几何视图和工况结果 |
| 内外壁间距与局部扭曲 | 分别显示外壁、内腔与控制网，结合剖视检查局部区域 |
| 更新前后的响应变化 | 相邻两步的同一工况、同一分量与相同视角 |
| 更新器实际输出 | 该步结束时归档的曲面或材料控制场 |

## 设计变量

**优化过程 → 设计变量**在同一视口显示各部件的曲面、曲面网格、控制点网格及 SIMP 材料密度场。顶部预设采用“组件名-预设名”的格式，例如 **actuator-整体曲面**、**actuator-曲面 0（控制点网格）** 和 **body-密度场**。多组件任务可通过 **全部组件-整体视图** 同时显示各部件的曲面与材料密度场。

选择预设后，图层列表同步显示勾选状态。手动勾选图层或修改显示参数后，预设切换为 **自定义**。各材料分别设置相对密度阈值、色图和透明度。多个密度场同时显示时，色标优先对应当前选中且启用色标的可见密度场。切换迭代步和导出动画时沿用当前图层组合。

## 有限元结果与导出

选择迭代后，通过 **分析 → 查看当前迭代有限元** 读取存档模型和工况。修改载荷后重新求解使用模型副本，原有优化记录保持原值。独立重算结果保存在临时目录中，需长期保留的数据应在切换任务或关闭窗口前导出。比较两种压力时，可固定视角并切换工况，分别检查位移和应力。

历史动画的 MP4 使用 H.264 与实色背景，GIF 可选透明背景。曲面交付可使用 STEP 文件。以下命令将第 1 步更新后的外壁转换成 STEP，输入路径以弯曲任务为例。

```sh
morphopt step "$run_dir/log/geometry/actuator/Surface-0_iter-1.cpgeo" outer.step
```

第 1 步的求解形状见 `log/views/iteration_000001.vtm`，可与同名数据目录一起载入 ParaView。`Surface-0_iter-1.cpgeo` 记录更新后的控制网，供第 2 步使用。

## 分支续算

假设首轮计算已完成第 1 步，以下命令保留原目录，在同级新目录内计算第 2 步。

```sh
morphopt resume "$run_dir" --device cpu --start-step 2 --iterations 1 --keep-original
```

Python 中可直接沿用[单步优化](workflow.md#python)返回的 `run_dir`。

```python
branch = morphopt.resume(run_dir, device="cpu", start_step=2,
                         iterations=1, keep_original=True)
morphopt.open_ui(result_dir=branch)
```

**原目录回退会清除旧结果。** 指定 `--start-step N` 并在原目录重算时，程序在启动计算前删除第 N 步及后续结果。对照实验宜选择 `--keep-original`，或在桌面程序中勾选 **在新目录续算，保留原结果**。

## 中断与恢复

常规续算省略 `--start-step`，起点为历史表最后一条已提交记录的下一步。`--iterations 5` 表示追加 5 步。求解中断时，可先核对 `log/morphopt.log` 的失败阶段与 `log/torchfea.log` 的工况收敛信息，再决定续算起点。迁移计算任务时，完整复制运行目录和 Python 回调依赖的外部模块。
