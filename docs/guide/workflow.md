# 弯曲驱动器单步优化

[使用指南](README.md) · [命令行与 Python](../reference/cli.md)

[03_bending_actuator.morph](../../example/03_bending_actuator.morph) 描述一根底端固定、内部带封闭空腔的驱动器。正压与负压分别作用于内腔。优化器调整外壁和内腔的形状，增大两个工况下末端绕 Y 轴的转角差。

一次外层迭代包含两个工况的静力求解、一次目标与灵敏度计算，以及一次设计更新。**第 1 步给出初始设计的响应，第 2 步给出首次更新后的响应。** 两步之间的目标差反映首次设计更新的效果。

## 运行环境

仓库中的命令以项目根目录为工作目录。已发布版本可通过 `python -m pip install morphopt` 安装。当前开发版的原生依赖和构建选项见[源码构建](../../README.zh-CN.md#从源码构建)。单独下载任务文件时，将下文的 `example/03_bending_actuator.morph` 换成实际路径。

| 入口 | 环境 | 操作范围 |
| --- | --- | --- |
| 独立桌面程序 | 解压后的完整桌面目录 | 编辑任务、预览模型、查看存档和导出结果 |
| 桌面程序与优化内核 | 同目录下的 `morphopt` 或 `MORPHOPT_EXECUTABLE` 指定的程序及其运行库 | 任务计算、续算和有限元重算 |
| Python 启动器 | Python 3.12 及以上版本、与当前包匹配的 PyTorch 和原生依赖 | 脚本调用、批量计算和窗口启动 |

以下三种入口任选其一。首次计算采用主设备 `cpu`、一个 CPU 求解线程和一次外层迭代。

## 桌面程序

1. 启动 `morphopt-ui example/03_bending_actuator.morph`，或在 **文件** 菜单打开该任务。
2. 在 **优化定义** 的模型树中展开几何。选择 `actuator`，开启剖视，沿 X 轴将剖切面移至模型中部。外壁贯穿整个长度，内腔与两个端面之间各保留一段实体。
3. 切换装配预览的工况，核对 `pressure_1` 的作用面和两个压力值。目标变量分别引用 `load_case_1` 和 `load_case_2`。
4. 选择 **开始优化**，将 **设备** 和 **求解设备** 均设为 `cpu`，将 **追加步数** 设为 `1`。进入 **优化过程** 后查看运行日志与历史记录。
5. 在第 1 步选中两个工况，分别查看末端变形。两个工况使用同一套网格，便于比较正负压响应。

## 命令行

```sh
morphopt check example/03_bending_actuator.morph
morphopt run example/03_bending_actuator.morph --device cpu --iterations 1 --output outputs
```

`check` 输出任务检查结果与工况分组。`run` 输出的 `Result:` 后面是本次运行目录。将该路径传给 `morphopt-ui --result` 即可进入结果页。

## Python

```python
from pathlib import Path
import morphopt

task = Path("example/03_bending_actuator.morph")
morphopt.check(task)
run_dir = morphopt.run(task, device="cpu", iterations=1, output="outputs")
print(run_dir)
print((run_dir / "log/history_record.csv").read_text(encoding="utf-8"))
```

`run_dir` 可直接传给 `morphopt.open_ui(result_dir=run_dir)` 或 [`morphopt.resume`](results.md#分支续算)。

## 第一步结果

| 位置 | 核对内容 |
| --- | --- |
| `log/history_record.csv` | 首条数据行的 `iteration` 为 1，`objective` 为负压转角减正压转角 |
| `log/femodel&results/` | 一个有限元模型和两个工况结果 |
| `log/views/iteration_000001.vtm` | 本步求解使用的曲面和变形数据索引 |
| `log/geometry/actuator/` | 初始曲面和首次更新后的曲面 |

初始形状接近轴对称时，两个转角都可能接近零。判断优化趋势需要比较多步记录。体网格种子尺寸带有微小扰动，精确对照以同一份存档为准。

下一章 · [模型与工况](model.md)
