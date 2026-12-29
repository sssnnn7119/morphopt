# MorphOpt

[English](README.md) · **简体中文**

**面向软体机器人的可微形状与拓扑优化框架** · C++20 · Windows x64 · Linux x64 · macOS arm64

MorphOpt 使用 [TorchFEA](https://github.com/sssnnn7119/torchfea) 求解非线性静力工况，并通过伴随法计算设计灵敏度。以[气动弯曲驱动器](example/03_bending_actuator.morph)为例，MorphOpt 调整外壁和内腔的曲面控制点，增大正压与负压两种工况下的末端转角差。

[快速上手](#快速上手) · [Python 启动器](#python-启动器) · [从源码构建](#从源码构建) · [弯曲驱动器优化](#弯曲驱动器优化) · [示例](#示例) · [续算与回退](#续算与回退) · [文档](#文档) · [论文引用](#论文引用)

## 主要功能

| 任务 | 功能 | 示例与接口 |
| --- | --- | --- |
| 优化边界形状 | [CPGEO](https://github.com/sssnnn7119/cpgeo) 曲面与周期 B 样条曲面，对称、曲率、间距和包络约束 | [形状更新器](src/kernel/shapeopt/update_boundary_part.cpp) |
| 优化材料分布 | 基于 B 样条密度场的 SIMP 拓扑优化、材料插值和体积分数约束 | [SIMP](src/kernel/simp/) |
| 比较多个工况 | 独立工况与顺序加载、随动压力、接触与自接触、CPU 和 CUDA 多线程求解 | [求解器](src/include/optcore/solver.h) |
| 优化机器人工作空间 | 利用载荷雅可比矩阵及其设计导数，优化平面、空间、旋转和位姿工作空间 | [工作空间目标](src/kernel/optcore/objectivevars/workspace.cpp) |
| 自定义目标函数 | 将内置响应与 Python 变量组合，或直接用 C++ 编写可微目标函数 | [Python 变量](example/03_bending_actuator_python.morph) · [C++ 算例](example/03_bending_actuator.cpp) |

## 快速上手

### 独立桌面版

在 [Releases 页面](https://github.com/sssnnn7119/MorphOpt/releases) 的 **Assets** 中可分别下载对应平台的 wheel 和独立桌面压缩包。开发版可打开一次成功的 [GitHub Actions 构建](https://github.com/sssnnn7119/MorphOpt/actions/workflows/release.yml)，在 **Artifacts** 中下载对应平台的 `distribution-<平台>`。平台可选 `linux-x86_64`、`windows-x86_64` 或 `macos-arm64`。每个 ZIP 包内含该平台通过测试的 Python wheel 和独立桌面压缩包 `MorphOpt-UI-*`。

编辑任务和查看结果可直接使用独立桌面版。解压 ZIP 中的桌面压缩包（Windows 为 `.zip`，Linux 和 macOS 为 `.tar.gz`），保留完整目录。运行 `MorphOpt/bin/morphopt-ui`（Windows 上为 `morphopt-ui.exe`），打开 `.morph` 文件或单次优化的结果目录。桌面版随附 CPGEO、Gmsh、FFmpeg 及其运行库。Python 安装包中也包含相同的便携桌面版。迁移时完整复制 `morphopt/bin/` 和 `morphopt/licenses/`，可以省略 `morphopt` 优化程序。目标机器需要兼容的操作系统、处理器架构、图形环境和驱动。

可以编辑和保存带外部资产的任务，预览 CAD 和 INP 部件，查看已保存的位移和应力，导出几何、数据表和动画。编辑 Python 目标函数时不会执行脚本。没有解释器时可检查回调名称和插入模板。将 `MORPHOPT_PYTHON` 设为解释器路径后可进行完整语法检查。

在触屏上，单指拖动可旋转模型，双指拖动可平移，捏合或张开可围绕两指中点缩放，双指扭转可转动画面。双击可让模型适应窗口。动画导出预览支持相同的手势。在主视图中长按可打开菜单。编辑任务时，轻点表面可选中，轻点空白处可取消选择。在漫游窗口中，单指拖动可转向，双击可复位视角。

导出迭代历史时，MP4（H.264）使用实色背景，GIF 可选透明背景。GIF 每帧的整幅画面共用 256 个色位，启用透明背景时其中一个色位用于透明。可以单独设置色条字体和字号，分别显示或隐藏色条和坐标系。

优化、续算和重新求解有限元需要已配置好运行环境的内核。桌面程序在同目录或 `MORPHOPT_EXECUTABLE` 指定的位置找到 `morphopt` 后会启用计算功能。标准 Python 安装包同时提供计算内核、桌面界面和终端界面。

### Python 启动器

安装 MorphOpt 后可使用三个独立的 C++ 程序。终端程序 `morphopt-tui` 支持 SSH 会话。桌面程序 `morphopt-ui` 使用 Qt 6 和 VTK，优化内核 `morphopt` 负责检查、计算和续算。桌面程序通过子进程调用内核。Python 启动器负责定位程序和动态库，可以在终端或 Jupyter 中直接打开窗口。

请使用 Python 3.12 及以上版本和 PyTorch 2.9.1。pip 自动安装 `torchfea`、`cpgeo` 和 `gmsh`。优化器和桌面程序默认使用随附的 Gmsh 4.15.2 动态库。三个平台都支持 CPU，Windows 和 Linux 使用 CUDA 时需要相应的 PyTorch 和驱动。默认安装包含原生桌面程序，可用于编辑任务、查看结果和导出数据。

从软件源安装已发布的版本时，运行 `python -m pip install morphopt`。要使用当前仓库中的开发版，请先按[源码构建说明](#从源码构建)准备原生依赖，再在仓库根目录运行以下命令。

```sh
python -m pip install -e .
morphopt-ui example/03_bending_actuator.morph
```

### 终端界面

在本地终端或 SSH 会话中运行 `morphopt-tui`，用方向键选择任务文件或结果目录。也可直接指定路径。

```sh
morphopt-tui --new
morphopt-tui --edit example/03_bending_actuator.morph
morphopt-tui --attach /path/to/run
```

按 `N` 直接新建空白任务，按 `D` 编辑已打开的任务。按 `W` 可单独打开快速开始向导。编辑器按模块组织几何、载荷、工况、材料、目标、求解器和更新器。按 `S` 保存修改，按 `A` 另存为新文件，按 `Q` 返回监视页。在编辑器中按 `M` 直接进入总览，新任务会先提示保存。监视页中按 `1` 查看任务，按 `2` 查看总览，按 `R` 设置计算参数并启动。保存和另存为均将外部资产复制到 `.morph` 文件旁的 `morphopt_assets/`，并以相对路径引用。选定迭代步后按 `X` 打开有限元复算与结果导出工具。

按 `C` 检查任务，按 `R` 核对输出目录、主设备和各求解线程的设备。按回车后默认持续计算，输入正整数可限定新增步数。优化进程随当前终端会话结束。按 `S` 立即中断当前迭代。状态变为“已停止”后，按 `D` 返回优化定义，按 `Q` 退出。按 `R` 从最近一次完整保存的迭代续算。若首步尚未保存，按 `R` 重新开始。`--attach` 以只读方式跟踪结果，续算时直接传入结果目录。

[终端预览](docs/guide/terminal.png) · [快捷键与独立构建](docs/reference/cli.md#终端界面) · [终端源码](src/tui/)

### 桌面界面

使用 `morphopt-ui` 打开桌面编辑器、任务文件或优化结果。

```sh
morphopt-ui
morphopt-ui example/03_bending_actuator_python.morph
morphopt-ui --result /path/to/run
```

以下三行分别打开空白编辑器、指定的任务文件和优化结果目录。根据需要选用其中一行。

```python
import morphopt

morphopt.open_ui()
morphopt.open_ui(task="example/03_bending_actuator.morph")
viewer = morphopt.open_ui(result_dir="/path/to/run")
```

传入包含 `log/` 和 `scripts/` 的单次运行目录。结果页自动选中最新完成的迭代步。每次调用立即返回 `subprocess.Popen` 对象，需要等待窗口关闭时调用 `viewer.wait()`。

桌面程序直接读取存档中的 `.tfea` 模型和 `.tres` 工况结果。修改载荷并重新求解时会调用内核，原有存档保持不变。

内核可通过 `morphopt step SURFACE.cpgeo OUTPUT.step` 将曲面导出为 STEP 实体。独立桌面端可使用 `morphopt-ui --worker step SURFACE.cpgeo OUTPUT.step`。两条命令都支持 CPGEO 原生模型（`.cpgeo`）和 BSP 存档（`.npz`），无需打开窗口。

在模型树中编辑几何、材料、载荷、求解分组和更新策略。代码页实时显示当前任务的 JSON。目标函数可以组合参考点响应和 Python 变量。为每个 Python 变量选择内嵌脚本或外部 `.py` 文件，再填写函数名、使用的工况和所需的载荷雅可比列。可参考[弯曲算例](example/03_bending_actuator_python.morph)。请只运行可信脚本。

启动前选择主设备和求解器的工作设备。优化监视界面从结果目录读取历史曲线、网格和物理场。续算时可以更换设备、指定已完成的迭代步，并选择是否保留原结果另开分支。有限元界面可以单独编辑和求解已保存模型的副本。

### Python 和命令行示例

```sh
morphopt check example/03_bending_actuator.morph
morphopt run example/03_bending_actuator.morph --device cpu --iterations 1
```

下文的 `check`、`run` 和 `resume` 命令都可以把 `./build/morphopt` 换成 `morphopt` 或 `python -m morphopt`。在 Python 中续算时，将返回的结果目录直接传给 `resume` 即可。

```python
import morphopt

task = "example/03_bending_actuator.morph"
morphopt.check(task)
run_dir = morphopt.run(task, device="cpu", iterations=1, output="outputs")
branch = morphopt.resume(
    run_dir, device="cpu", solver_devices=["cpu", "cpu"],
    start_step=2, iterations=1, keep_original=True,
)
```

`check` 返回 `None`。`run` 和 `resume` 等待程序结束后返回 `pathlib.Path`。省略 `iterations` 时持续运行，直到手动停止或发生错误。程序以非零状态码退出时，Python 会抛出 `subprocess.CalledProcessError`。

### 在 CPU 上完成一步优化

[构建 MorphOpt](#从源码构建) 后，在仓库根目录执行以下命令。`morphopt` 可执行文件读取以 `.morph` 为扩展名的 JSON 任务文件。这个算例无需 Python 解释器。

```sh
./build/morphopt check example/03_bending_actuator.morph
./build/morphopt run example/03_bending_actuator.morph --device cpu --iterations 1
```

`check` 校验任务并打印工况分组。`run` 在 `Result:` 后输出带时间戳的结果目录。在 MorphOpt 界面打开结果目录，可以查看求解时的几何和两个工况的位移场，按需导出图片。内核在 `log/views/` 中保存数值数据，不自动生成预览图。也可以用 ParaView 打开 `iteration_000001.vtm`。`log/history_record.csv` 的第一条数据记录求解时的目标值。

### 选择设备和优化步数

`.morph` 文件定义模型、工况分组、目标和更新策略。每次新建任务或续算时指定设备。以下命令在第一张卡上更新形状，并为两张卡各分配一个 TorchFEA 求解线程。

```sh
./build/morphopt run example/03_bending_actuator.morph \
    --device cuda:0 --solver-devices cuda:0,cuda:1 --iterations 5
```

| 参数 | 作用 |
| --- | --- |
| `--device` | `run` 和 `resume` 必填。指定形状和材料更新使用的主设备。 |
| `--solver-devices` | 按顺序为每个求解线程指定设备，用逗号分隔。`cpu,cpu` 表示两个 CPU 求解线程。省略时在主设备上使用一个线程。 |
| `--iterations N` | 本次执行 N 步外层优化。省略时持续运行，直到手动停止或发生错误。 |
| `--output DIR` | 指定新任务的结果父目录。默认使用任务中的 `result_folder`，相对路径从启动目录解析。 |

## 弯曲驱动器优化

### 1. 定义两个工况和一个目标

[弯曲算例](example/03_bending_actuator.morph)固定驱动器底端，将末端耦合到参考点 `RP_1`。两个工况从相同的未加载几何出发，分别向内腔施加 +0.06 和 −0.06 的压力。`objective_function` 从两个平衡状态中读取末端绕 Y 轴的转角，单位为弧度。

```json
{
  "variables": {
    "positive_ry": {
      "type": "displacement",
      "step": "load_case_1",
      "reference_point": "RP_1",
      "component": "ry"
    },
    "negative_ry": {
      "type": "displacement",
      "step": "load_case_2",
      "reference_point": "RP_1",
      "component": "ry"
    }
  },
  "expression": "-positive_ry + negative_ry"
}
```

MorphOpt 最小化这个表达式。目标值越小，带符号的转角差 `positive_ry - negative_ry` 越大，因此日志中的目标值可以为负。

### 2. 计算梯度并更新形状

两个工况都收敛后，MorphOpt 计算物理目标对设计变量的总导数。第一步的 `log/femodel&results/design_gradient_1.npz` 包含三个数组。

| 数组 | 形状 | 求导对象 |
| --- | --- | --- |
| `geometry/actuator` | `[控制点总数, 3]` | 两个曲面上各控制点的 X、Y、Z 坐标 |
| `feamodel/RP_1` | `[3]` | 末端参考点的初始位置 |
| `materials/material_1` | `[2]` | Neo-Hookean 材料参数 `mu` 和 `kappa` |

本例只更新控制点。形状更新器利用物理目标梯度构造局部子问题，在对称和步长限制下使用 L-BFGS 求解，并对曲率过大、间距不足和超出圆柱包络的部分施加惩罚。`log/geometry/actuator/` 中的 `Surface-0_iter-1.cpgeo` 和 `Surface-1_iter-1.cpgeo` 保存更新后的控制点，作为第 2 步的起始设计。

## 示例

每个[算例](example/)都提供原生任务、使用 Python 目标函数的任务和独立的 C++ 定义。用 UI 或命令行运行 `.morph` 文件。要修改 Python 目标函数，编辑对应的 `*_objective.py`，由内核在灵敏度分析时调用 `objective(states)`。

| 算例 | 优化目标 | 原生任务 | Python 目标函数 | C++ 源码 | 构建目标 |
| --- | --- | --- | --- | --- | --- |
| 01 伸长驱动器 | 最大化两工况的末端 Z 向位移差 | [`.morph`](example/01_extension_actuator.morph) | [`.morph`](example/01_extension_actuator_python.morph) · [`extension_objective.py`](example/extension_objective.py) | [`.cpp`](example/01_extension_actuator.cpp) | `extension_cpp` |
| 02 扭转驱动器 | 最大化两工况的末端绕 Z 轴转角差 | [`.morph`](example/02_twist_actuator.morph) | [`.morph`](example/02_twist_actuator_python.morph) · [`twist_objective.py`](example/twist_objective.py) | [`.cpp`](example/02_twist_actuator.cpp) | `twist_cpp` |
| 03 弯曲驱动器 | 最大化两工况的末端绕 Y 轴转角差 | [`.morph`](example/03_bending_actuator.morph) | [`.morph`](example/03_bending_actuator_python.morph) · [`bending_objective.py`](example/bending_objective.py) | [`.cpp`](example/03_bending_actuator.cpp) | `bending_cpp` |
| 04 三输入工作空间 | 通过 24 个压力工况最大化末端位姿工作空间 | [`.morph`](example/04_workspace3T.morph) | [`.morph`](example/04_workspace3T_python.morph) · [`workspace_objective.py`](example/workspace_objective.py) | [`.cpp`](example/04_workspace3T.cpp) | `workspace3T_cpp` |
| 05 柔性夹爪 | 在体积分数为 40% 时最小化夹爪末端 Y 向位移 | [`.morph`](example/05_gripper.morph) | [`.morph`](example/05_gripper_python.morph) · [`gripper_objective.py`](example/gripper_objective.py) | [`.cpp`](example/05_gripper.cpp) | `gripper_cpp` |

Python 版工作空间目标使用 24 个工况和三路压力的雅可比列。若调整压力范围或积分阶数，请同步修改任务中的采样工况和脚本的积分权重。形状优化每次运行时，体网格单元尺寸有小幅随机扰动。精确比较梯度时请使用同一份平衡状态存档。

### 运行 C++ 算例

用 `examples` 一次构建全部五个程序，也可以单独构建表中的任一目标，例如 `bending_cpp`。

每个 [C++ 算例](example/03_bending_actuator.cpp) 都用 `ThisController` 派生类定义任务。嵌套类分别声明模型、工况、求解器、目标和设计更新。`objective_function` 定义物理目标，局部更新器的 `define_objective` 注册子优化目标和约束。类的注册顺序及生命周期见[内核扩展接口](docs/reference/core.md)。

```sh
cmake --build build --target examples -j 4
./build/bending_cpp check
./build/bending_cpp run --device cpu --iterations 1
```

直接无参数启动时，前四个程序使用两张 GPU，夹爪程序使用一张 GPU。以下是 `bending_cpp` 的默认启动方式。

```cpp
ThisController controller;
controller.m_solver->set_devices({"cuda:0", "cuda:1"});
controller.optimize("cuda:0", 100);
```

第二个参数将本次外层优化限制为 100 步。省略它即可持续优化。修改算例后重新编译 `bending_cpp`。自行编写 `main()` 时，可以直接链接 CMake 目标 `morphopt_kernel`。

### 用 Python 定义目标函数

启动器默认使用当前解释器执行回调。独立可执行文件在 Linux 和 macOS 上查找 `python3`，在 Windows 上查找 `python.exe`。可通过 `MORPHOPT_PYTHON` 显式指定解释器。

目标函数子进程从所选解释器的环境中导入 `torchfea`、`torch`、NumPy 和脚本用到的其他模块。通过 pip 安装 MorphOpt 时会自动安装标准依赖。编辑器也选用同一个解释器，即可让代码补全和实际运行使用相同的包。

```sh
export MORPHOPT_PYTHON="$(python -c 'import sys; print(sys.executable)')"
./build/morphopt check example/03_bending_actuator_python.morph
./build/morphopt run example/03_bending_actuator_python.morph --device cpu --iterations 1
```

在[弯曲任务](example/03_bending_actuator_python.morph)的 `params.objective_function` 中声明一个 Python 变量。`expression` 直接使用 [bending_objective.py](example/bending_objective.py) 返回的标量，函数内计算负压工况的末端转角减去正压工况的末端转角。

```json
{
  "variables": {
    "objective": {
      "type": "python",
      "function": "objective",
      "steps": ["load_case_1", "load_case_2"],
      "loads": [],
      "file": "bending_objective.py"
    }
  },
  "expression": "objective"
}
```

每个 Python 变量必须在 `file` 和内嵌源码 `source` 中二选一。MorphOpt 相对于 `.morph` 所在目录解析路径，按 UTF-8 读取脚本。`function` 指定顶层函数名，可使用 `fn(states)` 或 `fn(states, design)`。回调应返回保留计算图的标量张量。各次迭代复用同一个独立 Python 进程。

用 `steps` 指定函数接收的工况。只读取位移或转角时，`loads` 留空即可。要计算位移对集中力 Y 分量的导数，可设置 `"loads": [["force_1", 1]]`，在函数中读取 `states["load_case_1"].jacobian["force_1"][:, 1]`。同一工况下多个变量请求同一列时只计算一次。每个函数仅能看到自己声明的载荷。矩阵保留任务中从零开始的列号，未勾选的列用零占位。脚本用到的列都应勾选。

MorphOpt 将脚本复制到结果目录的 `scripts/morphopt_assets/`。如果使用内嵌的 `source`，MorphOpt 会将源码写成该目录下的 `.py` 文件。两种写法在归档任务中都使用 `file` 引用脚本。脚本导入的其他模块不会自动归档，仍需在 Python 环境中提供。

`check` 校验语法和函数名，跳过回调执行。**请只运行或续算可信任务。** Python 代码拥有当前用户的权限。

## 续算与回退

将 `run_dir` 替换为 `run` 输出的结果目录。默认从 `log/history_record.csv` 最后一条已提交记录的下一步继续。续算时可以更换主设备和求解线程的设备。每次启动的步号和设备分配都记录在 `log/morphopt.log` 中。

```sh
run_dir=outputs/03_bending_actuator/03_bending_actuator_TYYYYMMDD_HHMMSS
./build/morphopt resume "$run_dir" --device cpu --solver-devices cpu,cpu --iterations 1
```

> **回退重算默认会删除旧结果。** 指定 `--start-step N` 后，程序在原目录清除第 N 步及其后的旧结果，再开始计算。即使重算失败，已删除的结果也不会自动恢复。添加 `--keep-original` 可将前 N−1 步复制到同级新目录，保留原目录全部内容。

起始步号从 1 开始，最大为最后已提交步号加 1。以下命令从第 1 步保存的设计出发，在新目录重算第 2 步。

```sh
./build/morphopt resume "$run_dir" --device cpu --start-step 2 --iterations 1 --keep-original
```

**结果目录可以整体移动。** 对于 `.morph` 任务，`scripts/MAIN_SCRIPT_FOR_RESTART.morph` 通过相对路径引用 `scripts/morphopt_assets/` 下的 Python 脚本、INP 网格（`mesh_file`）、STL 曲面（`path_stl`）和 STEP 模型。CAD 操作 `StepImport` 支持内嵌 `data` 或指定 `file`，归档后统一使用 `file`。MorphOpt 自动区分同名文件，保留原始任务和输入文件不变。`resume` 和 `resume --keep-original` 都使用归档副本。

如果原任务的 `result_folder` 是绝对路径，归档副本会将其改为 `outputs/<任务名>`。首次运行仍使用你指定的结果目录。

纯 C++ 任务使用相同的任务定义，通过 `./build/bending_cpp resume "$run_dir" --device cpu --iterations 1` 续算。两种任务都会将本次可执行文件归档到 `scripts/morphopt/morphopt`。续算时仍需保留运行所需的动态库。

## 从源码构建

### 构建原生命令行程序

准备 Git、CMake 3.24 及以上版本、C 编译器和支持 `std::format` 的 C++20 编译器。下面的 POSIX shell 命令使用当前 Python 环境中的 PyTorch 2.9.1。Windows 请在 x64 MSVC 开发环境中使用 Ninja，Apple Silicon 请构建 arm64 版本。

```sh
git clone --branch develop https://github.com/sssnnn7119/MorphOpt.git
cd MorphOpt
python -m pip install torch==2.9.1 torchfea==2.0.5 cpgeo==2.1.8 gmsh==4.15.2
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DMORPHOPT_BUILD_UI=OFF \
    -DPython3_EXECUTABLE="$(python -c 'import sys; print(sys.executable)')"
cmake --build build --config Release --target morphopt -j 4
```

[CMake](cmake/Dependencies.cmake) 从所选 Python 环境查找 TorchFEA、CPGEO 和 Gmsh 的 SDK。MorphOpt 包含 `<torchfea.hpp>` 和 `<cpgeo.hpp>`，通过 `TorchFEA::cpp` 和 `CPGEO::cpp` 链接各自的动态库。两个库的源码和私有头文件都无需下载。原生任务运行时无需 Python、VTK 或显示服务。

### 使用独立的 C++ SDK

将 `TORCHFEA_PREFIX` 和 `CPGEO_PREFIX` 设为各自的 CMake 安装前缀，`LIBTORCH_ROOT` 设为与 TorchFEA 构建时版本和 ABI 匹配的 LibTorch SDK。将 `GMSH_ROOT` 设为包含 `include/gmshc.h` 和动态库的 Gmsh 4.15.2 SDK 前缀。MorphOpt 和 TorchFEA 共享 ATen 张量及其自动微分图。以下命令可替换上面的配置步骤。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DMORPHOPT_BUILD_UI=OFF \
    -DCMAKE_PREFIX_PATH="$TORCHFEA_PREFIX;$CPGEO_PREFIX" \
    -DLIBTORCH_ROOT="$LIBTORCH_ROOT" -DGMSH_ROOT="$GMSH_ROOT"
```

安装命令行程序时，先将 `INSTALL_PREFIX` 设为目标目录。CMake 安装时会移除构建目录的 RPATH。

```sh
cmake --install build --config Release --component morphopt --prefix "$INSTALL_PREFIX"
```

直接运行已安装或已归档的程序时，将 TorchFEA、CPGEO、Gmsh、LibTorch 等动态库所在目录加入系统搜索路径。Windows 使用 `PATH`，Linux 使用 `LD_LIBRARY_PATH`，macOS 使用 `DYLD_LIBRARY_PATH`。使用 CUDA 需准备对应的 PyTorch 或 LibTorch 和兼容的驱动。CPGEO 在启动时就需要 Gmsh。如需为 TorchFEA 指定库文件，可将 `TORCHFEA_GMSH_LIBRARY` 和 `PYPARDISO_MKL_RT` 设为相应文件的完整路径。未找到 MKL PARDISO 时，TorchFEA 可使用 Eigen SparseLU。

### 构建原生桌面程序

需要 Ninja 和平台图形开发库。Linux 需要 Wayland、X11、XCB、XKB、ICU、字体和 OpenGL 开发包，完整列表见[发布工作流](.github/workflows/release.yml)。首次静态配置会下载并校验 Qt Base、Qt SVG 和 VTK 源码，再进行编译。建议为中间文件预留约 10 GB 空间。

要生成独立桌面压缩包，在已安装 CPGEO、Gmsh 和 NumPy 的 Python 环境中运行以下命令。

```sh
python -m pip install imageio-ffmpeg==0.6.0
python scripts/ci/desktop.py
```

脚本自动识别当前平台，在 `build/desktop-only` 中编译并测试桌面程序，验证移动后的程序可以独立运行，再将压缩包写入 `build/standalone-dist/`。默认复用 `build/desktop-sdk/install` 下的静态 Qt 和 VTK。仅当 SDK 位于其他目录时，才需要设置 `MORPHOPT_UI_SDK`。分发时保留压缩包内的目录结构。

构建时会从 [imageio-ffmpeg 安装包](https://pypi.org/project/imageio-ffmpeg/0.6.0/) 中复制 FFmpeg 可执行文件到 `bin/`。也可用 `-DMORPHOPT_FFMPEG_EXECUTABLE=/path/to/ffmpeg` 指定提供 libx264、palettegen 和 paletteuse 的独立 FFmpeg，或把该程序放入桌面 SDK 的 `bin/` 目录。运行时桌面程序直接调用 FFmpeg，无需 Python。

只构建桌面版时，指定 CPGEO 2.1.8 SDK 的安装前缀和 Gmsh 4.15.2 SDK 的安装前缀。安装时会将两个库放入桌面程序目录。该配置跳过优化内核、TorchFEA 和 LibTorch。

```sh
cmake -G Ninja -S . -B build-ui -DCMAKE_BUILD_TYPE=Release \
    -DMORPHOPT_BUILD_KERNEL=OFF -DMORPHOPT_STATIC_UI=ON \
    -DCMAKE_PREFIX_PATH=/path/to/cpgeo -DGMSH_ROOT=/path/to/gmsh
cmake --build build-ui --target morphopt-ui -j 4
cmake --install build-ui --prefix ./MorphOpt
./MorphOpt/bin/morphopt-ui
```

Gmsh 运行库在其他目录时，可在配置阶段用 `MORPHOPT_GMSH_LIBRARY` 指定库文件的完整路径。要同时构建两个程序，请准备上述内核依赖并使用另一个构建目录。

```sh
cmake -G Ninja -S . -B build-desktop -DCMAKE_BUILD_TYPE=Release \
    -DMORPHOPT_BUILD_UI=ON -DMORPHOPT_STATIC_UI=ON \
    -DPython3_EXECUTABLE="$(python -c 'import sys; print(sys.executable)')"
cmake --build build-desktop --target morphopt_package -j 4
./build-desktop/morphopt-ui example/03_bending_actuator.morph
```

[桌面源码](src/gui/)和[构建脚本](cmake/BuildDesktopSDK.cmake)随源码包提供。重复构建时可用 `-DMORPHOPT_UI_SDK=/path/to/prefix` 指向已安装的静态 SDK。要用本地修改的 Qt 重新链接，在新的构建目录使用同一命令并指定该 SDK。也可以使用 `-DMORPHOPT_STATIC_UI=OFF`，通过 `CMAKE_PREFIX_PATH` 指定现有的 Qt 6 和启用了 Qt 支持的 VTK。直接启动两个程序时需要配置内核的运行时依赖。

### 从源码安装 Python 包

在仓库根目录运行以下命令，第一条用于可编辑安装，第二条用于构建 wheel。

```sh
python -m pip install -e .
python -m pip wheel --no-deps --wheel-dir dist .
```

打包默认使用静态桌面 SDK。可设置环境变量 `MORPHOPT_UI_SDK` 复用上一步的 `build-desktop/desktop-sdk/install`，用 `MORPHOPT_BUILD_DIRECTORY` 指定 CMake 构建目录。运行时可用 `MORPHOPT_EXECUTABLE` 和 `MORPHOPT_UI_EXECUTABLE` 分别指定内核和桌面程序。

如需使用尚未发布的本地版本，先在同一环境里安装构建工具、匹配的 PyTorch 和两个依赖包。下面假设三个仓库在同一父目录，依赖版本与 [pyproject.toml](pyproject.toml) 一致。关闭构建隔离可以直接使用刚安装的 SDK。

```sh
python -m pip install "setuptools>=70.1" "cmake>=3.24" ninja wheel torch==2.9.1
python -m pip install --no-build-isolation -e ../cpgeo -e ../torchfea
python -m pip install --no-build-isolation -e .
```

## 测试

[单元测试](tests/unit/)的目录结构与 [src/kernel/](src/kernel/) 一致。[集成测试](tests/morphopt/)覆盖任务校验、梯度、优化和续算。[原生界面测试](tests/gui/)覆盖编辑、渲染、结果浏览和进程控制。如需独立校验已保存的 VTK 文件，请用 `python -m pip install "pyvista>=0.47.1"` 安装测试依赖。

```sh
cmake --build build -j 4
ctest --test-dir build -L unit --output-on-failure
ctest --test-dir build -L morphopt -LE ral --output-on-failure
python -m unittest discover -s tests/python
cmake -S . -B build-desktop -DMORPHOPT_TEST_PYTHON="$(python -c 'import sys; print(sys.executable)')"
cmake --build build-desktop -j 4
ctest --test-dir build-desktop -L desktop --output-on-failure
```

测试 Python 回调和归档回读时，请使用已安装 MorphOpt 的解释器。完整算例测试默认读取 [example/](example/) 下的五份任务。如需测试另一组同名文件，可以在 CMake 配置时指定 `-DMORPHOPT_TASK_DIR=/path/to/optimization`。

```sh
cmake -S . -B build -DMORPHOPT_TEST_PYTHON="$(python -c 'import sys; print(sys.executable)')"
cmake --build build -j 4
ctest --test-dir build -L morphopt -j 4 --output-on-failure
```

`ral` 测试在 CPU 上按原始网格尺寸分别执行一步伸长、扭转、弯曲、三输入工作空间和夹爪优化。夹爪还会从归档续算第 2 步。结果保留在 `build/tests/morphopt/outputs/`。

## 文档

[文档首页](docs/README.md) · [使用指南](docs/guide/README.md) · [接口参考](docs/reference/README.md) · [开发文档](docs/design/README.md)

Developed by Zenan Song

## 论文引用

如果在研究中使用了 MorphOpt，请根据研究内容引用以下相关论文。

### TRO 2023

[Morphological Design for Pneumatic Soft Actuators and Robots With Desired Deformation Behavior](https://doi.org/10.1109/TRO.2023.3323825)<br>
Feifei Chen, Zenan Song, Shitong Chen, Guoying Gu, and Xiangyang Zhu. *IEEE Transactions on Robotics*, **39**(6), 4408–4428 (2023).

<details>
<summary>BibTeX</summary>

```bibtex
@ARTICLE{10296178,
  author  = {Chen, Feifei and Song, Zenan and Chen, Shitong and Gu, Guoying and Zhu, Xiangyang},
  title   = {Morphological Design for Pneumatic Soft Actuators and Robots With Desired Deformation Behavior},
  journal = {IEEE Transactions on Robotics},
  year    = {2023},
  volume  = {39},
  number  = {6},
  pages   = {4408--4428},
  doi     = {10.1109/TRO.2023.3323825}
}
```

</details>

### TRO 2026

[Continuum Jacobian-Based Computational Morphogenesis for Soft Robotic Workspace Optimization](https://doi.org/10.1109/TRO.2026.3716051)<br>
Zenan Song, Feifei Chen, Guoying Gu, and Xiangyang Zhu. *IEEE Transactions on Robotics*, **42**, 3048–3068 (2026).

<details>
<summary>BibTeX</summary>

```bibtex
@ARTICLE{11617347,
  author  = {Song, Zenan and Chen, Feifei and Gu, Guoying and Zhu, Xiangyang},
  title   = {Continuum Jacobian-Based Computational Morphogenesis for Soft Robotic Workspace Optimization},
  journal = {IEEE Transactions on Robotics},
  year    = {2026},
  volume  = {42},
  pages   = {3048--3068},
  doi     = {10.1109/TRO.2026.3716051}
}
```

</details>

### TMECH 2026

[Contact-Aware Soft Robot Design via Differentiable Simulation and Morphological Optimization](https://doi.org/10.1109/TMECH.2026.3692920)<br>
Zenan Song, Guozhen Zhou, and Feifei Chen. *IEEE/ASME Transactions on Mechatronics*, **31**(4), 4576–4584 (2026).

<details>
<summary>BibTeX</summary>

```bibtex
@ARTICLE{11536090,
  author  = {Song, Zenan and Zhou, Guozhen and Chen, Feifei},
  title   = {Contact-Aware Soft Robot Design via Differentiable Simulation and Morphological Optimization},
  journal = {IEEE/ASME Transactions on Mechatronics},
  year    = {2026},
  volume  = {31},
  number  = {4},
  pages   = {4576--4584},
  doi     = {10.1109/TMECH.2026.3692920}
}
```

</details>
