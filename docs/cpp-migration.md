# MorphOpt 内核与弯曲驱动器

[项目首页](../README.md) · [编码规范](coding-rules.md)

## 当前框架

[原生任务](../example/03_bending_actuator.morph)与[自定义变量任务](../example/03_bending_actuator_python.morph)共用一个可执行文件。任务沿用 UI 的 JSON 节点组织和双工况参数。业务职责沿用原 Python 工程的模块划分，基线为 Git 提交 `c987070`。

| 组件 | 当前职责 |
|---|---|
| `src/cli/main.cpp`、`opt_runner` | 处理命令行参数并在当前进程中检查、优化和手动续算 |
| [`optcore/task_parser`](../src/include/optcore/task_parser.h) | `TaskParser` 读取任务 JSON、应用命令行覆盖、解析表达式、构造 C++ 组件并保存有效配置 |
| `optcore/controller` | `Controller` 持有各组件，通过 `opt_loop`、`step`、`save` 管理外层迭代和存档 |
| `optcore/modelparams/params` | `Params` 组合几何、有限元和材料三个集合，负责 `reinitialize`、`create_feamodel` 和 `save` |
| `optcore/modelparams/baseparam` | `BaseParams` 负责注册、按名称查询和按声明顺序遍历组件 |
| `optcore/modelparams/geometry`、`parts/base_part` | `GeometryParams::generate` 创建装配，`Part::add_to_assembly` 登记部件及其实例 |
| `optcore/modelparams/feaparams`、`fea/` | `FEAParams::create_fea` 调用各组件的 `modify_fea` 完成注册。`work_condition` 通过 `load_parameters` 组装指定工况 |
| `optcore/modelparams/materialsparams`、`materials/` | `MaterialsParams` 核对材料分配，调用 `HomogeneousMaterial::set_materials` 设置本构 |
| `shapeopt/boundary_part`、`surfaces/` | `BoundaryPart` 负责控制网重初始化、恢复、保存和体网格生成。`CPGEOSurface` 持有圆柱参数和本面的镜像约束 |
| `optcore/solver` | `Solver` 核对设备和工况分组，调用 TorchFEA 求解并检查收敛 |
| `optcore/objfunc` | `ObjectiveFunction` 校验工况和载荷依赖，调用目标函数，执行灵敏度分析并保存有限元结果 |
| `optcore/updaters`、`strategies` | `Updaters` 先用 `update` 求出全部增量，再用 `update_variables` 统一写回。`BaseUpdater::solve_subproblem` 通过嵌套的 `Optimizer::LBFGS` 求解固定权重的子问题 |
| `shapeopt/update_boundary_part` | `UpdaterBoundaryPart` 准备采样数据，投影试探增量，在 `closure` 中汇总各项，并将最终控制点写回部件 |
| `shapeopt/strategies` | `AdaptiveShapeUpdate` 校准权重、安排子求解与重试，保存和恢复策略状态 |
| `shapeopt/objectivefuncs/` | `ShapeDerivative`、`Fairness`、`Distance`、`Cylinder` 分别实现自己的求值逻辑。镜像定义在 `surfaces/cpgeo_constraints` |
| `optcore/history`、`postprocess/snapshots` | `History` 读取已提交步号并写入历史记录。后处理模块导出设计快照 |
| `optcore/python_variable`、`src/python/objective.py` | 有自定义变量时按需启动独立进程，交换工况存档、变量值和节点梯度 |

C++ 直接调用 CPGEO 的 C 接口和 TorchFEA 的 C++ 内核、CAD 及灵敏度模块。形状子问题使用 ATen 和自动微分，工况并行由 TorchFEA 调度。NPZ 使用 libzip 读写，VTK 原生库负责视图和预览。命令行检查无需 GPU。

当前求解范围为单个 BoundaryPart、一个外壳与内腔、线性四面体、均质 NeoHookeanLnJ 材料和示例中的有限元组件。任务保留材料密度参数。当前 TorchFEA C3D4 静力接口只绑定本构，该算例没有惯性或重力项。

