# 载荷、约束与求解器

[接口参考](README.md) · [模型与工况](../guide/model.md) · [FEAParams](../../src/include/optcore/modelparams/feaparams.h) · [组件定义](../../src/include/optcore/modelparams/fea/)

## 组件与工况

`loads.children` 中每个 `fea_component` 的 `name` 为组件标识，`params.type` 选择组件类型。`steps.params.step_values` 以工况名为键，值为各载荷的参数数组。省略的载荷沿用组件默认参数。任务至少包含一个命名工况。所有载荷取默认值时，工况参数可写为 `{}`。

[弯曲驱动器](../../example/03_bending_actuator.morph)的压力组件定义如下。

```json
{
  "kind": "fea_component",
  "name": "pressure_1",
  "params": {
    "type": "Pressure",
    "instance_name": "actuator-1",
    "surface_name": "surface_1_All"
  },
  "children": []
}
```

对应工况中的 `"pressure_1": [0.06]` 表示压力为 0.06。参数下标从 0 开始，与工作空间输入和 Python 回调中的载荷雅可比列一致。

## 参考点与装配约束

| `params.type` | 定义字段 | 作用 |
| --- | --- | --- |
| [ReferencePoint](../../src/include/optcore/modelparams/fea/reference_point.h) | `rp_location`、`sensitivity` | 三维初始位置。位置灵敏度默认关闭 |
| [BoundaryCondition](../../src/include/optcore/modelparams/fea/boundary_condition.h) | `instance_name`、`set_nodes_name`、`index_dof` | 固定实例节点集的指定平移分量 |
| `BoundaryConditionRP` | `rp_name`、`index_dof` | 固定参考点的指定平移与转角分量 |
| [Couple](../../src/include/optcore/modelparams/fea/couple.h) | `instance_name`、`set_nodes_name`、`rp_name` | 将实例节点集与参考点耦合 |
| [ContactSelf](../../src/include/optcore/modelparams/fea/contact.h) | `instance_name`、`surface_name`、`penalty_threshold_h` | 单面自接触，阈值默认 1.5 |
| `Contact` | `instance_name1`、`surface_name1`、`instance_name2`、`surface_name2` | 双面接触。`penalty_threshold_h`、`penalty_distance_f`、`penalty_factor_f` 默认依次为 3、1e−5、40 |

`index_dof` 默认为 `[0, 1, 2]`。参考点分量 0 至 5 依次表示 `ux, uy, uz, rx, ry, rz`。节点分量 0 至 2 表示 `ux, uy, uz`。排查重复约束时，可按实例、节点和分量核对相交节点集上的边界条件与耦合关系。

## 载荷参数顺序

| `params.type` | 定义字段 | 单个工况的数值数组 |
| --- | --- | --- |
| [Pressure](../../src/include/optcore/modelparams/fea/pressure.h) | `instance_name`、`surface_name` | `[p]` |
| [ConcentratedForce](../../src/include/optcore/modelparams/fea/point_load.h) | `rp_name` | `[Fx, Fy, Fz]` |
| `ConcentratedMoment` | `rp_name` | `[Mx, My, Mz]` |
| [Bodyforce](../../src/include/optcore/modelparams/fea/body_force.h) | `instance_name`、`element_name` | 体力密度 `[fx, fy, fz]` |
| [SpringToGround](../../src/include/optcore/modelparams/fea/spring.h) | `rp_name` | `[k, L0, Px, Py, Pz]`，刚度、原长、锚点坐标 |
| `SpringBetweenRPs` | `rp_name1`、`rp_name2` | `[k, L0]` |
| `PenaltyDoF` | `obj_name`、`obj_type`、`s` | `[k, target]`，罚刚度和目标位移或转角 |
| [SphericalJoint](../../src/include/optcore/modelparams/fea/joint.h) | `rp_name1`、`rp_name2` | `[k, Px, Py, Pz]`，罚刚度和初始连接点 |
| `SingleDoFJoint` | `rp_name1`、`rp_name2` | `[k, Px, Py, Pz, tx, ty, tz, rx, ry, rz]`，末六项为自由方向分量 |

`PenaltyDoF.obj_type` 可取 `rp`、`instance` 或默认值 `auto`。`s` 为局部自由度序号。参考点采用上述六分量顺序。实例内从 0 开始的节点 $n$ 对应 $3n, 3n+1, 3n+2$。[夹爪任务](../../example/05_gripper.morph)的 `pull_x` 取 `RP_input` 的 `s = 0`，工况参数 `[1000, -1]` 表示罚刚度为 1000、目标 X 位移为 −1。

## 工况分组

[Solver](../../src/include/optcore/solver.h) 按 `task_step_list` 组织独立求解序列。每个已声明的工况在分组中至多出现一次。遗漏的工况按注册顺序各自形成独立序列。

| `task_step_list` | 求解关系 |
| --- | --- |
| `[]` | 所有工况独立 |
| `[["A", "B"], ["C"]]` | B 以 A 的平衡解为初值，C 独立 |
| `[["B", "A"]]` | A 以 B 的平衡解为初值，其余工况独立 |

组间并行度由[求解设备列表](cli.md#任务命令)决定。工况名称同时用于目标引用、结果文件命名和独立重算。
