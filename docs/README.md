# MorphOpt 文档

[中文首页](../README.zh-CN.md) · [English](../README.md) · [使用指南](guide/README.md) · [接口参考](reference/README.md) · [开发文档](design/README.md)

MorphOpt 以几何、载荷工况和材料为输入，调用 TorchFEA 求解静力平衡，计算目标函数对设计变量的导数，再更新曲面控制点或材料场。桌面程序、命令行和 Python 启动器共用 `.morph` 任务与结果目录。

## 首次运行

[弯曲驱动器算例](guide/workflow.md)从两个压力工况开始，完成一次 CPU 优化。第 1 步的目标值、末端转角和变形图对应同一份有限元模型。

## 使用指南与接口参考

| 主题 | 使用指南 | 接口参考 |
| --- | --- | --- |
| 安装与运行 | [环境、桌面程序与单步计算](guide/workflow.md) | [命令行与 Python](reference/cli.md) |
| 模型定义 | [曲面、装配与材料](guide/model.md) | [任务结构与模型参数](reference/model.md) |
| 有限元分析 | [边界条件与正负压工况](guide/model.md#载荷与边界条件) | [载荷、约束与求解器](reference/loads.md) |
| 目标与灵敏度 | [转角差与工作空间](guide/objectives.md) | [目标表达式、目标项与回调](reference/objective.md) |
| 设计更新 | [形状优化与材料优化](guide/optimization.md) | [更新器、策略与约束](reference/updaters.md) |
| 结果分析 | [历史曲线、有限元结果与续算](guide/results.md) | [结果文件与迭代编号](reference/archive.md) |
| C++ 应用 | [弯曲驱动器源程序](../example/03_bending_actuator.cpp) | [内核类与方法](reference/core.md) |

## 内核设计与开发

[开发文档](design/README.md)收录[原生内核与任务定义](design/cpp-migration.md)、[设计灵敏度](design/cpp-migration.md#端到端设计灵敏度)、[验证范围](design/cpp-migration.md#验证范围)和[编码规范](design/coding-rules.md)。