### 与 Python 版的对应关系

头文件和实现分别在 `src/include/` 与 `src/kernel/` 下沿用原 Python 模块路径。纯参数类型和简单内联实现只保留头文件。

- 部署单元为 `.morph` 任务和一个 `morphopt` 可执行文件。程序直接链接原生库。自定义变量的辅助脚本作为文本随程序打包，只有任务包含 `python` 变量时才运行解释器。
- `opt_runner` 直接运行 `Controller::opt_loop`，期间一直使用同一组对象。每步先保存模型和工况结果，最后提交历史记录。
- `BaseUpdater::Optimizer` 的实现和 `QuadraticHistory` 都放在 `optcore/updaters.cpp`。曲率对只在一次子求解内有效，张量与控制点保留在同一设备，避免每次向量运算在 CPU 和 GPU 间传输。
- Python 的 `BasePart` 在 C++ 中命名为 [`Part`](../src/include/optcore/modelparams/parts/base_part.h)。每个 `Part::Instance` 保存名称、三维平移和以弧度表示的旋转向量。部件未声明实例时自动创建同名零位姿实例。实例名在整个装配中唯一。载荷引用实例名，材料和形状更新器引用部件名。
- [`FEAParams`](../src/include/optcore/modelparams/feaparams.h) 沿用 `fea_steps_params[工况名][组件名][参数下标]` 的结构。每个工况先复制组件默认值，再覆盖任务中给出的分量。压力默认值为零。耦合引用在所有组件登记后检查，允许参考点定义在耦合之后。
- `Params::create_feamodel` 依次调用 `geometry.generate`、`feamodel.create_fea`、`materials.set_materials` 和 TorchFEA 的 `initialize`。加载任务时，更新器节点中的 `symmetry_constraints` 按曲面索引分配给对应的 `CPGEOSurface`，之后重建控制网只需读取曲面自身的定义。

## 用 C++ 定义目标函数

[完整 C++ 算例](../example/03_bending_actuator.cpp) 与 [`TaskParser::parse`](../src/kernel/optcore/task_parser.cpp) 共用组件的构造与注册接口。几何通过 `add_part` 登记部件，有限元通过 `add_component`、`add_step` 登记组件和工况，材料通过 `add_material` 关联部件。控制器统一检查部件绑定、材料分配和求解顺序。

`Controller` 通过 `m_params.m_geometry` 持有部件的 `std::shared_ptr`。定义算例时，将同一个 `part` 传给 `add_part(part)` 和 `UpdaterBoundaryPart(part, ...)`。更新器只保存 `std::weak_ptr`，通过 `part()` 在访问期间取得临时强引用。最后一个强引用释放后，再访问部件会抛出带部件名的异常。

如果只改目标，引入 `optcore/task_parser.h`，在 `define_task()` 中保留第 6 节的 `objective_function` 和 `objective`，其余配置交给解析器读取。在目标定义后直接返回任务。

```cpp
morphopt::TaskParser parser("example/03_bending_actuator.morph");
return parser.parse(std::move(objective));
```

`TaskParser` 在加载任务时解析内置表达式，把变量名和运算顺序转换为 C++ 回调。重复使用同一变量时，每次目标求值只读取一次响应，每项的符号和顺序仍保留在日志中。执行时，内置目标与手写 C++ 目标都通过 `m_function(states, bound)` 求值，统一使用 TorchFEA 的 `get_jacobian_sensitivity`。载荷列表为空时不计算载荷雅可比。含 Python 变量的表达式由常驻子进程求值和求导。

传入目标后跳过文件里的目标节点。示例中的相对路径从启动目录解析，手动续算时也需要能读取同一份配置。完全由 C++ 定义的算例只需归档程序和运行库。

