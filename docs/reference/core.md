# C++ 内核类与方法

[接口参考](README.md) · [C++ 算例](../../example/03_bending_actuator.cpp) · [源码构建](../../README.zh-CN.md#从源码构建) · [原生内核设计](../design/cpp-migration.md)

下表列出 `morphopt` 命名空间的常用入口。类型名链接到声明，参数按调用顺序排列。

## 任务与生命周期

| 类型 | 方法 | 输入与返回值 |
| --- | --- | --- |
| [TaskParser](../../src/include/optcore/task_parser.h) | `TaskParser(path)`、`parse(objective)` | 读取文件并构造独立的 `Controller`。可传入 C++ 目标函数覆盖任务目标 |
| `TaskParser` | `parse_part(part, updates)`、`parse_cad(part)` | 分别返回共享的 `Part` 和 TorchFEA 的 `CADHistory` |
| [Controller](../../src/include/optcore/controller.h) | `load(root)` | 从运行目录读取文件任务，返回可指定设备与续算步号的控制器 |
| `Controller` | `optimize(device, count, start_step, keep_original)` | 返回运行目录的绝对路径。`count = 0` 表示持续运行，`start_step = 0` 表示接续最新记录，`keep_original` 默认 `false` |
| [History](../../src/include/optcore/history.h) | `add_asset`、`open`、`save` | 登记资产、打开或创建运行目录、提交本步历史行 |

以下片段读取现有任务，在 CPU 上计算一步。完整程序的参数处理和组件注册见[弯曲算例](../../example/03_bending_actuator.cpp)。

```cpp
#include "optcore/task_parser.h"

int main()
{
    auto task = morphopt::TaskParser("example/03_bending_actuator.morph").parse();
    task.m_solver.set_devices({"cpu"});
    const auto run_dir = task.optimize("cpu", 1);
}
```

## 模型与设计映射

| 类型 | 方法 | 职责 |
| --- | --- | --- |
| [GeometryParams](../../src/include/optcore/modelparams/geometry.h) | `add_part`、`generate` | 注册部件，生成部件网格与装配实例 |
| [FEAParams](../../src/include/optcore/modelparams/feaparams.h) | `add_component`、`add_step`、`add_to_assembly` | 登记组件和原生 `WorkCondition`，写入装配定义 |
| [MaterialsParams](../../src/include/optcore/modelparams/materialsparams.h) | `add_material`、`set_materials` | 绑定部件和单元范围，写入本构与材料场 |
| [Params](../../src/include/optcore/modelparams/params.h) | `reinitialize(log, step)`、`create_feamodel()` | 准备当前设计并返回已初始化的 TorchFEA 控制器 |
| [DesignMapping](../../src/include/optcore/modelparams/baseparam.h) | `obtain_design_sensitivity_vars()`、`modify_assembly` | 取得组件的独立设计张量，利用变量重建可微装配字段 |

`Params` 按 `geometry`、`feamodel`、`materials` 组织设计张量。组件名与张量形状在梯度返回时保持一致。多个实例共用同一个部件的设计变量。

## 求解与灵敏度

| 类型 | 方法 | 职责 |
| --- | --- | --- |
| [Solver](../../src/include/optcore/solver.h) | `configure(fea)`、`set_devices(devices)`、`devices(main)` | 补齐工况序列，指定并解析线程设备 |
| `Solver` | `solve(fe, fea, main)` | 返回含已收敛工况结果的有限元控制器 |
| [Displacement](../../src/include/optcore/objectivevars/displacement.h) | `operator()(states)` | 从指定工况读取参考点的一个分量 |
| [Workspace](../../src/include/optcore/objectivevars/workspace.h) | `operator()(states)` | 汇总边界采样的响应与载荷雅可比，返回工作空间度量 |
| [ObjectiveFunction](../../src/include/optcore/objfunc.h) | `validate(fea)`、`save(folder, step, steps)` | 校验目标依赖，保存模型与工况 |
| `ObjectiveFunction` | `sensitivity_analysis(params, folder, step)` | 汇集设计变量，计算总导数并记录目标与指标 |
| `ObjectiveFunction` | `design_gradient(definition, results, design, apply, folder, step)` | 接受显式设计映射，返回与输入设计布局一致的梯度 |

原生目标回调接收 `ObjectiveFunction::States` 和 `DesignVariables`。`ObjectiveFunction::Result` 包含可微标量、按顺序记录的目标指标与命名观测值。[C++ 目标函数定义](../design/cpp-migration.md#c-目标函数定义)给出完整注册示例。

## 设计更新

| 类型 | 方法 | 职责 |
| --- | --- | --- |
| [Updaters](../../src/include/optcore/updaters.h) | `add_geometry`、`add_material` | 按组件类别注册更新器 |
| `Updaters` | `update(gradients, device)`、`update_variables()` | 先以同一设计计算各组件增量，再统一写入 |
| [BaseUpdater](../../src/include/optcore/updaters.h) | `reinitialize`、`closure`、`update`、`update_variables` | 准备梯度，计算子问题各项，求解并应用增量 |
| [UpdateStrategy](../../src/include/optcore/strategies.h) | `solve_update(updater, origin)`、`save`、`load` | 组织子求解并维护策略状态 |
| [QuadraticHistory](../../src/include/optcore/quadratichistory.h) | `observe`、`history_size`、`operator()` | 记录设计与梯度差分对，计算带曲率修正的目标变化 |

[控制器实现](../../src/kernel/optcore/controller.cpp)在写入设计增量前调用 [save_snapshot](../../src/include/postprocess/snapshots.h)，在组件检查点写入后提交历史行。两个时点的文件对应关系见[迭代编号](archive.md#迭代编号)。
