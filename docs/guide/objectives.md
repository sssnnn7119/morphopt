# 目标函数与灵敏度

[使用指南](README.md) · [目标接口](../reference/objective.md)

## 目标表达式与指标

**目标函数**页面可添加参考点响应、工作空间和 Python 脚本目标。新目标默认与已有表达式相加。**全部相加**可随时恢复所有目标的和。

| 按钮区 | 编辑操作 |
| --- | --- |
| 变量 | 下方每个目标对应一个名称按钮。单击名称可在光标处插入变量或替换选区。 |
| 运算符 | `+`、`-`、`*`、`/`、`^` 分别表示加、减、乘、除和乘方。选中一段表达式后单击任一括号，可为选区添加一对括号。 |
| 数学函数 | 单击函数名可插入函数并将光标移至括号内。已有选区时，函数作用于整个选区。 |

例如，两个同量纲目标的平方和为 `term_0^2 + term_1^2`。选中整段表达式并单击 **sqrt**，即可得到 `sqrt(term_0^2 + term_1^2)`。每个变量至少引用一次，数值系数可直接输入，乘法需写明 `*`。

**添加指标**可独立记录参考点响应。迭代历史先列出自定义指标，再按表达式中的引用顺序记录目标项，名称从 `objective_0` 开始。每次引用均记录变量本身的值。**目标值**列始终显示完整表达式的计算结果。

## 双工况转角差

MorphOpt 最小化标量目标。弯曲驱动器的设计要求为增大正压与负压下的末端转角差。令正压转角为 $r_y^+$，负压转角为 $r_y^-$，则优化目标为

$$
J = r_y^- - r_y^+ .
$$

在 `objective.params.objective_function` 中，两个变量读取同一参考点在不同平衡状态下的响应。

```json
{
  "variables": {
    "positive_ry": {
      "type": "displacement", "step": "load_case_1",
      "reference_point": "RP_1", "component": "ry"
    },
    "negative_ry": {
      "type": "displacement", "step": "load_case_2",
      "reference_point": "RP_1", "component": "ry"
    }
  },
  "expression": "-positive_ry + negative_ry"
}
```

例如正压转角为 0.30 rad、负压转角为 −0.20 rad 时，转角差为 0.50 rad，目标为 −0.50。历史记录中的 `objective_0` 和 `objective_1` 分别为 0.30 和 −0.20。

[伸长任务](../../example/01_extension_actuator.morph)选用 `uz`，[扭转任务](../../example/02_twist_actuator.morph)选用 `rz`。三个算例共有双工况差值的结构，几何对称条件与期望的运动方向相配合。

## Python 目标变量

[Python 版弯曲任务](../../example/03_bending_actuator_python.morph)将两个转角合并为一个变量 `objective`。下载时将 [bending_objective.py](../../example/bending_objective.py) 放在任务文件旁边。回调的核心计算如下。

```python
def objective(states):
    def ry(state):
        assembly = state.apply()
        begin, _ = assembly.get_rgc_slice("RP_1")
        return assembly.gc_to_rgc(state.gc)[begin + 4]

    return ry(states["load_case_2"]) - ry(states["load_case_1"])
```

`state.apply()` 提供当前工况的装配，`gc_to_rgc` 将平衡坐标转换到包含参考点分量的坐标序列。`begin + 4` 对应第 5 个分量 `ry`。返回零维张量可保留求导路径。本例只读取平衡转角，载荷雅可比请求 `loads` 取 `[]`。

```sh
morphopt check example/03_bending_actuator_python.morph
morphopt run example/03_bending_actuator_python.morph --device cpu --iterations 1
```

原生表达式分别记录两个工况的转角，Python 版的单个变量记录完整差值。比较两种写法时应对照相同平衡状态下的总目标。

## 多输入工作空间

[三输入工作空间任务](../../example/04_workspace3T.morph)以三路压力为输入，输出为 `RP_tip` 的 `ux`、`uz` 和 `ry`。每路压力从 0 变化到 0.06。压力域为长方体，每个边界面上有两个自由输入方向。每方向采用 2 个高斯点，共有 6 × 2 × 2 = 24 个工况。

每个工况提供末端位姿和位姿对压力的导数。两个自由方向的导数确定局部有向面积，六个面的加权通量求和后取绝对值并除以 3，得到位姿工作空间的度量。目标函数取其负值。该度量含转角分量，单位与三维位置空间体积有区别。

调整压力范围或积分阶数时，输入上限、工况载荷值、`case_names` 顺序和积分权重需要同步。可对照 [Python 积分实现](../../example/workspace_objective.py)核对每个面的法向符号与导数列。

## 设计灵敏度

载荷雅可比描述给定设计下响应随压力等载荷参数的变化。设计梯度描述目标随曲面控制点或材料参数的变化。工作空间目标使用前者计算积分，更新器使用后者决定设计增量。每步的设计梯度保存在 `log/femodel&results/design_gradient_N.npz`。

下一章 · [设计变量与更新策略](optimization.md)