- `states.at(step)` 是 TorchFEA 的 `StaticSensitivityState`。用 `state.apply()` 切换到当前工况，再通过 `get_rgc_slice` 和 `gc_to_rgc` 读取参考点位移或转角。
- `design["geometry/actuator"]`、`design["feamodel/RP_1"]` 和 `design["materials/material_1"]` 是当前可微设计变量。直接依赖设计的目标项和通过平衡解产生的梯度会累加。
- 需要载荷雅可比时，可给 `ObjectiveFunction` 第三个参数传入 `{"pressure_1"}`，再访问 `state.m_jacobian.at("pressure_1")`。行对应广义坐标，列对应载荷参数。
- 回调返回单个浮点张量。自定义 C++ 目标默认以 `objective_0` 保存总值。需要在日志中单独记录各项时，可返回 `ObjectiveFunction::Result`，同时提供可微标量和带符号的分项数值。

## 弯曲驱动器

| 项目 | 参数与行为 |
|---|---|
| 部件 | `BoundaryPart` 名称 `actuator`，实例 `actuator-1`，无平移或旋转。外表面 `surface_0_All`，`fea_seed_size=1.0`，`mesh_order=1` |
| 外圆柱 | CPGEO 曲面 0，半径 8，长度 80，起点 (0, 0, 0)，固定端盖 |
| 内圆柱 | CPGEO 曲面 1，半径 4，长度 74，起点 (0, 0, 3)，端盖不固定 |
| 共同设置 | 两面均可更新，`seed_size=1.0`，`perturbation_L=10.0`。每面均关于 xz 平面（y = 0）和 xy 平面（z = 40）镜像 |
| 材料 | `material_1` 为 `HomogeneousMaterial`，采用 `NeoHookeanLnJParams(mu=0.482, kappa=4.8)`，密度 `1.08e-9` |
| 约束与接触 | `surface_0_Bottom` 固定自由度 0、1、2，`surface_0_Head` 耦合到 (0, 0, 80) 的 `RP_1`。内外表面各自启用 `SelfContact` |
| 载荷 | `pressure_1` 作用于 `surface_1_All`。`load_case_1` 为 +0.06，`load_case_2` 为 −0.06 |
| 执行 | 顶层 `device` 指定主设备 `cuda:0`。更新器节点的 `params.device` 为 `cuda:0`。求解器节点的 `params.process_devices` 为 `["cuda:0"]`，两个工况共用一个 TorchFEA 工作线程 |
| 几何更新 | `UpdaterBoundaryPart` 绑定 `actuator`，采用一阶 `ShapeDerivative` 和 `AdaptiveShapeUpdate`。每次子求解最多 50 步，`max_step_length=0.5`，每轮最多 3 次子求解 |
| 自适应参数 | `initial_tolerance=0.05`，`final_tolerance=0.0`，`tightening_increment=0.0002`，`violation_tolerance=0.1`，`weight_change_limit=10.0` |
| 几何罚项 | `Fairness(max_curvature=1.0)`、`Distance(min_distance=[[2.5, 2.5], [2.5, 2.5]])`、`Cylinder(radius=10.0, height=80.0, bottom=0.0)` |

工况组 `task_step_list` 仅列出第一个工况。初始化后独立求解组为 `[["load_case_1"], ["load_case_2"]]`。目标最小化负压转角与正压转角之差，单位为弧度。

### 目标变量

在 `kind = objective` 节点的 `params.objective_function` 中设置 `variables` 和 `expression`。现阶段支持标量变量名以及二元 `+`、`-`，所有声明的变量都要参与表达式。

| 变量 | 字段 | 本例取值 |
|---|---|---|
| `python` | `steps`、`loads`、`function`、`source` | `positive_ry` 用内嵌函数读取正压工况下 `RP_1` 的 `ry` |
| `displacement` | `step`、`reference_point`、`component` | `negative_ry` 读取负压工况下同一参考点的 `ry` |

`expression` 为 `-positive_ry + negative_ry`，按表达式顺序把带符号的两项记为 `objective_0` 和 `objective_1`。原生示例中两个工况都使用内置位移变量。自定义示例仅将 `positive_ry` 替换为函数。分量顺序为 `ux, uy, uz, rx, ry, rz`。

