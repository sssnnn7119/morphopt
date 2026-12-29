# 目标函数与灵敏度

[接口参考](README.md) · [目标算例](../guide/objectives.md) · [ObjectiveFunction](../../src/include/optcore/objfunc.h) · [任务解析器](../../src/kernel/optcore/task_parser.cpp)

`objective.params` 将内置目标项和 Python 脚本变量组合为一个待最小化的标量。桌面端在**目标函数**页面集中编辑目标表达式、各项定义和观测指标。

## 变量表达式

内置目标项按 `objective_terms` 数组顺序命名为 `term_0`、`term_1` 等。`objective_function.variables` 定义具名变量。`objective_function.expression` 可同时引用两类名称。省略表达式时，内核将全部目标相加。

每个变量至少引用一次，允许重复引用。数值常量支持整数、小数与科学计数法。桌面端将表达式原文写入 `.morph`。内核在检查任务和运行任务时解析表达式。

| 类型 | 写法 | 含义 |
| --- | --- | --- |
| 分组 | `(a + b)` | 括号内的表达式优先求值 |
| 乘方 | `a^2`、`a^b^c` | 连续乘方从右向左结合，`-a^2` 表示 `-(a^2)` |
| 正负号 | `+a`、`-a` | 一元正号和负号 |
| 乘除 | `2 * a`、`a / b` | 显式乘法、除法，除数须非零 |
| 加减 | `a + b`、`a - b` | 加法、减法 |
| 绝对值与平方根 | `abs(a)`、`sqrt(a)` | 实数绝对值、算术平方根 |
| 指数与对数 | `exp(a)`、`log(a)` | 自然指数、自然对数 |
| 三角函数 | `sin(a)`、`cos(a)`、`tan(a)` | 正弦、余弦、正切，角度单位为弧度 |

目标值及其梯度均须为有限实数。`log` 的参数须为正数，`sqrt` 在零点的导数发散。计算接近零的范数时，可根据变量量纲在平方和中加入小的正数，例如 `sqrt(a^2 + b^2 + 1e-12)`。

例如，`term_0 - uy` 表示最小化内置目标项与脚本变量 `uy` 的差。若 `term_0` 已选择最大化，其贡献已含负号。

| `type` | 参数 | 结果 |
| --- | --- | --- |
| `displacement` | `step`、`reference_point`、`component` | 给定工况下参考点的单一响应分量 |
| `python` | `steps`、`loads`、`function`、`file` 或 `source` | 回调返回的可微标量 |

参考点分量为 `ux`、`uy`、`uz`、`rx`、`ry`、`rz`。平移沿用模型长度单位，转角使用弧度。

## C++ 目标变量

`ObjectiveFunction::Variables` 按名称保存 [ObjectiveVariable](../../src/include/optcore/objectivevars/base.h) 的派生类实例。目标表达式和历史指标共用这套变量接口。

| 变量类型 | 计算内容 |
| --- | --- |
| [Displacement](../../src/include/optcore/objectivevars/displacement.h) | 参考点的位移或转角分量，可设置权重和目标值 |
| [Workspace](../../src/include/optcore/objectivevars/workspace.h) | 根据末端位姿与载荷雅可比积分得到的工作空间度量 |
| [NativeVariable](../../src/include/optcore/objectivevars/nativevariable.h) | 用户提供的可微 C++ 标量函数 |
| [PythonVariable](../../src/include/optcore/objectivevars/pythonvariable.h) | 根据指定工况和载荷参数列计算标量的 Python 回调 |

同一目标函数中的 Python 变量和观测指标共用一个 [`PythonVariable::Session`](../../src/include/optcore/objectivevars/pythonvariable.h)。会话在首次检查或求值时启动解释器，后续迭代复用该进程。同一工况、同一载荷的雅可比列按各变量的需求合并计算。每个 Python 回调仍按原始参数下标读取所选列。

下例中的分量下标 `4` 对应绕 Y 轴的转角。

