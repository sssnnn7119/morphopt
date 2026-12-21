# 目标函数与灵敏度

[接口参考](README.md) · [目标算例](../guide/objectives.md) · [ObjectiveFunction](../../src/include/optcore/objfunc.h) · [任务解析器](../../src/kernel/optcore/task_parser.cpp)

`objective.params` 将内置目标项和 Python 脚本变量组合为一个待最小化的标量。桌面端在**目标函数**页面集中编辑目标表达式、各项定义和观测指标。

## 变量表达式

内置目标项按 `objective_terms` 数组顺序命名为 `term_0`、`term_1` 等。`objective_function.variables` 定义具名变量。`objective_function.expression` 可同时引用两类名称。省略表达式时，内核将全部目标相加。

表达式支持单项（`a`、`+a`、`-a`）、加减组合（`a + b`、`a - b`）和重复引用（`a + a - b`）。每个名称至少出现一次。桌面端列出各名称及其正负形式，单击可插入光标位置或替换选区。**全部相加**恢复默认求和。乘除、范数等运算由 Python 脚本定义。

例如，`term_0 - uy` 表示最小化内置目标项与脚本变量 `uy` 的差。若 `term_0` 已选择最大化，其贡献已含负号。

| `type` | 参数 | 结果 |
| --- | --- | --- |
| `displacement` | `step`、`reference_point`、`component` | 给定工况下参考点的单一响应分量 |
| `python` | `steps`、`loads`、`function`、`file` 或 `source` | 回调返回的可微标量 |

参考点分量为 `ux`、`uy`、`uz`、`rx`、`ry`、`rz`。平移沿用模型长度单位，转角使用弧度。

## Python 回调

[弯曲任务](../../example/03_bending_actuator_python.morph)的 `variables` 中有一个名为 `objective` 的变量，其定义为

```json
{
  "type": "python",
  "function": "objective",
  "steps": ["load_case_1", "load_case_2"],
  "loads": [],
  "file": "bending_objective.py"
}
```

[回调执行器](../../src/python/objective.py)调用 `objective(states)`。函数签名含 `design` 参数时，调用形式为 `objective(states, design=variables)`。

| 对象 | 约定 |
| --- | --- |
| `file`、`source` | 二选一。前者为相对任务目录或绝对路径指向的 UTF-8 脚本，后者为内嵌源码 |
| `function` | 脚本内的顶层函数名。`check` 解析语法、检查名称并编译源码 |
| `steps` | 至少一个工况名，各名称唯一。`states[name]` 为该工况的 TorchFEA 灵敏度状态 |
| `loads` | 形如 `[["pressure_1", 0]]` 的载荷参数列表。仅取位移时使用 `[]` |
| `state.apply()` | 返回绑定到当前工况的装配，在本次回调中使用 |
| `state.jacobian[load]` | 行对应自由坐标，列保留原始载荷参数下标。请求范围外的列填零 |
| `design` | 按 `geometry`、`feamodel`、`materials` 分类，再按组件名索引的设计张量 |
| 返回值 | 有限、`requires_grad=True` 的零维 `torch.Tensor`。保留张量上的运算直至返回 |

参考点切片对应完整的 RGC 序列，雅可比行对应自由坐标序列。使用 `get_free_rgc_indices()` 建立二者的对应关系，固定分量的导数取零。示例见 [workspace_objective.py](../../example/workspace_objective.py)。

## 目标项与指标

`objective_terms` 是目标项数组。`weight` 默认为 1，仅使用内置目标项时至少一项权重为正。位移项的 `type` 为 `displacement`，用 `step_name`、`reference_point_name` 和 `component` 指定响应 $u$。

| `direction` | 对总目标的贡献 |
| --- | --- |
| `target`，默认 | $w(u-t)^2$，`target` 字段给出 $t$，默认为 0 |
| `maximize` | $-wu$ |
| `minimize` | $wu$ |

`metrics_terms` 记录参考点位移或转角，适用于内置目标和 Python 目标。可选 `name` 指定唯一名称，留空时按顺序从 `0` 编号。历史数据先记录这些观测值，再按表达式顺序记录各项带符号的贡献 `objective_0`、`objective_1` 等。重复引用的每一项单独记录。观测值只参与历史记录。`jacobian_needed` 指定内置目标额外需要的载荷雅可比，Python 变量使用各自的 `loads`。

## 工作空间

[Workspace](../../src/include/optcore/workspace.h) 对载荷参数域边界做高斯积分。`type = workspace` 的贡献为 $-w W/s$，其中 $W$ 为工作空间度量，`normalization` 指定正尺度 $s$，默认 1。

| `kind` | 参考点响应 | 独立输入数 | `gauss_order = q` 对应工况数 |
| --- | --- | --- | --- |
| `workspace_plane` | `ux, uz` | 2 | $4q$ |
| `workspace_space` | `ux, uy, uz` | 3 | $6q^2$ |
| `workspace_rotation` | `rx, ry, rz` | 3 | $6q^2$ |
| `workspace_pose` | `ux, uz, ry` | 3 | $6q^2$ |

- `reference_point_name` 指定输出参考点。`gauss_order` 默认为 2。
- `inputs` 按输入轴排列。每组的 `upper` 为正上限，`parameters` 为同步变化的 `[载荷名, 参数下标]` 列表。各组使用互异的参数。
- `case_names` 按固定输入轴、下界面与上界面、其余方向的高斯点顺序列出已定义工况。这个顺序决定积分权重与工况的配对，求解分组单独配置。
- [积分实现](../../src/kernel/optcore/workspace.cpp)先累计有向贡献，再取绝对值。平面、空间与位姿的除数分别为 2、3、3，转动空间使用旋转坐标修正与除数 24。