- `source` 直接保存在任务中。`check` 只解析语法、检查顶层函数名和编译源码。启动优化前的检查使用短时进程。首次计算混合目标时启动一个常驻 Python 子进程，后续迭代复用解释器和已导入的库。优化退出时回收子进程。通过 `MORPHOPT_PYTHON` 指定解释器，默认使用 `python3`。
- `steps` 列出回调所需的工况。回调接收一个按工况名索引的 TorchFEA 状态字典。每次取值前调用 `state.apply()`，只在当次回调内使用状态。
- `loads` 声明需要读取的载荷雅可比列，每项必须为 `[载荷名, 参数下标]`。当前仅接受标量压力的第 0 列。本例读取平衡位移，填 `[]`。有载荷依赖时使用 TorchFEA 的雅可比灵敏度接口。
- 每次求值返回有限、保留计算图的零维张量。每个变量每次求值计算一次。用户回调不要调用 `.item()` 或 `.detach()` 断开梯度。

### 端到端设计灵敏度

一次分析在当前平衡点和当前网格拓扑上计算物理目标的总导数。两份示例都把结果写入 `log/femodel&results/design_gradient_N.npz`。数组形状与对应的设计变量一致。

| NPZ 键 | 形状 | 含义 |
|---|---|---|
| `geometry/actuator` | `[控制点总数, 3]` | 按曲面声明顺序拼接所有 `is_updatable=true` 的 CPGEO 控制点，每行按 XYZ 排列 |
| `feamodel/RP_1` | `[3]` | 参考点初始位置的 XYZ 导数 |
| `materials/material_1` | `[2]` | NeoHookeanLnJ 的 `mu`、`kappa` 导数 |

在 ReferencePoint 或 HomogeneousMaterial 的 `params` 内设置 `"sensitivity": true` 即可启用对应分量，省略时默认关闭。两个示例都启用了这两组导数。梯度对应第 N 次求解时的设计。控制点灵敏度保留施加镜像、端盖和步长约束之前的物理梯度。形状更新器处理这些约束并更新几何。材料和参考点只输出灵敏度，仍保持原值。工况里的压力是已知载荷。`loads` 选择目标使用的载荷雅可比，不会自动把压力注册为设计变量。

自定义变量可继续使用 `fn(states)`，也可以声明 `fn(states, design)`。其中 `design` 按集合、组件名索引，取出的张量保留计算图。下面的示例计算正压转角与剪切模量的乘积，既有转角随材料变化产生的间接导数，也有乘积中模量的直接导数。

```python
def weighted_ry(states, design):
    """Return the pressure-induced rotation weighted by shear modulus.

    Args:
        states (dict): Requested equilibria.
        design (dict): Differentiable coordinates by collection and component.

    Returns:
        torch.Tensor: Scalar weighted rotation.
    """
    state = states["load_case_1"]
    assembly = state.apply()
    begin, _ = assembly.get_rgc_slice("RP_1")
    ry = assembly.gc_to_rgc(state.gc)[begin + 4]
    mu = design["materials"]["material_1"][0]
    return mu * ry
```

**增加新的参数化方式**

