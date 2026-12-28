# MorphOpt 原生内核与任务定义

[开发文档](README.md) · [项目首页](../../README.md) · [编码规范](coding-rules.md)

## 当前框架

[原生任务](../../example/03_bending_actuator.morph)与[自定义变量任务](../../example/03_bending_actuator_python.morph)共用一个可执行文件。任务沿用 UI 的 JSON 节点组织和双工况参数。业务职责沿用原 Python 工程的模块划分，基线为 Git 提交 `c987070`。

| 组件 | 当前职责 |
|---|---|
| [`src/cli/command.cpp`](../../src/cli/command.cpp) | 文件任务和 C++ 算例共用 `check`、`run`、`resume` 命令的参数解析和配置检查 |
| [`optcore/task_parser`](../../src/include/optcore/task_parser.h) | [`TaskParser` 的实现](../../src/kernel/optcore/task_parser.cpp)集中处理任务 JSON、资产路径、组件构造和目标表达式，并把任务定义交给 `History` |
| [`optcore/controller`](../../src/kernel/optcore/controller.cpp) | `Controller::optimize` 新建任务或手动续算，调用 `step` 和 `save` 管理外层迭代 |
| `optcore/modelparams/params` | `Params` 组合几何、有限元和材料三个集合，负责 `reinitialize`、`create_feamodel` 和 `save` |
| `optcore/modelparams/baseparam` | `BaseModelComponent` 保存组件名，`DesignMapping` 定义设计变量的读写接口，`BaseParams` 负责注册、按名称查询和按声明顺序遍历组件 |
| `optcore/modelparams/geometry`、`parts/base_part` | `Part::build_part` 返回部件定义，`GeometryParams::generate` 注册部件及其实例并返回装配定义 |
| `optcore/modelparams/feaparams`、`fea/` | 各组件持有 TorchFEA 的原生定义。`FEAParams::add_step` 注册工况，`add_to_assembly` 返回包含载荷和边界条件的装配定义 |
| `optcore/modelparams/materialsparams`、`materials/` | 按部件或单元块分配均质材料和 SIMP 材料，绑定本构模型和设计参数 |
| `shapeopt/boundary_part`、`surfaces/` | 管理 CPGEO 圆柱与球面、周期 BSP 圆柱和固定 STL 边界，生成体网格并建立边界采样到有限元节点的映射 |
| [`shapeopt/surfaces/shape_samples`](../../src/include/shapeopt/surfaces/shape_samples.h) | 为一次形状子优化保存曲面采样、积分权重和约束投影数据 |
| `optcore/solver` | `Solver` 核对工况分组，按启动时选定的工作设备调用 TorchFEA 求解，检查收敛后返回含各工况结果的模型 |
| `optcore/objfunc` | `ObjectiveFunction` 校验工况和载荷依赖，调用目标函数，执行灵敏度分析并保存有限元结果 |
| `optcore/objectivevars/` | 目标变量接口及位移、工作空间、C++ 标量函数与 Python 回调的实现 |
| `optcore/updaters`、`strategies` | `Updaters` 先用 `update` 求出全部增量，再用 `update_variables` 统一写回。`BaseUpdater::solve_subproblem` 通过嵌套的 `Optimizer::LBFGS` 求解固定权重的子问题 |
| `shapeopt/update_boundary_part` | `UpdaterBoundaryPart` 准备采样数据，投影试探增量，在 `closure` 中汇总各项，并将最终控制点写回部件 |
| `shapeopt/strategies` | `SensitivityShapeUpdate` 按最近控制点的灵敏度加权。`AdaptiveShapeUpdate` 校准权重、安排子求解与重试，保存和恢复策略状态 |
| `shapeopt/objectivefuncs/` | 形状导数、二次近似、公平性、最小距离、最小半径、圆柱包络与有向体积 |
| `codesign/` | 将内腔法向偏置生成楔形单元层，并处理向内曲率半径与偏置后的间距 |
| `simp/` | 插值密度场，将材料比例和空域惩罚传给 TorchFEA，求解材料子问题 |
| `optcore/history`、`postprocess/snapshots` | `History` 创建结果目录、归档任务与可执行文件，管理目录锁和已提交步号。后处理模块导出设计快照 |
| `optcore/objectivevars/pythonvariable`、`src/python/objective.py` | 同一目标下的 Python 回调共用独立进程，按批次返回各变量的值及其对输入张量的局部偏导数 |
| [`utils/bsp_basis`](../../src/include/utils/bsp_basis.h) | 曲面和 SIMP 材料场共用的一维 B 样条基函数，计算夹持或周期节点上的函数值、一阶导数和二阶导数 |
| [`utils/tensor`](../../src/include/utils/tensor.h)、[`utils/npz`](../../src/include/utils/npz.h) | 在 LibTorch 和 TorchFEA 之间共享张量，读写 NumPy 数组存档 |
| [`utils/platform`](../../src/include/utils/platform.h)、[`utils/logging`](../../src/include/utils/logging.h) | 处理路径编码、本地时间、可执行文件定位与文件原子替换，管理 MorphOpt 和 TorchFEA 的日志 |
| [`utils/json`](../../src/include/utils/json.h)、[`utils/validation`](../../src/include/utils/validation.h) | 提供保留字段顺序的 JSON 类型和通用条件检查 |
| [`src/gui/`](../../src/gui/) | Qt Widgets 桌面程序。任务模型由 [`src/model/`](../../src/model/) 统一维护。界面绑定、编辑器、三维视口和结果页分别放在 `application/`、`widgets/`、`visualization/` 和 `postprocess/` |
| [`python/morphopt/cli.py`](../../python/morphopt/cli.py) | 定位两个程序和运行时依赖，提供 `check`、`run`、`resume` 和 `open_ui` |

