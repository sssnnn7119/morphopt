# 圆柱弯曲驱动器

本例对圆柱形弹性体施加内压，并使顶部参考点旋转向量的 Y 分量逼近 2 rad。Python 脚本和 `.morph` 文件描述同一项优化，部件、载荷、材料、工况和目标均采用对应名称。

## 文件

- [bending_actuator.py](bending_actuator.py)：可直接运行的任务脚本。
- [bending_actuator.morph](bending_actuator.morph)：可在 MorphOpt UI 中打开和编辑的定义。

## 模型定义

外圆柱半径为 8 mm、长度为 80 mm；内腔半径为 4 mm、长度为 74 mm，内腔底端位于 Z=3 mm。模型使用 Neo-Hookean 材料，底端固定，顶端与参考点耦合，内腔承受 0.06 MPa 压力。主目标为 `(ry - 2) ** 2`，用户指标 `0` 记录 `ry`，自动指标 `objective_0` 记录该目标的加权贡献。几何更新器采用 `QuadraticShapeDerivative(memory_size=10)`、`Fairness(max_curvature=1)`、2.5 mm 最小间距及半径 10 mm、高度 80 mm 的圆柱包络。

本例采用 `AdaptiveShapeUpdate`，控制点位移上限为 0.5 mm，单次子问题最多迭代 50 次。距离放宽比例由 0.05 逐步降至 0，每次收紧量为 0.0002。参考违反程度为 0.1，权重变化倍数上限为 10。

内外圆柱均采用 CPGEO 曲面。外圆柱两端的控制点在形状更新与曲面重建过程中保持固定，内腔端盖随形状优化更新。脚本与 UI 定义均配置一个有限元求解进程，使用 `cuda:0`，重启周期为 20。仅使用 CPU 时，可在 UI 中将计算设备和求解进程设备均设为 `cpu`。

## 运行

在已安装 MorphOpt 的 Python 环境中，从仓库根目录执行：

```bash
python examples/bending_actuator/bending_actuator.py
```

运行结果保存在脚本所在目录的 `results/`。UI 运行方式为打开 `bending_actuator.morph` 后选择“开始优化”。
