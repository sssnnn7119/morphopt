# MorphOpt 开发文档

[文档首页](../README.md) · [使用指南](../guide/README.md) · [接口参考](../reference/README.md)

| 专题 | 内容 |
| --- | --- |
| [原生内核与任务定义](cpp-migration.md) | C++ 模块划分、Python 工程迁移、桌面程序与任务解析 |
| [端到端设计灵敏度](cpp-migration.md#端到端设计灵敏度) | 装配映射、设计梯度、跨进程张量与方向差分 |
| [曲面与更新策略](cpp-migration.md#可更新曲面) | 曲面参数化、约束采样和子问题求解 |
| [结果目录](cpp-migration.md#结果目录) | 归档布局、状态恢复与回退边界 |
| [桌面界面逐文件对照](ui-parity.md) | Python 4.1 与原生桌面版的交互、迁移范围及界面回归检查 |
| [编码规范](coding-rules.md) | 依赖方向、命名、所有权、接口注释和提交检查 |
| [源码构建](../../README.zh-CN.md#从源码构建) · [测试](../../README.zh-CN.md#测试) | 原生依赖、CMake 目标和测试入口 |

## 任务模型与计算内核

```mermaid
flowchart LR
    G["GUI · 桌面交互"] --> M["model · 任务模型"]
    T["TUI · 终端交互"] --> M
    M <--> D[".morph 与资产"]
    K["kernel · 运行期对象与计算"] --> M
    K --> R["结果归档"]
    R --> G
    R --> T
```

[任务模型](../../src/model/)以有序 JSON 保存任务树，使用 JSON Pointer 标识节点。两个界面分别管理选中项、编辑控件、撤销历史和运行状态。用户移动曲面时，界面提交起止位置，模型层同步调整载荷引用、对称关系和距离矩阵的行列。界面根据返回的节点路径显示校验信息。

| 模块 | 职责 |
| --- | --- |
| [document](../../src/model/document.h) 与 [字段定义](../../src/model/definitions.json) | 节点结构、默认值、材料指派、目标变量和工况 |
| [references](../../src/model/references.cpp)、[workspace](../../src/model/workspace.cpp)、[updaters](../../src/model/updaters.cpp) | 引用维护、工作空间工况、更新器目标和约束 |
| [import](../../src/model/import.cpp)、[validation](../../src/model/validation.h) | 导入时补齐缺失字段并报告忽略项。GUI 与 TUI 共用名称、参数范围、脚本模板和任务完整性检查。每条诊断包含模型路径和原因。桌面端通过 `Inspection` 补充几何文件和 Python 函数的检查结果 |
| [quickstart](../../src/model/quickstart.cpp) | 两端向导共用的气腔布局、驱动器与梁任务生成 |
| [part_sets](../../src/model/part_sets.cpp) | 部件集合、INP 集合、端盖识别和可引用的 CAD 特征 |
| [task_io](../../src/model/task_io.h) 与 [assets](../../src/model/assets.h) | 任务读写、工况顺序、路径重定位、资产收集与续算归档 |
| [TaskParser](../../src/kernel/optcore/task_parser.cpp) | 根据模型层解析的任务构造运行期对象并检查计算条件 |

`morphopt_model` 可以独立于 Qt、FTXUI 和数值求解器构建。[模型测试](../../tests/model/document.cpp)覆盖跨节点修改和示例导入。[桌面端读写测试](../../tests/gui/application/assets.cpp)检查两种界面交换任务时的工况顺序。

[内核声明](../../src/include/) · [内核实现](../../src/kernel/) · [桌面程序](../../src/gui/) · [终端程序](../../src/tui/) · [Python 启动器](../../python/morphopt/) · [测试用例](../../tests/)