[构建时](../../README.zh-CN.md#从源码构建)，[CMake](../../cmake/Dependencies.cmake) 用 `find_package` 查找 TorchFEA 与 CPGEO。两个 SDK 可由 [pyproject.toml](../../pyproject.toml) 指定的 Python 包提供，也可以通过 `CMAKE_PREFIX_PATH` 指定独立 SDK 安装前缀。两种方式均通过 `TorchFEA::cpp` 和 `CPGEO::cpp` 使用纯头文件接口，运行时由各自的动态库执行 C API 调用。

MorphOpt 与 TorchFEA 共用同一套 LibTorch。[张量转换](../../src/include/utils/tensor.h) 在库之间移交 ATen 张量句柄，保留存储和自动微分图。使用独立 LibTorch SDK 时，请确保版本和 C++ ABI 与 TorchFEA 一致。灵敏度回调借用的定义、工况和装配视图只能在回调期间使用。

控制网由 `cpgeo::api::CPGEO` 持有，形状子问题直接使用 `cpgeo::api::SurfaceSnapshot` 和 `cpgeo::api::BasisValue`。优化器用 `save(path)` 保存已接受的控制网。续算、曲面采样和 STEP 导出都用 `CPGEO::load(path)` 读取原生 `.cpgeo` 模型，Python 也可通过 `CPGEO.load(path)` 直接读取。模型包含参考节点、固定点、对称生成器和对应关系。固定端盖的中心和半径由任务定义恢复。

形状子问题使用 ATen 和自动微分，工况并行由 TorchFEA 调度。BSP 控制网、材料场和优化器数组使用 NPZ 格式，由 MorphOpt 自带的 libzip 和 zlib 读写。内核直接写出压缩的网格、位移与密度数据，无需链接 VTK。预览和图片导出由 C++ 桌面程序按需完成。命令行检查无需 GPU。

几何集合可注册多个部件，每个部件可定义多个实例。固定部件包括 CAD 历史、结构化六面体盒和 INP 网格。CAD 边界采用三角面网格，单元的二次插值由 TorchFEA 在初始化时展开。日志按实例记录展开后的节点数。界面选区仍引用原始部件上的命名节点集和面集。

均质材料包括 LinearElastic、NeoHookean、NeoHookeanLnJ、MooneyRivlin、Yeoh、Gent、ArrudaBoyce 和 Ogden。SIMP 在高斯点插值控制场，经 sigmoid 与 RAMP 得到相对刚度。其设计梯度针对原始控制变量。体积分数按积分权重计算，材料更新使用 FixedUpdate，支持 Sensitivity、QuadraticSensitivity 和 DensityFieldMinimize。

### 桌面界面

桌面程序 `morphopt-ui` 使用 Qt Widgets 和 VTK。内核程序 `morphopt` 链接 TorchFEA 和 CPGEO，保持无界面运行。两者通过 `QProcess`、任务文件、标准输出和结果目录通信。Python 中的 `morphopt.open_ui()` 打开编辑器，`morphopt.open_ui(result_dir)` 直接进入优化过程页，`morphopt.open_ui(task=path)` 载入任务。三种调用都返回子进程对象。

用 `morphopt-ui example/03_bending_actuator_python.morph` 打开定义。编辑器的模型树、JSON 预览和运行输入共用一份定义。点击运行时，界面将当前编辑状态写入临时任务，解析相对路径，再调用 `morphopt run`。界面从进程输出的 `Result:` 行取得本次结果路径。主设备和求解器设备随启动命令传入。导出 Python 启动脚本时，界面将脚本、同名任务和引用的 `morphopt_assets/` 放在同一目录。

独立桌面版使用 `-DMORPHOPT_BUILD_KERNEL=OFF` 构建。独立压缩包和 wheel 都使用 `MORPHOPT_STATIC_UI=ON`，安装时将 Gmsh、CPGEO 和所需的动态库放在 `bin/`（Windows）或 `bin/lib/`（Linux 和 macOS）。移动时保留整个目录结构。定义页按参数预览 CPGEO 和 BSP 曲面。CAD、INP 预览、导出以及已保存的有限元工况通过同一桌面程序的 `--worker` 子进程处理，可单独取消。主窗口和子进程均无需 Torch、TorchFEA 或 Python。CPGEO 直接链接 Gmsh。桌面程序启动时从随附目录加载两个库，打开任务、浏览结果和导出 STEP 均无需外部 SDK。

“任务文件”页展示完整参数和解析后的资产路径。“资产”页可查看每个文件的来源、引用位置、导出路径和预览。保存任务时，能相对表示的文件路径会相对于目标目录写入。另存为会同时调整历史记录中的路径，撤销和重做仍可找到原来的资产。

在“设置 → 外观 → 可视化设置”里可以调整视口并预览效果。桌面程序和命令行共用 `morphopt_archive` 中的 C++ 代码，从选中步骤的控制网或材料场按指定尺寸重新采样。CPGEO 后处理通过 `sample_mesh()` 直接获取物理坐标和三角形。形状优化通过 `sample_reference_mesh()` 获取计算基函数和导数所需的参考球坐标。

内核的 `morphopt step SURFACE.cpgeo OUTPUT.step` 和桌面端的 `morphopt-ui --worker step SURFACE.cpgeo OUTPUT.step` 分别在自己的进程中导出 STEP 实体。两者共享 `morphopt_archive` 的导出入口。CPGEO 曲面直接调用 `CPGEO::load(path).export_step(output)`，由 CPGEO 完成拟合、缝合和实体校验。BSP 曲面从 `.npz` 读取周期控制网，使用 Gmsh C API 构建柱面与端盖。Python 启动器在启动进程前设置动态库搜索路径，并通过 `TORCHFEA_GMSH_LIBRARY` 指定 TorchFEA 使用的 Gmsh。BSP 有限元剖分与 STEP 导出共用封闭实体的构造逻辑。TorchFEA 负责边界装配和体网格剖分。

用 `morphopt-ui --result 结果目录` 查看任务。界面读取 `.tfea` 模型和 `.tres` 保存的广义坐标，恢复节点位移、应力和应变。只查看存档时无需重新求解。未找到优化内核时，载荷只读，优化、续算和重算按钮禁用。

启用内核后，选择第 N 步继续默认从 N + 1 开始，可以调整设备和起始步。勾选保留原结果会传入 `--keep-original`。修改载荷后点击“运行有限元”会调用 `morphopt analyze REQUEST.json OUTPUT_PREFIX`，将新工况的云图、表格和求解结果保存在临时目录，用户可以单独导出。

独立分析按迭代步保留。在同一任务中切换步骤后再返回，可以继续查看之前的重算结果。切换任务或关闭窗口会清理临时分析，需长期保留的结果应先导出。

### 原始 UI 任务

五个算例各有原生任务、使用 Python 目标函数的任务和独立的 C++ 定义。用 UI 或命令行打开 `*_python.morph` 即可调用对应脚本中的 `objective(states)`。运行 `cmake --build build --target examples -j 4` 可构建表中的五个 C++ 程序。

`ObjectiveFunction::Variables` 按名称统一管理 `ObjectiveVariable`。`Displacement`、`Workspace` 和 `NativeVariable` 通过 `ScalarVariable::evaluate` 分别计算位移响应、工作空间度量和用户提供的 C++ 标量函数。`PythonVariable` 保存单个回调的定义，其嵌套类 `Session` 负责同一目标函数的脚本检查、批量求值和局部偏导数交换。`metrics_terms` 对应的观测变量沿用相同接口，按声明顺序单独保存。所有变量均在同一组平衡状态下求值。C++ 按表达式组合标量，TorchFEA 对最终目标统一求导。

| 任务 | 优化量 | 对应实现 |
|---|---|---|
| [01_extension_actuator](../../example/01_extension_actuator.morph) · [`extension_cpp`](../../example/01_extension_actuator.cpp) | 双工况轴向位移差 | 旋转和镜像对称的 CPGEO 控制点 |
| [02_twist_actuator](../../example/02_twist_actuator.morph) · [`twist_cpp`](../../example/02_twist_actuator.cpp) | 双工况绕 Z 轴转角差 | 旋转对称的 CPGEO 控制点 |
| [03_bending_actuator](../../example/03_bending_actuator.morph) · [`bending_cpp`](../../example/03_bending_actuator.cpp) | 双工况绕 Y 轴转角差 | 镜像对称的 CPGEO 控制点 |
| [04_workspace3T](../../example/04_workspace3T.morph) · [`workspace3T_cpp`](../../example/04_workspace3T.cpp) | 三输入位姿工作空间取负 | 24 个工况、三路压力导数与 `ux, uz, ry` 边界积分 |
| [05_gripper](../../example/05_gripper.morph) · [`gripper_cpp`](../../example/05_gripper.cpp) | 夹爪末端 Y 向位移 | CAD 布尔运算、参考点导向、弹簧、自接触、SIMP 材料场和体积分数约束 |

`.morph` 中的求解器通过 `task_step_list` 定义工况链。任务文件不配置设备或工作线程数。每次 `run` 和 `resume` 都用 `--device` 指定形状和材料更新的主设备。`--solver-devices` 按顺序为每个 TorchFEA 工作线程指定设备，省略时在主设备上使用一个工作线程。启动时的分配写入 `log/morphopt.log`。

脚本和模型的相对路径以 `.morph` 所在目录为基准。MorphOpt 沿用原 Python 版的导出目录结构，将任务引用的文件保存到结果目录的 `scripts/morphopt_assets/`，并在 `scripts/MAIN_SCRIPT_FOR_RESTART.morph` 中使用相对于该任务副本的路径。遇到同名文件时自动区分文件名，原始任务和输入文件保持不变。

`result_folder` 指定新任务的结果父目录，相对路径以启动目录为基准。若原值是绝对路径，归档副本将它改为 `outputs/<任务名>`。续算使用命令中指定的结果目录，`--keep-original` 在其旁边新建目录并复制归档资源。

| 输入 | 原任务字段 | 归档任务字段 |
|---|---|---|
| Python 变量 | 脚本路径 `file` 或内嵌源码 `source` | `file` 引用归档的 `.py` 文件 |
| INP 部件 | `mesh_file` | `mesh_file` 引用网格副本 |
| STL 曲面 | `path_stl` | `path_stl` 引用曲面副本 |
| CAD 操作 `StepImport` | STEP 路径 `file` 或内嵌模型 `data` | `file` 引用归档的 STEP 文件 |

### 与 Python 版的对应关系

内核沿用原 Python 模块划分。`src/include/` 下的每个头文件在 `src/kernel/` 下都有同路径、同名的实现文件。模板、参数类型和内联方法放在所属模块的头文件内。命令行接口和实现放在 `src/cli/`。

- 部署单元为 `.morph` 任务和一个 `morphopt` 可执行文件。程序直接链接原生库。自定义变量的辅助脚本作为文本随程序打包，只有任务包含 `python` 变量时才运行解释器。
- `Controller::optimize` 在当前进程内连续运行，期间一直使用同一组对象。每步先保存模型和工况结果，最后提交历史记录。TorchFEA 在运行时按需加载 Gmsh 和 MKL，尊重 `TORCHFEA_GMSH_LIBRARY` 和 `PYPARDISO_MKL_RT` 指定的路径。
- `optcore/updaters.cpp` 中的 `LBFGSHistory` 只保存单次子求解的曲率对。`optcore/quadratichistory` 为形状和材料的二次近似保留跨外层迭代的 SR1 历史，控制网布局变化时自动重置。
- Python 的 `BasePart` 在 C++ 中命名为 [`Part`](../../src/include/optcore/modelparams/parts/base_part.h)。每个 `Part::Instance` 保存名称、三维平移和以弧度表示的旋转向量。部件未声明实例时自动创建同名零位姿实例。实例名在整个装配中唯一。载荷引用实例名，材料和形状更新器引用部件名。
- [`FEAComponent<Definition>`](../../src/include/optcore/modelparams/fea/base_component.h) 直接持有公开的定义对象。例如 `Pressure` 持有由 `torchfea::api::LoadDefinition::pressure` 创建的载荷定义，校验和装配使用同一份实例名与表面名。所有组件登记后再检查引用，允许耦合先于参考点声明。参考点参与灵敏度计算时，仅在本次求导的装配中替换其位置定义。
- [`FEAParams::add_step`](../../src/kernel/optcore/modelparams/feaparams.cpp) 直接接收 `torchfea::api::WorkCondition`，保留传入的原生载荷参数，省略的载荷使用组件的默认参数。`m_work_conditions` 按名称保存工况，`m_steps` 保留注册顺序。C++ 使用 TorchFEA 的原生参数顺序，见[夹爪示例](../../example/05_gripper.cpp)。接地弹簧在 `.morph`、TorchFEA、界面和目标函数的雅可比矩阵中统一使用 `[k, L0, Px, Py, Pz]`。
- `Part::build_part()` 返回独立的 `torchfea::api::PartDefinition`。`GeometryParams::generate()` 统一注册部件和实例，返回 `torchfea::api::AssemblyDefinition`。`Params::create_feamodel` 依次接收 `feamodel.add_to_assembly` 和 `materials.set_materials` 返回的装配定义，再创建并初始化 `torchfea::api::FEAController`。部件与材料由控制器下属的参数集合共享持有，更新器通过弱引用访问同一对象。先计算所有增量，再统一写回各自的设计变量。

## C++ 目标函数定义

[完整 C++ 算例](../../example/03_bending_actuator.cpp) 与 [`TaskParser::parse`](../../src/kernel/optcore/task_parser.cpp) 共用组件的构造与注册接口。几何通过 `add_part` 登记部件，有限元通过 `add_component`、`add_step` 登记组件和工况，材料通过 `add_material` 关联部件。控制器统一检查部件绑定、材料分配和求解顺序。

`bending_cpp` 的 `main()` 位于算例文件末尾。无参数启动时直接执行以下代码，主设备为 `cuda:0`，两张卡分别运行一个求解线程。

```cpp
ThisController controller;
controller.m_solver->set_devices({"cuda:0", "cuda:1"});
controller.optimize("cuda:0", 100);
```

省略 `optimize` 的第二个参数时持续运行到手动停止。自己编写主程序时，直接调用控制器只需链接 `morphopt_kernel`。需要支持命令行时，可以像算例一样链接 `morphopt_cli`，通过 `run_cli(argc, argv, &controller)` 处理命令行参数。此时设备和步数由命令行指定。

纯 C++ 任务续算时用原任务类 `ThisController` 构造控制器，设置 `controller.m_run_dir = run_dir` 后再选设备和步号。归档会复制当前可执行文件，示例的归档程序也接受 `resume` 命令。

文件任务新建时用 `morphopt::TaskParser(path).parse()`。续算时先从结果目录加载任务定义，调整求解器设备，再由 `optimize` 读取选定的设计和更新器状态。以下示例读取已保存的第 9 步，从第 10 步开始计算 5 步，原结果保留在原目录。

```cpp
auto controller = morphopt::Controller::load(run_dir);
controller.m_solver->set_devices({"cuda:0", "cuda:1"});
const auto new_dir = controller.optimize("cuda:0", /*count=*/5, /*start_step=*/10, /*keep_original=*/true);
```

调用 `controller.m_solver->set_devices({})` 可恢复单个工作线程跟随主设备的设置。省略起始步时，从最后一次已提交的更新继续。回退到其他步号时重新加载控制器，避免复用内存里后续步骤的设计。

`Controller` 通过 `m_params->m_geometry` 持有部件的 `std::shared_ptr`。`GeometryParams::define_interface` 调用 `add_part` 注册部件。`Updaters::define_updater` 通过 `p_params.m_geometry->shared_interface<BoundaryPart>("actuator")` 取得已注册的部件并传给形状更新器。更新器只保存 `std::weak_ptr`，通过 `part()` 在访问期间取得临时强引用。最后一个强引用释放后，再访问部件会抛出带部件名的异常。

`BoundaryPart` 按声明顺序在 `m_surfaceinterfaces` 中持有曲面。任务文件中的 `surface_index`、约束和存档共用这一顺序。每个曲面通过 `BaseSurface` 保存采样节点、三角面片和体网格节点编号。重新划分体网格时，`BoundaryPart::build_part()` 为每个曲面建立新的节点对应关系。

`CPGEOSurface` 和 `BspSurface` 通过 `ControlPointSurface` 提供控制点更新、可微映射、刚体跟随和存档接口。它们的静态工厂根据半径、位置等参数生成初始控制网。局部镜像、旋转等约束通过曲面的 `add_constraint` 注册，曲面之间的刚体跟随关系通过 `BoundaryPart::add_relation` 注册。固定的 `MeshSurface` 直接使用 STL 顶点和面片，参与网格划分和几何约束，不占用设计变量。

CPGEO 首次建模后释放初始网格。续算时从归档恢复控制点、参考节点、固定端盖和对称映射。只有首次建模或最大控制点影响面积超过最小值的 5 倍时才重建。

BSP 每轮按当前控制网构造闭合 BRep。Gmsh 按本轮有限元尺寸剖分侧壁和两个端盖。TorchFEA 将这些三角面与其他边界组合后剖分体网格。续算时保留初始控制网作为公平性计算的参考。

`BspSurface::match_coordinates` 沿用 Python 版的节点匹配规则。侧壁节点的高度处于控制网最低点以上和最高点以下，距两端均大于 `1e-5`。KD 树在加密参数网格上寻找最近采样点，以该点的参数坐标为初值，通过带回溯的 Newton 迭代最小化空间距离。匹配位置的基函数系数在本轮灵敏度计算中保持固定。距曲面节点最低或最高位置的轴向距离小于 `0.001` 的节点分别归入 `Bottom` 和 `Head`。体网格节点按对应关系接收投影坐标，二阶边节点由 TorchFEA 在装配时生成。

单独替换物理目标时，引入 `optcore/task_parser.h`，将派生类实例交给解析器。其余配置从任务文件读取。

```cpp
morphopt::TaskParser parser("example/03_bending_actuator.morph");
auto controller = parser.parse(std::make_unique<ThisController::ObjectiveFunction>());
```

桌面端按变量引用顺序预览指标，将变量定义和表达式原文写入 `.morph`。内核的 `TaskParser` 按声明顺序注册目标项并生成默认求和式。`Expression` 负责语法校验与后缀指令生成。绑定当前设计时，`Expression::bind` 将变量回调与当前观测指标绑定为 `ObjectiveFunction::Function`。表达式和手写 C++ 目标共用 `function(states, design)` 调用方式，返回可微标量与历史数据。表达式中的所有运算均由 C++ 执行。每次求值只计算一次各变量的响应，历史指标保留各次引用的顺序。

传入目标后跳过文件里的目标节点。示例中的相对路径从启动目录解析，手动续算时也需要能读取同一份配置。完全由 C++ 定义的算例只需归档程序和运行库。

- `states.at(step)` 是 TorchFEA 的 `StaticSensitivityState`。用 `state.apply()` 切换到当前工况，再通过 `get_rgc_slice` 和 `gc_to_rgc` 读取参考点位移或转角。
- `design["geometry/actuator"]`、`design["feamodel/RP_1"]` 和 `design["materials/material_1"]` 是当前可微设计变量。直接依赖设计的目标项和通过平衡解产生的梯度会累加。
- 需要载荷雅可比时，派生类可在构造函数中调用 `morphopt::ObjectiveFunction({"load_case_1"}, std::vector<std::string>{"pressure_1"})`，再访问 `state.get_jacobian("pressure_1")`。行对应广义坐标，列对应载荷参数。
- `objective_function` 返回单个浮点张量或带指标的 `Result`。自定义 C++ 目标默认以 `objective_0` 保存总值。需要在日志中单独记录各项时，可返回 `ObjectiveFunction::Result`，同时提供可微标量和各项的记录值。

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
| 执行 | 两条独立工况链。使用 `--device cuda:0` 时，两个工况共用一个 TorchFEA 工作线程。增加 `--solver-devices cuda:0,cuda:1` 可分配两个工作线程 |
| 几何更新 | `UpdaterBoundaryPart` 绑定 `actuator`，采用一阶 `ShapeDerivative` 和 `AdaptiveShapeUpdate`。每次子求解最多 50 步，`max_step_length=0.5`，每轮最多 3 次子求解 |
| 自适应参数 | `initial_tolerance=0.05`，`final_tolerance=0.0`，`tightening_increment=0.0002`，`violation_tolerance=0.1`，`weight_change_limit=10.0` |
| 几何罚项 | `Fairness(max_curvature=1.0)`、`Distance(min_distance=[[2.5, 2.5], [2.5, 2.5]])`、`Cylinder(radius=10.0, height=80.0, bottom=0.0)` |

工况组 `task_step_list` 仅列出第一个工况。初始化后独立求解组为 `[["load_case_1"], ["load_case_2"]]`。目标最小化负压转角与正压转角之差，单位为弧度。

### 目标变量

在 `kind = objective` 节点的 `params.objective_function` 中设置 `variables` 和 `expression`。[目标表达式](../reference/objective.md#变量表达式)支持标量变量、数值常量、括号、四则运算、乘方和数学函数。所有声明的变量都要参与表达式。

| 变量 | 字段 | 本例取值 |
|---|---|---|
| `python` | `steps`、`loads`、`function` 以及 `file` 或 `source` | [bending_objective.py](../../example/bending_objective.py) 中的 `objective` 计算两个工况下 `RP_1` 的 `ry` 之差 |
| `displacement` | `step`、`reference_point`、`component` | `negative_ry` 读取负压工况下同一参考点的 `ry` |

原生弯曲任务的 `expression` 为 `-positive_ry + negative_ry`，依次将 `positive_ry` 和 `negative_ry` 的原值记为 `objective_0` 和 `objective_1`。五个 Python 任务的 `expression` 均为 `objective`，函数直接返回要最小化的标量，历史记录将其记为 `objective_0`。分量顺序为 `ux, uy, uz, rx, ry, rz`。

- `file` 和 `source` 必须二选一。解析任务时，`TaskParser` 以 `.morph` 所在目录为基准解析 `file` 的相对路径，按 UTF-8 读取脚本。归档时，外部脚本直接复制，内嵌源码写入独立的 `.py` 文件。
- `function` 指定脚本中的顶层函数名。`check` 只解析语法、检查函数名和编译源码。启动优化前的检查使用短时进程。首次计算含 Python 变量的目标时启动一个常驻 Python 子进程，后续迭代复用解释器和已导入的库。优化退出时回收子进程。启动器默认使用当前解释器。独立可执行文件默认查找 `python3`，Windows 下为 `python.exe`。可通过 `MORPHOPT_PYTHON` 指定解释器。子进程按该解释器的常规导入规则加载 `torchfea`、`torch`、NumPy 和脚本需要的其他模块。
- `steps` 列出回调所需的工况。回调接收一个按工况名索引的 TorchFEA 状态字典。每次取值前调用 `state.apply()`，只在当次回调内使用状态。
- `loads` 声明需要读取的载荷雅可比列，格式为 `[载荷名, 参数下标]`。下标使用任务中的参数顺序。读平衡位移时填 `[]`。直接使用 C++ 的 TorchFEA 原生状态时按后端参数顺序访问。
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

1. 支持设计变量的组件继承 [DesignMapping](../../src/include/optcore/modelparams/baseparam.h)，实现两个纯虚函数。用 `obtain_design_sensitivity_vars()` 按原始张量形状返回当前独立变量。关闭灵敏度时返回未定义张量。固定组件无需继承该接口。
2. 实现 `modify_assembly(design, model)`，按值接收临时模型，使用可微运算绑定设计变量并返回更新后的模型。映射后的参数必须重现求解时的模型。CPGEO 使用固定采样点的稀疏基函数计算控制点增量引起的节点增量。划分网格、连通关系和重建判据不参与微分。
3. [Params](../../src/kernel/optcore/modelparams/params.cpp) 按几何、有限元、材料的顺序收集和绑定组件。[ObjectiveFunction](../../src/kernel/optcore/objfunc.cpp) 将设计变量拼成一个向量，按原形状还原变量和梯度。需要多个组件共享同一变量时，可在 `Params::modify_assembly` 中组合，或直接向 `design_gradient` 传入自定义 `ApplyDesign`。见[高度同时影响节点与剪切模量的测试](../../tests/morphopt/test_objective.cpp)。
4. `ObjectiveFunction::design_gradient` 将不同变量请求的载荷雅可比列按工况和载荷合并，调用一次 `get_jacobian_column_sensitivity`。常驻 Python 进程从 `.tfea` 恢复模型，接收当前设计、平衡坐标及所选雅可比列。对每个 Python 目标变量，进程返回标量值 $v_0$ 和对各输入张量 $x_i$ 的局部偏导数 $g_i$。C++ 通过 $v = v_0 + \sum_i \langle g_i, x_i - \operatorname{detach}(x_i)\rangle$ 将变量接入计算图。附加项在当前设计处取值为零，对 $x_i$ 的一阶导数为 $g_i$。TorchFEA 据此计算整个目标对设计变量的总导数。
5. 跨进程映射覆盖部件节点、参考点初始坐标、本构参数、SIMP 权重及空域惩罚。新增可微字段需要同时更新 [C++ 字段收集](../../src/kernel/optcore/objectivevars/pythonvariable.cpp) 和 [Python 字段绑定](../../src/python/objective.py)。

每次调用在私有临时目录交换请求、输入张量、变量值和局部偏导数。C++ 和常驻 Python 进程使用两条匿名管道分别通知请求和结果就绪。子进程抛出异常时，主程序记录错误并退出。独立进程不提供安全沙箱。

### 可更新曲面

可更新曲面包括 `cpgeo_cylinder`、`cpgeo_sphere` 和 `bsp_cylinder`。CPGEO 支持任意轴旋转和镜像。球面只需半径 `r0`、目标网格尺寸 `seed_size` 和球心 `init_location`，没有端盖节点集。BSP 圆柱使用轴向夹持、周向周期的张量积基函数。体网格使用闭合三角面，形状约束在加密参数网格上计算。刚体关联面共享源面的拓扑，目标梯度通过位姿变换回传。固定 STL 三角面可用于边界和间距约束。STEP 文件可通过 CAD 历史导入。BRep 和 NURBS 不参与形状更新。

### 形状更新策略

每个更新器按声明顺序为同类目标和约束编号。例如两个有向体积项会分别记录为 `VolumeMaximization_0` 和 `VolumeMaximization_1`。各项独立保存权重和历史。

- `FixedUpdate` 每轮使用给定的约束系数求解一次子问题。
- `SensitivityShapeUpdate` 先将各轴坐标按跨度缩放，再把最近控制点的梯度模长作为采样权重。零值取该曲面上的最小正值，整面为零时取 1。CPGEO 的三角形内部积分点用重心坐标插值。权重在每轮子优化开始前计算一次，物理目标梯度保持不变。
- `AdaptiveShapeUpdate` 依据投影后的物理梯度和约束超限程度校准各项系数，并随着容差收紧安排多次子求解。手动续算时恢复上轮的容差和校准状态。

## 弯曲算例的一轮优化

1. 连续优化时沿用上一轮的 CPGEO 控制网和自适应权重。恢复任务时从已提交的存档读取。新建时重建一次。后续对控制网三角形的球面中心查询基函数，按控制点累加受影响的物理面积。只有最大影响面积严格超过最小值 5 倍时才重建。
2. 把双精度的外壳和内腔三角网格直接交给 `torchfea::api::CADBoundary`，通过 Gmsh 生成 C3D4 网格。每次建模将 `fea_seed_size` 乘以从 [0.9, 1.1] 均匀抽样的系数。按坐标校验边界点与体网格节点的一一对应关系，再用端盖圆盘和球面上最近的固定控制点确定端部节点集。
3. 用 TorchFEA 执行正压和负压工况，要求两者都收敛。伴随回调读取可微转角，返回各组件的设计梯度。更新器按组件名取出对应的梯度。
4. 在控制网细分后的三角形上准备面积权重，曲率和拉伸使用三点积分。`CPGEOSurface::grouped_basis` 按基函数非零项数划分至多三组，缓存索引和权重，求值后恢复采样顺序。BSP 的每个采样点使用相同数量的控制点，直接使用 `ControlPointSurface::Basis`。两种曲面都从当前试算控制点计算坐标和导数，共用同一套梯度回传。镜像映射、固定端盖和反正切步长限制共同作用于增量。
5. 自适应策略用正反两个半步探测新激活罚项的梯度尺度。每次子求解重置 L-BFGS 历史，继承上一次的终点。无曲率对且方向非零时，以方向最大绝对分量的倒数为初始步长。有曲率对时从 1 开始，保留最近 20 对。严格 Armijo 检查未通过就将试探步长乘 0.2，最大增量低于 `1e-14` 时拒绝该步。连续 11 步最大增量低于 `1e-10` 时结束当前子求解。对超过局部阈值的样本追加有上限的罚项。几何约束为软约束，检查 `peak_z` 判断当前违反程度。
6. 保存求解结果、设计快照、更新后的曲面和策略状态。先写完整的新 CSV，再原子替换旧文件。历史最后一行确定可恢复的步号。

## 结果目录

默认结果根目录为 `outputs/03_bending_actuator/03_bending_actuator_TYYYYMMDD_HHMMSS/`。下表中的 N 从 1 开始，视图步号补齐六位。几何另存第 0 步初始控制网。

| 路径 | 内容 |
|---|---|
| `cache/` | 预留的缓存目录 |
| `scripts/MAIN_SCRIPT_FOR_RESTART.morph` | 文件任务的有效配置，通过 `morphopt_assets/…` 相对路径引用归档文件 |
| `scripts/morphopt_assets/` | 文件任务使用的 Python 脚本、INP 网格、STL 曲面和 STEP 模型 |
| `scripts/native_task.txt` | 纯 C++ 任务的标签，任务定义由可执行文件提供 |
| `scripts/morphopt/morphopt` | 本次运行的完整可执行文件，使用 `resume` 恢复 |
| `Open MorphOpt.cmd`、`Open MorphOpt.desktop` | 结果查看器启动入口，需要已安装的 `morphopt-ui` |
| `log/femodel&results/femodel_N.tfea` | 第 N 次求解的模型 |
| `log/femodel&results/result_load_case_{1,2}_iter_N.tres`、`load_cases.json` | 两个独立静力结果和工况顺序 |
| `log/femodel&results/design_gradient_N.npz` | 当前物理目标对各设计组件的总导数 |
| `log/views/iteration_00000N.vtm`、同名目录 | 求解时的曲面和控制网、材料密度 VTI、位移场 VTP 及实例工况索引 |
| `log/geometry/actuator/Surface-{0,1}_iter-N.cpgeo` | 弯曲算例第 N 次更新后的 CPGEO 模型，N 为 0 时保存初始设计 |
| `log/geometry/<部件名>/Surface-<序号>_iter-N.npz` | BSP 曲面的控制网和节点向量 |
| `log/geometryupdater/actuator/step_length_N.npz` | 每个控制点的步长上限，由任务中的固定上限生成 |
| `log/materials/<材料名>/simp_material_iter_N.npz` | 接受更新后的材料控制场和网格参数 |
| `log/materialupdater/<材料名>/step_length_N.npz` | 材料步长上限 |
| `log/*updater/<名称>/objectives/<目标名>/surrogate_N.npz` | 选用二次近似时的 SR1 观测及差分对 |
| `log/geometryupdater/actuator/update_strategy/adaptive_weights_N.json` | 松弛度、梯度尺度和罚项校准系数 |
| `log/materials/` | 材料目录 |
| `log/torchfea.log`、`log/morphopt.log`、`log/history_record.csv` | 求解日志、优化日志和已提交历史 |

历史列为 `iteration,objective,metrics,time,num_elements,num_nodes,optimizers`，嵌套值按 JSON 保存。第 N 步目标对应第 N 步 VTM 中的设计。第 N 步结束时保存的曲面和材料场是下一次求解的起点，下一轮可能触发控制网重建。

外层迭代在同一进程中持续进行。任何一步报错都会结束本次运行。恢复时仍需兼容的 LibTorch 等运行库。只有含 Python 变量的任务需要 Python 环境。脚本导入的其他模块不会自动复制，运行环境仍需提供这些依赖。

### 续算与回退

`.morph` 任务的 `resume` 和 `resume --keep-original` 都读取结果目录内的任务及文件副本。可以整体移动结果目录，保留内部目录结构后从新路径续算，无需原始任务、脚本和模型文件。

设历史最后一个已提交步号为 K。`resume` 默认从 K+1 继续。`--start-step N` 指定本次要计算的第一步，范围为 1 到 K+1。第 1 步使用任务初始设计，其他步从第 N−1 步的设计和更新器状态开始。`--iterations` 是本次执行的步数。

**默认在原目录重算。** 若 N ≤ K，程序会在重算前截断历史，删除第 N 步及以后的模型、梯度、场数据和设计存档。即使新计算失败也不会自动恢复这些文件。`morphopt.log` 和 `torchfea.log` 继续追加，方便追溯每次启动。指定 `--keep-original` 会在同级新建目录，复制前 N−1 步的历史和存档，原目录保持不变。

## 日志与数值对照

`morphopt.log` 从 `Starting optimization step 0...` 开始，按建模、有限元求解、灵敏度分析、曲面更新、历史摘要的顺序输出。每次子求解每 10 步打印一次未做 asinh 调节的加权分项表，文件里保留 DEBUG 级别的表格和距离候选对数。`torchfea.log` 由 TorchFEA 写入。

对照 Python 时要使用相同的依赖、控制网、网格尺寸随机序列、设备和线程设置。分别比较每轮输入的节点、连接关系、端盖节点集，再比较工况转角和子求解记录。时间戳和实测耗时随运行环境变化。浮点累加顺序带来的控制点差异可能在下一轮重新划分网格时放大，可用同一份上一轮控制网和策略状态，单独对照下一轮。

## 验证范围

`check_bending`、`check_bending_cpp`、`task_components`、`invalid_tasks` 检查任务和组件引用。`objective_gradient` 在同一份小型 CPU 模型上对照内置表达式、C++ 回调和 Python 混合目标的各组梯度，用中心差分核对耦合高度、材料、参考点和载荷雅可比的灵敏度，并检查目标直接依赖设计变量时的梯度累加。`shape_gradient` 校验 CPGEO 映射、转置累加，并用中心差分检查一阶形状目标、曲率、间距和圆柱约束的方向导数。`bending_native` 在禁用解释器的环境中完成原生优化，再从外部回读结果。`bending_resume` 在粗网格上连续运行三轮，检查常驻 Python 进程复用。首轮和手动续算时分别注入异常，检查程序直接退出并保留最后一次提交，再手动续算一轮，回读模型、工况结果、控制网和 VTK 位移场核对历史。

`bending_cpp_resume` 执行一次纯 C++ 弯曲优化，再从归档程序调整工作线程并续算，核对设备设置、历史记录和控制网。BSP 续算测试覆盖无效参数、保留原目录和原地回退，并回读视图校验重算使用的控制网。

单元测试按 `tests/unit/<内核相对目录>` 划分。集成测试位于 `tests/morphopt`，覆盖原生目标、常驻 Python、BSP 与材料续算，以及可选的五个 RAL 实际任务。原尺寸回归核验每个工况的收敛状态、参考点响应、设计梯度、控制点对称关系或 SIMP 密度场，以及多块数据集和位移场。控制网测试比较变换关系，避免将随机体网格导致的微小数值差异误判为错误。