1. 在组件中实现 `obtain_design_sensitivity_vars()`，返回当前独立变量。可使用原始张量形状。固定组件返回未定义张量。
2. 实现 `modify_assembly(design, model)`，使用可微运算将这些变量写入临时模型。映射后的参数必须重现求解时的模型。CPGEO 使用固定采样点的稀疏基函数计算控制点增量引起的节点增量。划分网格、连通关系和重建判据不参与微分。
3. [Params](../src/kernel/optcore/modelparams/params.cpp) 按几何、有限元、材料的顺序收集和绑定组件。[ObjectiveFunction](../src/kernel/optcore/objfunc.cpp) 将设计变量拼成一个向量，按原形状还原变量和梯度。需要多个组件共享同一变量时，可在 `Params::modify_assembly` 中组合，或直接向 `design_gradient` 传入自定义 `ApplyDesign`。见[高度同时影响节点与剪切模量的测试](../tests/test_objective.cpp)。
4. 原生目标把完整设计向量与绑定回调交给 TorchFEA。混合目标在 C++ 保留设计到模型参数的计算图。常驻 Python 进程通过归档恢复模型及工况，把设计变量和模型参数分别作为独立输入，返回目标对设计的直接导数和对模型参数的伴随导数。C++ 通过一次向量雅可比积将各条路径累加到原始设计变量。进程间无需传递计算图或显式构建稠密雅可比。
5. 现有跨进程映射支持部件节点、参考点初始坐标及 NeoHookeanLnJ 的两个模量。通过这些字段组合新的非线性设计时，Python 端无需复写公式。引入其他 TorchFEA 可微字段时，需要在 [C++ 字段收集](../src/kernel/optcore/python_variable.cpp) 和 [Python 字段绑定](../src/python/objective.py) 同时注册。新的优化更新策略需要单独实现。

每次调用在私有临时目录交换请求、设计坐标、变量值和梯度。C++ 使用 eventfd 发出请求，Python 通过管道通知结果已写完。子进程抛出异常时，主程序记录错误并退出。独立进程不提供安全沙箱。

### 可更新曲面

形状更新范围限于 CPGEO 和 BSP。当前只读取 CPGEO 圆柱。BRep 和 NURBS 面以后只作静态几何。固定曲面不参与设计变量收集、梯度分块和控制点写回。暂未支持的曲面会在读取时报错。

## 一轮优化

1. 连续优化时沿用上一轮的 CPGEO 控制网和自适应权重。恢复任务时从已提交的存档读取。新建时重建一次。后续对控制网三角形的球面中心查询基函数，按控制点累加受影响的物理面积。只有最大影响面积严格超过最小值 5 倍时才重建。
2. 把双精度的外壳和内腔三角网格直接交给 `torchfea::cad::CADBoundary`，通过 Gmsh 生成 C3D4 网格。每次建模将 `fea_seed_size` 乘以从 [0.9, 1.1] 均匀抽样的系数。按坐标校验边界点与体网格节点的一一对应关系，再用端盖圆盘和球面上最近的固定控制点确定端部节点集。
3. 用 TorchFEA 执行正压和负压工况，要求两者都收敛。伴随回调读取可微转角，返回各组件的设计梯度。更新器按组件名取出对应的梯度。
4. 在控制网细分后的三角形上准备面积权重。曲率和拉伸使用三点积分，按基函数非零项数划分至多三组，缓存一、二阶导数。每次试算从实时控制点读取坐标。镜像映射、固定端盖和反正切步长限制共同作用于增量。
5. 自适应策略用正反两个半步探测新激活罚项的梯度尺度。每次子求解重置 L-BFGS 历史，继承上一次的终点。无曲率对且方向非零时，以方向最大绝对分量的倒数为初始步长。有曲率对时从 1 开始，保留最近 20 对。严格 Armijo 检查未通过就将试探步长乘 0.2，最大增量低于 `1e-14` 时拒绝该步。连续 11 步最大增量低于 `1e-10` 时结束当前子求解。对超过局部阈值的样本追加有上限的罚项。几何约束为软约束，检查 `peak_z` 判断当前违反程度。
6. 保存求解结果、设计快照、更新后的曲面和策略状态。先写完整的新 CSV，再原子替换旧文件。历史最后一行确定可恢复的步号。

## 结果目录

默认结果根目录为 `outputs/03_bending_actuator/03_bending_actuator_TYYYYMMDD_HHMMSS/`。下表中的 N 从 1 开始，视图步号补齐六位。几何另存第 0 步初始控制网。

