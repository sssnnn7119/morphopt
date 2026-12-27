# 任务结构与模型参数

[接口参考](README.md) · [模型与工况](../guide/model.md) · [TaskParser](../../src/kernel/optcore/task_parser.cpp) · [桌面字段定义](../../src/gui/model/definitions.json)

## 任务文档

`.morph` 使用 JSON。顶层 `label` 为运行标签，`result_folder` 为结果父目录，`root.kind` 为 `problem`。`root.children` 按 `kind` 区分七个唯一分区。节点的 `name` 供其他组件引用，`params` 保存参数，`children` 保存下级定义。

| 分区 | 数据位置 | 内容 |
| --- | --- | --- |
| `geometry` | `children` | `part` 节点及其子节点 |
| `loads` | `children` | 命名的 `fea_component` 节点 |
| `steps` | `params.step_values` | [工况名、载荷名和有序数值数组](loads.md) |
| `materials` | `children` | `material` 节点 |
| `solver` | `params.task_step_list` | [工况求解序列](loads.md#工况分组) |
| `objective` | `params` | [目标表达式与指标](objective.md) |
| `updater` | `params.geometry`、`params.materials` | [更新器数组](updaters.md)，空组写作 `[]` |

外部输入文件的相对路径以任务文件所在目录为基准。相对结果目录以启动目录为基准。完整文档见 [03_bending_actuator.morph](../../example/03_bending_actuator.morph)。

## 部件与实例

`part.params.type` 选择部件实现。子节点 `instance` 的 `name` 在整个装配内唯一，`translation` 是三维平移，`rotation` 是旋转向量，模长为转角弧度。省略实例时使用与部件同名的零位姿实例。

| 类型 | 主要字段 | 几何来源 |
| --- | --- | --- |
| [BoundaryPart](../../src/include/shapeopt/boundary_part.h) | `fea_seed_size`、`mesh_order`、`exterior_surface` | 有序 `surface` 子节点，首面定义外边界，后续面定义内腔 |
| [OffsetBoundaryPart](../../src/include/codesign/offset_boundary_part.h) | 同上，另含 `shell_thickness`、`num_layers` | 增加偏置层厚度与分层数 |
| [CADPart](../../src/include/optcore/modelparams/parts/cad_part.h) | `mesh_size`、`mesh_order`、`exterior_surface` | 有序 `cad_operation` 子节点，外表面名默认 `extern` |
| [BoxPart](../../src/include/optcore/modelparams/parts/box_part.h) | `length`、`height`、`depth`、`mesh_size`、`mesh_order` | 长方体尺寸和网格 |
| [INPPart](../../src/include/optcore/modelparams/parts/inp_part.h) | `mesh_file`、`inp_part_name`、`exterior_surface` | Abaqus INP 网格及可选部件名 |

`mesh_order` 为网格阶次。单元类型按生成或导入的实际网格选择，例如一阶四面体 `C3D4`、二阶四面体 `C3D10`。偏置部件的一阶网格还含楔形单元 `C3D6`。

## 边界曲面

曲面按声明顺序从 `surface_0` 编号。`surface_i_All` 表示整张曲面，固定端盖的圆柱提供 `surface_i_Bottom` 和 `surface_i_Head` 节点集。曲面索引同时用于距离矩阵、对称规则和结果文件。

`OffsetBoundaryPart` 的内腔曲面另提供 `surface_i_offset` 表面集和节点集，其中 `i ≥ 1`。调整曲面顺序后，界面按原曲面的新编号更新载荷和边界条件。删除曲面或取消固定端盖时，失效的集合引用会清空。模型树标出受影响的组件，用户需在“载荷与边界条件”中重新选择集合。

| `params.type` | 字段 | 含义 |
| --- | --- | --- |
| [cpgeo_cylinder](../../src/include/shapeopt/surfaces/cpgeo_surface.h) | `r0`、`length`、`seed_size`、`init_location`、`fix_end_caps`、`perturbation_L` | 初始半径、轴向总长、采样间距、轴向起点、端盖固定开关与扰动波长 |
| [cpgeo_sphere](../../src/include/shapeopt/surfaces/cpgeo_surface.h) | `r0`、`seed_size`、`init_location` | 半径、采样间距、球心 |
| [cpgeo_file](../../src/include/shapeopt/surfaces/cpgeo_surface.h) | `file`、`seed_size`、`is_updatable` | 从 `.cpgeo` 读取控制网与约束，依据固定控制点识别圆柱端盖 |
| [bsp_file](../../src/include/shapeopt/surfaces/bsp_surface.h) | `file`、`seed_size`、`is_updatable` | 从曲面 `.npz` 读取控制网及次数，轴向采用均匀夹持节点，周向采用均匀周期节点 |
| [bsp_cylinder](../../src/include/shapeopt/surfaces/bsp_surface.h) | `r0`、`length`、`seed_size`、`init_location`、`degree`、`perturbation_L` | 周向周期、轴向夹持的 B 样条圆柱，默认次数为 3 |
| [mesh_surface](../../src/include/shapeopt/surfaces/mesh_surface.h) | `path_stl` | 固定的 STL 三角面 |

CPGEO 圆柱沿局部 Z 轴正向延伸。`fix_end_caps = true` 时，`init_location` 为底面中心，两个平面端盖的控制点固定。`fix_end_caps = false` 时，`init_location` 为下半球最低点，两个半球的半径均为 `r0`，直筒长为 `length - 2 × r0`。总长等于直径时，两个半球共用赤道，构成球面。总长小于直径时，需增大长度或减小半径。自由端盖圆柱的曲面采样间距取 `min(seed_size, r0 / 3)`，以保留曲面重建所需的采样点。启用径向扰动时，直筒上的扰动振幅在靠近半球处平滑衰减至零。

BSP 圆柱的 `seed_size` 指定控制点间距，部件的 `fea_seed_size` 指定有限元网格尺寸。剖分前，周期 B 样条侧壁与两个平面端盖缝合成闭合实体。端盖节点集包含端面内部和轮廓上的节点。侧壁节点通过参数坐标与控制网关联，端盖保持固定。

CPGEO 与 BSP 的 `is_updatable` 默认 `true`，固定 STL 取 `false`。圆柱的 `perturbation_L` 默认 −1。BSP 的周向旋转阶数和轴向周期数参与控制网计数，具体规则见[对称与关联](updaters.md#对称与关联)。

[文件初始化](../guide/model.md#已有设计的复用)沿用存档中的控制网。`seed_size` 为正数，默认 1.4。下例为读取内腔曲面的 `surface.params`。

```json
{
  "type": "cpgeo_file",
  "file": "morphopt_assets/Surface-1_iter-1.cpgeo",
  "seed_size": 1.0,
  "is_updatable": true
}
```

## CAD 特征

`operation_id` 标识特征，`operation_type` 指定操作。后续操作通过 ID 引用前序几何。[夹爪任务](../../example/05_gripper.morph)给出完整特征序列。

| 操作 | 参数 |
| --- | --- |
| `Box`、`Wedge` | `x, y, z, dx, dy, dz`，楔体另含 `ltx` |
| `Cylinder`、`Cone` | 起点 `x, y, z` 与轴向向量 `dx, dy, dz`，圆柱取 `radius`，圆锥取 `radius1, radius2` |
| `Sphere`、`Torus` | 中心 `x, y, z`，球体取 `radius`，圆环体取 `major_radius, minor_radius` |
| `StepImport` | 文件 `file` 或内嵌数据 `data` |
| `Translate`、`Rotate` | `input_id` 和平移向量，或轴上一点 `x, y, z`、轴向 `ax, ay, az` 与 `angle` |
| `Dilate`、`Mirror` | `input_id` 和缩放中心及 `sx, sy, sz`，或平面系数 `a, b, c, d` |
| `Fuse`、`Cut`、`Intersect`、`Fragment` | `object_id` 与 `tool_id` |

## 材料

材料以 `part_name` 绑定部件，以 `elementname` 指定单元范围，`density` 为正质量密度。`material_model` 选择[本构参数组](../../src/include/optcore/modelparams/materials/models.h)。

| 本构模型 | 参数 |
| --- | --- |
| `LinearElastic` | `E`、`nu` |
| `NeoHookean`、`NeoHookeanLnJ` | `mu`、`kappa`，SIMP 使用 `mumax`、`kappamax` |
| `MooneyRivlin` | `c10`、`c01`、`kappa` |
| `Yeoh` | `c1`、`c2`、`c3`、`kappa` |
| `Gent`、`ArrudaBoyce` | `mu`、`kappa`，分别另含 `Jm` 或 `N` |
| `Ogden` | `mu`、`alpha` 为标量或配对数组，另含 `kappa` |

[HomogeneousMaterial](../../src/include/optcore/modelparams/materials/homogeneous_material.h) 使用均匀参数，`elementname` 默认为空，覆盖整个部件。`sensitivity` 控制本构参数的灵敏度计算，默认 `false`。

[SIMP_BSPFieldMaterials](../../src/include/simp/simpmaterial.h) 支持两种控制场初始化方式。两者均由当前任务指定部件、单元集、本构模型、密度和惩罚参数。

- 采用**均匀初值**时，省略 `params.file`，在 `bounding_box = [xmin, xmax, ymin, ymax, zmin, zmax]` 内构建控制场。`simp_field_resolution` 和 `degree` 分别指定控制网尺度与次数，`initial_ratio` 指定控制点初值。
- 采用**文件初值**时，用 `params.file` 替代上述四个字段，例如 `"file": "morphopt_assets/simp_material_iter_1.npz"`。SIMP 存档的 `bounding_box`、`bsp_size`、`degree` 和 `cps` 分别给出包围盒、各轴控制点数、次数和控制点场值。

给定插值场值 $x$，令 $r = 1/(1+e^{-x})$，材料比例为

$$
r_{min} + (1-r_{min}) r / (1+p(1-r)).
$$

其中 $r_{min}$ 为 `simp_ratio_min`，$p$ 为 `materialpenalty`。`voidpenalfactor` 控制空域罚项，默认 0。
