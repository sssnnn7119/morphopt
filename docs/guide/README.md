# MorphOpt 使用指南

[文档首页](../README.md) · [接口参考](../reference/README.md) · [开发文档](../design/README.md)

## 优化流程

| 章节 | 主要内容 | 完成标志 |
| --- | --- | --- |
| [弯曲驱动器单步优化](workflow.md) | 桌面程序、命令行、Python | 结果目录含第 1 步历史记录 |
| [模型与工况](model.md) | 外壁、内腔、固定端、参考点、压力和材料 | 两个工况共用同一装配 |
| [目标函数与灵敏度](objectives.md) | 参考点转角、Python 回调、工作空间 | 目标符号与期望运动方向一致 |
| [设计变量与更新策略](optimization.md) | 曲面控制点、SIMP 控制场、几何与体积分数约束 | 更新器绑定对应设计组件 |
| [结果分析与续算](results.md) | 曲线、变形、几何导出、分支续算 | 第 2 步结果与第 1 步可对照 |

## 算例索引

同一行的三个入口采用相同的建模目标。原生任务适合在桌面程序中调整参数，Python 任务将目标计算交给同目录的脚本，C++ 算例展示组件注册与内核调用。

| 设计任务 | 原生任务 | Python 任务与回调 | C++ |
| --- | --- | --- | --- |
| 伸长驱动器 · 轴向位移差 | [01_extension_actuator](../../example/01_extension_actuator.morph) | [任务](../../example/01_extension_actuator_python.morph) · [回调](../../example/extension_objective.py) | [源码](../../example/01_extension_actuator.cpp) |
| 扭转驱动器 · 绕 Z 轴转角差 | [02_twist_actuator](../../example/02_twist_actuator.morph) | [任务](../../example/02_twist_actuator_python.morph) · [回调](../../example/twist_objective.py) | [源码](../../example/02_twist_actuator.cpp) |
| 弯曲驱动器 · 绕 Y 轴转角差 | [03_bending_actuator](../../example/03_bending_actuator.morph) | [任务](../../example/03_bending_actuator_python.morph) · [回调](../../example/bending_objective.py) | [源码](../../example/03_bending_actuator.cpp) |
| 三路压力 · 位姿工作空间 | [04_workspace3T](../../example/04_workspace3T.morph) | [任务](../../example/04_workspace3T_python.morph) · [回调](../../example/workspace_objective.py) | [源码](../../example/04_workspace3T.cpp) |
| 柔性夹爪 · 材料分布 | [05_gripper](../../example/05_gripper.morph) | [任务](../../example/05_gripper_python.morph) · [回调](../../example/gripper_objective.py) | [源码](../../example/05_gripper.cpp) |