| 路径 | 内容 |
|---|---|
| `cache/`、`fea/` | 保留的工作目录。三角网格在内存中传递 |
| `scripts/MAIN_SCRIPT_FOR_RESTART.morph` | 文件任务的有效配置，保留原归档文件名以便手动续算 |
| `scripts/native_task.txt` | 直接传入 C++ 控制器时记录任务标签与设备覆盖，任务定义由可执行文件提供 |
| `scripts/morphopt/morphopt` | 本次运行的完整可执行文件，使用 `resume` 恢复 |
| `Open MorphOpt.cmd`、`Open MorphOpt.desktop` | 原结果查看器启动入口，需要已安装的 morphopt-ui |
| `log/femodel&results/femodel_N.tfea` | 第 N 次求解的模型 |
| `log/femodel&results/result_load_case_{1,2}_iter_N.tres`、`load_cases.json` | 两个独立静力结果和工况顺序 |
| `log/femodel&results/design_gradient_N.npz` | 当前物理目标对各设计组件的总导数 |
| `log/views/iteration_00000N.vtm`、同名目录 | 更新前曲面、控制网、位移场 VTP 和实例工况索引 |
| `log/geometry/actuator/Surface-{0,1}_iter-N.npz` | 第 N 次更新后的控制点、三角形、参考节点、固定点和对称映射 |
| `log/geometryupdater/actuator/step_length_N.npz` | 每个控制点的步长上限，由任务中的固定上限生成 |
| `log/geometryupdater/actuator/update_strategy/adaptive_weights_N.json` | 松弛度、梯度尺度和罚项校准系数 |
| `log/params/N.jpg`、`log/materials/` | 更新后的预览图和材料目录 |
| `log/torchfea.log`、`log/morphopt.log`、`log/history_record.csv` | 求解日志、优化日志和已提交历史 |

历史列为 `iteration,objective,metrics,time,num_elements,num_nodes,optimizers`，嵌套值按 JSON 保存。第 N 步目标对应第 N 步 VTM 中的设计。第 N 步 NPZ 是下一次求解的起点，下一轮可能触发控制网重建。

外层迭代在同一进程中持续进行。任何一步报错都会结束本次运行。手动执行 `resume` 时，从历史中最后一个已提交的步骤继续。恢复时仍需兼容的原生动态库。只有含 Python 变量的任务需要 Python 环境。结果目录不复制源码。

## 日志与数值对照

`morphopt.log` 从 `Starting optimization step 0...` 开始，按建模、有限元求解、灵敏度分析、曲面更新、历史摘要的顺序输出。每次子求解每 10 步打印一次未做 asinh 调节的加权分项表，文件里保留 DEBUG 级别的表格和距离候选对数。`torchfea.log` 由 TorchFEA 写入。

对照 Python 时要使用相同的依赖、控制网、网格尺寸随机序列、设备和线程设置。分别比较每轮输入的节点、连接关系、端盖节点集，再比较工况转角和子求解记录。时间戳和实测耗时随运行环境变化。浮点累加顺序带来的控制点差异可能在下一轮重新划分网格时放大，可用同一份上一轮控制网和策略状态，单独对照下一轮。

## 验证范围

`check_bending`、`check_bending_cpp`、`task_components`、`invalid_tasks` 检查任务和组件引用。`objective_gradient` 在同一份小型 CPU 模型上对照内置表达式、C++ 回调和 Python 混合目标的各组梯度，用中心差分核对耦合高度、材料、参考点和载荷雅可比的灵敏度，并检查目标直接依赖设计变量时的梯度累加。`shape_gradient` 校验 CPGEO 映射、转置累加，并用中心差分检查一阶形状目标、曲率、间距和圆柱约束的方向导数。`bending_native` 在禁用解释器的环境中完成原生优化，再从外部回读结果。`bending_resume` 在粗网格上连续运行三轮，检查常驻 Python 进程复用。首轮和手动续算时分别注入异常，检查程序直接退出并保留最后一次提交，再手动续算一轮，回读模型、工况结果、控制网和 VTK 位移场核对历史。