```cpp
#include "optcore/objfunc.h"
#include "optcore/objectivevars/displacement.h"

morphopt::ObjectiveFunction::Variables variables;
variables.emplace("positive_ry", std::make_unique<morphopt::Displacement>("load_case_1", "RP_1", 4));
variables.emplace("negative_ry", std::make_unique<morphopt::Displacement>("load_case_2", "RP_1", 4));
morphopt::ObjectiveFunction objective(
    {"load_case_1", "load_case_2"}, std::move(variables), "-positive_ry + negative_ry");
```

自定义 C++ 标量变量继承 `ScalarVariable`，在 `evaluate(states, design)` 中根据工况状态和设计变量返回保留计算图的标量张量。`validate` 可用于检查模型依赖。同一变量在表达式中出现多次时，每次求值仅计算一次。示例见[自定义设计代价与位移组合测试](../../tests/morphopt/test_objective.cpp)中的 `DesignCost`。

### C++ 目标类与表达式

[自定义任务](core.md#自定义-c-任务)继承 `ObjectiveFunction`，在构造函数中给出所需工况和可选的载荷雅可比矩阵。下例将参考点绕 Y 轴的转角 `ry` 与 0.5 弧度之差的平方作为目标，`objective_0` 记录转角原值。

```cpp
struct RotationLoss : morphopt::ObjectiveFunction
{
    RotationLoss() : ObjectiveFunction({"load_case_1"}) {}

    Result objective_function(const States &states, const morphopt::DesignVariables &) const override
    {
        auto ry = morphopt::Displacement("load_case_1", "RP_1", 4)(states);
        return Result((ry - 0.5).square(), {ry.item<double>()});
    }
};
```

`Result` 的首个参数保留计算图，第二个参数只用于历史记录。直接返回标量张量时，`objective_0` 记录目标值。`get_metrics(const Result &) const` 返回额外的命名指标，内核随后追加各个 `objective_i`。示例见[伸长驱动器](../../example/01_extension_actuator.cpp)。

文件任务通过 [`Expression::bind`](../../src/include/optcore/expression.h) 将变量和表达式绑定为 `ObjectiveFunction::Function`。原生目标类与表达式共用 `function(states, design)` 接口。Python 回调提供变量值及其对输入的一阶偏导数。C++ 计算完整表达式，TorchFEA 对最终标量执行一次伴随求导。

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

`metrics_terms` 记录参考点位移或转角，适用于内置目标和 Python 目标。可选 `name` 指定唯一名称，留空时按顺序从 `0` 编号。历史数据先记录这些观测值，再按引用顺序生成 `objective_0`、`objective_1` 等指标。每次引用记录变量代入表达式前的值，内置项已包含自身的权重和优化方向。`-a + b`、`(-a) + b` 和 `sqrt(a^2 + b^2)` 的两项指标均依次为 `a` 和 `b`。观测值只参与历史记录。工作空间目标根据输入通道自动请求载荷雅可比。Python 变量通过各自的 `loads` 指定参数列。目标函数按工况合并请求并去重。

## 工作空间

[Workspace](../../src/include/optcore/objectivevars/workspace.h) 对载荷参数域边界做高斯积分。`type = workspace` 的贡献为 $-w W/s$，其中 $W$ 为工作空间度量，`normalization` 指定正尺度 $s$，默认 1。

| `kind` | 参考点响应 | 独立输入数 | `gauss_order = q` 对应工况数 |
| --- | --- | --- | --- |
| `workspace_plane` | `ux, uz` | 2 | $4q$ |
| `workspace_space` | `ux, uy, uz` | 3 | $6q^2$ |
| `workspace_rotation` | `rx, ry, rz` | 3 | $6q^2$ |
| `workspace_pose` | `ux, uz, ry` | 3 | $6q^2$ |

- `reference_point_name` 指定输出参考点。`gauss_order` 默认为 2。
- `inputs` 按输入轴排列。每组的 `upper` 为正上限，`parameters` 为同步变化的 `[载荷名, 参数下标]` 列表。各组使用互异的参数。
- `case_names` 按固定输入轴、下界面与上界面、其余方向的高斯点顺序列出已定义工况。这个顺序决定积分权重与工况的配对，求解分组单独配置。
- [积分实现](../../src/kernel/optcore/objectivevars/workspace.cpp)先累计有向贡献，再取绝对值。平面、空间与位姿的除数分别为 2、3、3，转动空间使用旋转坐标修正与除数 24。
