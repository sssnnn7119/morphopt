# 模型与工况

[使用指南](README.md) · [模型参数](../reference/model.md) · [载荷与约束](../reference/loads.md)

[弯曲驱动器任务](../../example/03_bending_actuator.morph)包含一个部件、一个实例和两个工况。在桌面程序中打开任务并另存副本，按下列顺序核对模型树。编辑页和任务文件页分别显示参数表单与任务 JSON。

## 几何与实例

部件 `actuator` 记录局部几何和网格。实例 `actuator-1` 将部件放入装配。材料和几何更新器引用部件名，压力、端面耦合和固定边界引用实例名。

| 设计项 | 外壁 `surface_0` | 内腔 `surface_1` |
| --- | --- | --- |
| 曲面类型 | `cpgeo_cylinder` | `cpgeo_cylinder` |
| 初始半径 `r0` | 8 | 4 |
| 长度 `length` | 80 | 74 |
| 轴向起点 `init_location` | `[0, 0, 0]` | `[0, 0, 3]` |
| 固定两端控制点 `fix_end_caps` | 开启 | 关闭 |
| 曲面采样间距 `seed_size` | 1 | 1 |
| 初始扰动波长 `perturbation_L` | 10 | 10 |

`BoundaryPart` 按顺序以第一个封闭曲面围成的实体为主体，依次扣除其余曲面围成的实体。在界面中添加 CPGEO 圆柱时，`surface_0` 默认固定两个平面端盖，后续曲面默认采用自由半球端盖。各曲面的设置可单独修改。

本例的内腔总长 74，两个半球各占 4，直筒长 66。沿轴线剖开模型，内腔从 Z = 3 延伸到 Z = 77，直筒范围为 Z = 7 至 Z = 73，上下端的名义厚度各为 3。

曲面采样间距决定初始控制网的尺度，部件的 `fea_seed_size` 控制有限元剖分的目标尺寸。本例取 `fea_seed_size = 1`、`mesh_order = 1`。调整有限元精度时，可先保留曲面参数，单独改变体网格尺寸。

## 载荷与边界条件

| 组件 | 作用对象 | 物理含义 |
| --- | --- | --- |
| `bc_1` | `actuator-1` 的 `surface_0_Bottom` | 固定底面节点的 X、Y、Z 平移 |
| `RP_1` | `[0, 0, 80]` | 记录自由端的位置与转角 |
| `couple_1` | `surface_0_Head` 与 `RP_1` | 将顶面节点运动与参考点关联 |
| `pressure_1` | `surface_1_All` | 在内腔壁施加工况指定的压力 |
| `self_contact_surface_0`、`self_contact_surface_1` | 各自的整个曲面 | 分别处理外壁与内腔壁的自接触 |

**固定端盖控制点**约束优化过程中的几何变化。**固定底面节点**约束有限元求解中的位移。顶面在形状更新时保留端盖几何，在静力求解时随参考点运动，因此可以测量弯曲转角。

## 材料与单位

在材料 `material_1` 中选择部件 `actuator`，采用 `HomogeneousMaterial` 和 `NeoHookeanLnJ`。本例剪切模量 `mu = 0.482`、体积模量 `kappa = 4.8`、密度 `density = 1.08e-9`，材料覆盖整个部件。

任务中的长度、压力、模量和密度采用一致单位制。例如长度按 mm、力按 N、时间按 s 时，压力和模量单位为 MPa，密度单位为 t/mm³。参考点转角采用弧度。

## 已有设计的复用

新任务可将已有曲面或材料场作为初始设计。在模型树的 **几何** 中添加 CPGEO 或 BSP 文件曲面，或在 **材料** 中为 SIMP 选择初始场文件。下表中的路径相对于原任务的[结果目录](../reference/archive.md#文件索引)。

| 初始设计 | 文件 |
| --- | --- |
| CPGEO 曲面 | `log/geometry/<部件名>/Surface-i_iter-N.cpgeo` |
| BSP 曲面 | `log/geometry/<部件名>/Surface-i_iter-N.npz` |
| SIMP 材料场 | `log/materials/<材料名>/simp_material_iter_N.npz` |

`i` 为从 0 开始的曲面序号，`N` 为迭代步号。以弯曲驱动器为例，`log/geometry/actuator/Surface-1_iter-1.cpgeo` 是第 1 步更新后的内腔，原任务在第 2 步求解时使用该几何。新任务从第 1 步开始记录历史。保留原任务的更新器状态和迭代编号时，可使用[分支续算](results.md#分支续算)。

桌面程序保存或另存任务时，将初始设计文件复制到 `.morph` 同级的 `morphopt_assets/`，并将相对路径写入 `params.file`。迁移任务时，需一并复制该目录及任务引用的其他外部文件。

## 工况数值

`loads` 负责定义载荷的作用对象，`steps.params.step_values` 按工况名给出参数。两个工况共用同一个 `pressure_1`。

```json
{
  "load_case_1": {"pressure_1": [0.06]},
  "load_case_2": {"pressure_1": [-0.06]}
}
```

若要比较较小压差下的响应，可在副本中将两项改为 `[0.04]` 和 `[-0.04]`，保留工况名称。目标函数仍会读取相同的两个参考点分量。

## 求解分组

`solver.params.task_step_list` 中每个子数组是一条求解序列。原算例显式列出 `[["load_case_1"]]`，求解器为剩余工况 `load_case_2` 建立独立序列。两个工况分别从各自的初始状态求解。

渐增加载可采用 `[["preload", "working"]]`，其中 `working` 使用 `preload` 的平衡解作为初值。两个工况各自声明完整的目标载荷值。求解分组描述初值传递关系，运行时的设备列表决定可同时工作的求解线程数。

下一章 · [目标函数与灵敏度](objectives.md)
