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

[内核声明](../../src/include/) · [内核实现](../../src/kernel/) · [桌面程序](../../src/gui/) · [Python 启动器](../../python/morphopt/) · [测试用例](../../tests/)
