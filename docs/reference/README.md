# MorphOpt 接口参考

[文档首页](../README.md) · [使用指南](../guide/README.md) · [开发文档](../design/README.md)

## 入口与数据格式

| 接口 | 参数与返回值 | 定义位置 |
| --- | --- | --- |
| [命令行与 Python](cli.md) | `check`、`run`、`resume`、`open_ui`、模型转换 | [命令解析](../../src/cli/command.cpp) · [Python 启动器](../../python/morphopt/cli.py) |
| [任务结构与模型参数](model.md) | `.morph`、部件、曲面、实例、材料 | [任务解析器](../../src/kernel/optcore/task_parser.cpp) |
| [载荷、约束与求解器](loads.md) | 组件引用、自由度编号、工况数组、热启动 | [组件声明](../../src/include/optcore/modelparams/fea/) |
| [目标函数与灵敏度](objective.md) | 表达式、目标项、工作空间、Python 回调 | [目标接口](../../src/include/optcore/objfunc.h) |
| [更新器与约束](updaters.md) | 形状与材料代理、策略、控制网约束 | [更新器接口](../../src/include/optcore/updaters.h) |
| [结果目录与历史字段](archive.md) | 迭代步、模型与工况配对、续算状态 | [历史接口](../../src/include/optcore/history.h) |

## C++ 类型索引

| 类型 | 职责 |
| --- | --- |
| [TaskParser、Controller、History](core.md#任务与生命周期) | 任务解析、优化过程与结果提交 |
| [Params、DesignMapping、GeometryParams、FEAParams、MaterialsParams](core.md#模型与设计映射) | 组件注册、有限元模型与可微装配 |
| [Solver、ObjectiveFunction、Workspace](core.md#求解与灵敏度) | 工况求解、标量目标和总导数 |
| [Updaters、BaseUpdater、UpdateStrategy、QuadraticHistory](core.md#设计更新) | 子问题、控制变量增量与历史曲率 |
| [BoundaryPart、OffsetBoundaryPart、CADPart、BoxPart、INPPart](model.md#部件与实例) | 部件定义与网格 |
| [CPGEOSurface、BspSurface、MeshSurface](model.md#边界曲面) | 参数化曲面与固定三角面 |
| [HomogeneousMaterial、SIMP_BSPFieldMaterials](model.md#材料) | 均匀本构与空间材料场 |
| [UpdaterBoundaryPart、UpdaterOffsetBoundaryPart、UpdaterSIMPMaterial](updaters.md) | 各类设计变量的更新接口 |
