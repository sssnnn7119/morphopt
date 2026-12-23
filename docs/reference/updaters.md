# 更新器与约束

[接口参考](README.md) · [形状与材料算例](../guide/optimization.md) · [更新器注册](../../src/kernel/optcore/task_parser.cpp)

## 组件绑定

`updater.params` 下的两个数组分别登记几何和材料更新器。每个更新器持有自己的物理代理、约束和更新策略。

| 数组 | 目标键 | C++ 更新器 |
| --- | --- | --- |
| `geometry` | `part_name` | [UpdaterBoundaryPart](../../src/include/shapeopt/update_boundary_part.h) 或 [UpdaterOffsetBoundaryPart](../../src/include/codesign/update_offset_boundary_part.h) |
| `materials` | `material_name` | [UpdaterSIMPMaterial](../../src/include/simp/update_simpmaterial.h) |

`max_step_iter` 是单次子求解的内部迭代上限。`max_step_length` 是本轮设计变量的移动上限。`objective_functions` 和 `constraints` 为 `{type, params}` 对象数组，`update_strategy` 为单个同结构对象。材料更新器的 `if_update` 默认为 `true`。

## 子问题目标

| 类型 | 变量 | 参数与含义 |
| --- | --- | --- |
| [ShapeDerivative](../../src/include/shapeopt/objectivefuncs/shapederivative.h) | 曲面控制点 | 当前物理梯度与设计增量的内积 |
| `QuadraticShapeDerivative` | 曲面控制点 | 在一阶项上增加历史 SR1 二次项 |
| [Sensitivity](../../src/include/simp/objectivefuncs/sensitivity.h) | 材料控制场 | 材料场的一阶灵敏度代理 |
| `QuadraticSensitivity` | 材料控制场 | 材料场的历史 SR1 代理 |
| [DensityFieldMinimize](../../src/include/simp/objectivefuncs/densityfield.h) | 材料控制场 | 密度场最小化，`scale` 默认 1e−7 |

两个二次代理的 `memory_size` 默认为 10。[QuadraticHistory](../../src/include/optcore/quadratichistory.h) 使用外层设计点和物理梯度差构造曲率项，允许负曲率。内部子求解器独立维护当前子问题的搜索方向。

## 更新策略

| 类型 | 适用对象 | 行为 |
| --- | --- | --- |
| [FixedUpdate](../../src/include/optcore/strategies.h) | 几何、材料 | 固定罚项系数 `value`，默认 1，每轮求解一次 |
| [SensitivityShapeUpdate](../../src/include/shapeopt/strategies.h) | 几何 | 按控制点梯度模长生成采样权重，CPGEO 三角形内采用重心插值 |
| [AdaptiveShapeUpdate](../../src/kernel/shapeopt/strategies.cpp) | 几何 | 结合物理梯度和超限量标定罚项，按阶段继续求解 |

### AdaptiveShapeUpdate

以下数值取自[弯曲算例](../../example/03_bending_actuator.morph)，六项均由任务显式给出。

| 参数 | 算例值 | 含义 |
| --- | --- | --- |
| `max_solves` | 3 | 每轮允许的子求解总次数，包含重建修复阶段 |
| `initial_tolerance` | 0.05 | 起始松弛量，小于 1/3 |
| `final_tolerance` | 0 | 松弛量下界，介于 0 与起始值之间 |
| `tightening_increment` | 0.0002 | 满足收紧条件时减小的松弛量 |
| `violation_tolerance` | 0.1 | 超限判定与附加罚项起点使用的裕量 |
| `weight_change_limit` | 10 | 限制权重调整幅度的系数，大于 1 |

日志的 `peak_z` 表示各罚项的归一化峰值，`physical_change` 表示相对本轮起点的代理目标变化。实际有限元目标记录在[历史表](archive.md#历史记录)中。

## 对称与关联

`symmetry_constraints` 按声明顺序应用。`surface_index` 和关联规则的 `related_surface_index` 与 `type` 同级，从 0 开始。其余参数放入 `params`。

| 类型 | 参数 | 几何关系 |
| --- | --- | --- |
| `CPGEOMirror`、`BspMirror` | `plane`、`offset` | 坐标平面的平行偏置镜面 |
| `CPGEORotation` | `axis`、`center`、`order` | 旋转轴可为 `x`、`y`、`z` 或方向向量，另给轴上一点和旋转阶数 |
| `BspRotation` | `order` | 周向旋转对称 |
| `BspZMirror`、`BspZAntisymmetry` | `{}` | 轴向镜像与反对称 |
| `BspZPeriodic` | `periods` | 轴向平移周期数 |
| `CPGEORelation`、`BspRelation` | `pose` | 源面 `surface_index` 经六分量位姿变换得到目标面 `related_surface_index` |

## 几何罚项

| 类型 | 主要参数 | 约束对象 |
| --- | --- | --- |
| [Fairness](../../src/include/shapeopt/objectivefuncs/surfacefairness.h) | `max_curvature` | 曲面曲率上限 |
| [Distance](../../src/include/shapeopt/objectivefuncs/distancesurface.h) | `min_distance` | 与曲面数量相同阶数的非负方阵。第 i 行第 j 列对应曲面 i 与 j 的最小间距 |
| [Cylinder](../../src/include/shapeopt/objectivefuncs/boundarys.h) | `radius`、`height`、`bottom` | 圆柱包络的半径、高度和底部位置 |
| `MinRadius` | `radius` | 径向下限 |
| [VolumeMaximization](../../src/include/shapeopt/objectivefuncs/volumemaximization.h) | `surf_idx`、`weight` | 指定 CPGEO 曲面的有向体积，权重默认 1 |
| [InwardCurvatureRadius](../../src/include/codesign/constraints.h) | `margin`、`margin_ratio` | 向内偏置曲率约束，限制内腔原曲面的向内主曲率 |
| `OffsetSurfaceMinThickness` | `min_distance`、`search_ratio` | 偏置后同一内腔相向区域的最小间距和搜索范围 |

在界面中新建 `OffsetBoundaryPart` 的几何优化器时，系统在 `Fairness`、`Distance` 和 `Cylinder` 之后添加两项偏置约束。两项约束默认作用于编号从 1 开始的内腔。计算采用偏置层总厚度 $t$（`shell_thickness`），分层数 `num_layers` 只影响网格分层。

- **向内偏置曲率约束**的默认最小曲率半径为 $R_{\min}=t+0.45t+0.4$，向内主曲率上限为 $1/R_{\min}$。厚度余量系数 `margin_ratio` 和半径余量 `margin` 分别对应 0.45 和 0.4。
- **偏置后曲面最小距离约束**的默认间距为 $2t$。`min_distance` 留空（JSON 中为 `null`）时随总厚度更新。填写正数后，系统采用指定的固定间距。

已有任务保留文件中列出的约束。两项均缺失时，可通过“几何罚函数约束 → 添加 → 补齐两项偏置约束”一次添加。

## 材料罚项

| 类型 | 主要参数 | 约束对象 |
| --- | --- | --- |
| [MinValue、MaxValue](../../src/include/simp/objectivefuncs/boundarys.h) | `xmin` 或 `xmax`，`threshold` 默认 0，`p` 默认 3 | 原始控制场的下限或上限 |
| [VolFrac](../../src/include/simp/objectivefuncs/volfrac.h) | `volfrac_min`、`volfrac_max`、`penalty`、`elementname` | 指定单元范围内的材料体积分数区间及罚系数 |
