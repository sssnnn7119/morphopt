# MorphOpt

[English](README.md) · **简体中文**

**面向软体机器人的可微形状与拓扑优化框架** · C++20 · Linux · CPU / CUDA

MorphOpt 使用 [TorchFEA](https://github.com/sssnnn7119/torchfea) 求解非线性静力工况，并通过伴随法计算设计灵敏度。以[气动弯曲驱动器](example/03_bending_actuator.morph)为例，MorphOpt 调整外壁和内腔的曲面控制点，增大正压与负压两种工况下的末端转角差。

[快速上手](#快速上手) · [Python 启动器](#python-启动器) · [从源码构建](#从源码构建) · [弯曲驱动器优化](#弯曲驱动器优化) · [示例](#示例) · [续算与回退](#续算与回退) · [文档](#文档) · [论文引用](#论文引用)

## 主要功能

| 任务 | 功能 | 示例与接口 |
| --- | --- | --- |
| 优化边界形状 | [CPGEO](https://github.com/sssnnn7119/cpgeo) 曲面与周期 B 样条曲面，对称、曲率、间距和包络约束 | [形状更新器](src/kernel/shapeopt/update_boundary_part.cpp) |
| 优化材料分布 | 基于 B 样条密度场的 SIMP 拓扑优化、材料插值和体积分数约束 | [SIMP](src/kernel/simp/) |
| 比较多个工况 | 独立工况与顺序加载、随动压力、接触与自接触、CPU 和 CUDA 多线程求解 | [求解器](src/include/optcore/solver.h) |
| 优化机器人工作空间 | 利用载荷雅可比矩阵及其设计导数，优化平面、空间、旋转和位姿工作空间 | [工作空间目标](src/kernel/optcore/workspace.cpp) |
| 自定义目标函数 | 将内置响应与 Python 变量组合，或直接用 C++ 编写可微目标函数 | [Python 变量](example/03_bending_actuator_python.morph) · [C++ 算例](example/03_bending_actuator.cpp) |

## 快速上手

### Python 启动器

安装 MorphOpt 会同时提供桌面界面 `morphopt-ui`、命令行 `morphopt` 和 Python 启动器。三者共用同一个 C++ 可执行文件。请使用 Linux、Python 3.12 及以上版本和与可执行文件匹配的 PyTorch 2.9.1。系统还需提供兼容的 VTK、libzip 和可重入版 Qhull 动态库。

从软件源安装已发布的版本时，运行 `python -m pip install morphopt`。要使用当前仓库中的开发版，请先按[源码构建说明](#从源码构建)准备原生依赖，再在仓库根目录运行以下命令。

```sh
python -m pip install -e .
morphopt-ui example/03_bending_actuator.morph
```

### 桌面界面

```sh
morphopt-ui
morphopt-ui example/03_bending_actuator_python.morph
morphopt-ui --result /path/to/run
```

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

`check` 校验任务并打印工况分组。`run` 在 `Result:` 后输出带时间戳的结果目录。用 ParaView 打开其中的 `log/views/iteration_000001.vtm`，可以查看两个工况的位移场。将求解时的几何与 `log/params/1.jpg` 中**更新后**的形状对照，就能看到第一步优化改变了哪里。`log/history_record.csv` 的第一条数据记录求解时的目标值。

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

本例只更新控制点。形状更新器利用物理目标梯度构造局部子问题，在对称和步长限制下使用 L-BFGS 求解，并对曲率过大、间距不足和超出圆柱包络的部分施加惩罚。`log/geometry/actuator/` 中的 `Surface-0_iter-1.npz` 和 `Surface-1_iter-1.npz` 保存更新后的控制点，作为第 2 步的起始设计。

## 示例

三个示例使用相同的模型和转角差目标。每次运行都会独立划分体网格，单元尺寸存在小幅随机扰动。精确比较梯度时，请使用同一份平衡状态存档。

| 示例 | 目标定义 | 运行时需要 Python |
| --- | --- | --- |
| [原生任务](example/03_bending_actuator.morph) | 两个内置 `displacement` 变量 | 否 |
| [含 Python 变量的任务](example/03_bending_actuator_python.morph) | Python 计算 `positive_ry`，内置变量提供 `negative_ry` | 是 |
| [C++ 任务](example/03_bending_actuator.cpp) | C++ 回调读取两个 TorchFEA 工况的状态 | 否 |

### 运行 C++ 算例

```sh
cmake --build build --target bending_cpp -j 4
./build/bending_cpp check
./build/bending_cpp run --device cpu --iterations 1
```

算例在 `define_task()` 中定义模型。**不带参数直接运行 `./build/bending_cpp` 需要两张 GPU**。此时文件末尾的 `main()` 执行以下代码。

```cpp
auto controller = define_task();
controller.m_solver.set_devices({"cuda:0", "cuda:1"});
controller.optimize("cuda:0", 100);
```

第二个参数将本次外层优化限制为 100 步。省略它即可持续优化。修改算例后重新编译 `bending_cpp`。自行编写 `main()` 时，可以直接链接 CMake 目标 `morphopt_kernel`。

### 添加 Python 变量

在 Python 环境中安装 PyTorch、TorchFEA 和 NumPy。TorchFEA 的 `develop` 分支提供的 Python 包使用 Python 3.12 及以上版本、PyTorch 2.9.1 和 NumPy 2 及以上版本。Python 启动器默认用当前解释器执行回调，独立可执行文件默认从 `PATH` 查找 `python3`。两种方式都可以用 `MORPHOPT_PYTHON` 指定解释器。

```sh
export MORPHOPT_PYTHON="$(command -v python3)"
./build/morphopt check example/03_bending_actuator_python.morph
./build/morphopt run example/03_bending_actuator_python.morph --device cpu --iterations 1
```

修改 [positive_ry.py](example/positive_ry.py) 即可自定义正压工况的响应。[示例任务](example/03_bending_actuator_python.morph)在 `params.objective_function.variables` 中按以下方式定义 `positive_ry`，再用 `-positive_ry + negative_ry` 将它与内置转角变量组合。

```json
{
  "type": "python",
  "file": "positive_ry.py",
  "function": "positive_ry",
  "steps": ["load_case_1"],
  "loads": []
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

### 获取源码

以下命令将三个仓库的 `develop` 分支放在同一父目录下。如果本地已有源码，请从 MorphOpt 仓库根目录开始构建。

```sh
git clone --branch develop https://github.com/sssnnn7119/MorphOpt.git
git clone --branch develop https://github.com/sssnnn7119/torchfea.git
git clone --branch develop https://github.com/sssnnn7119/cpgeo.git
cd MorphOpt
```

### 构建原生依赖与可执行文件

在 Linux 下准备 CMake 3.20 及以上版本、支持 `std::format` 的 C++20 编译器，以及编译 TorchFEA 依赖所需的 C 编译器。安装 LibTorch、libzip、可重入版 Qhull 和 VTK 9.4 及以上版本的开发文件。TorchFEA 已包含 nlohmann/json。运行弯曲算例还需要 Gmsh 4.15 和支持离屏渲染的 OpenGL 环境。使用 CUDA 时需准备支持 CUDA 的 LibTorch 和相应的显卡驱动。

将 `LIBTORCH_ROOT` 设为本机 SDK 目录。TorchFEA 和 MorphOpt 应使用同一套 LibTorch，并确保 C++ ABI 一致。

```sh
export LIBTORCH_ROOT=/opt/libtorch

cmake -S ../cpgeo -B ../cpgeo/build -DCMAKE_BUILD_TYPE=Release
cmake --build ../cpgeo/build --target cpgeo -j 4

cmake -S ../torchfea -B ../torchfea/build/native -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$LIBTORCH_ROOT" -DTORCHFEA_BUILD_PYTHON=OFF
cmake --build ../torchfea/build/native -j 4 \
    --target torchfea_kernel torchfea_cad torchfea_sensitivity

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DLIBTORCH_ROOT="$LIBTORCH_ROOT"
cmake --build build --target morphopt -j 4
```

- **复用 PyTorch 自带的 LibTorch**　使用新的构建目录，保持 `LIBTORCH_ROOT` 未设置。配置 TorchFEA 时，将 `-DCMAKE_PREFIX_PATH="$LIBTORCH_ROOT"` 换成 `-DPython3_EXECUTABLE="$(command -v python3)"`。配置 MorphOpt 时，将 `-DLIBTORCH_ROOT="$LIBTORCH_ROOT"` 换成 `-DMORPHOPT_PREFIX="$(python3 -c 'import sys; print(sys.prefix)')"`。
- **自定义依赖路径**　按需设置 CMake 变量 `TORCHFEA_ROOT`、`TORCHFEA_BUILD`、`CPGEO_ROOT` 和 `CPGEO_LIBRARY`。请保留 TorchFEA 源码，MorphOpt 会从中编译拓扑模块。
- **运行时动态库**　可通过 `TORCHFEA_GMSH_LIBRARY` 和 `PYPARDISO_MKL_RT` 指定动态库的完整路径。未找到 MKL PARDISO 时，TorchFEA 可使用 Eigen SparseLU。

### 从源码安装 Python 启动器

按上文准备 CPGEO 头文件和库、TorchFEA 源码及针对 PyTorch 2.9.1 编译的 TorchFEA 静态库。运行 `python -m pip install -e .`，安装过程会调用 CMake 构建可执行文件。若要生成可分发的单个 wheel，可以在仓库根目录运行以下命令。

```sh
python -m pip wheel --no-deps --wheel-dir dist .
```

在兼容的 Linux 环境中用 `python -m pip install ./dist/morphopt-*.whl` 安装。如果本机已经安装了 PyTorch 2.9.1、CMake 和 setuptools 70.1 及以上版本，可以直接复用现有可执行文件及其动态库搜索路径。

```sh
MORPHOPT_EXECUTABLE="$PWD/build/morphopt" python -m pip install --no-build-isolation -e .
```

运行时也可以将 `MORPHOPT_EXECUTABLE` 设为原生可执行文件的绝对路径，指定启动器使用该文件。

## 测试

[单元测试](tests/unit/)的目录结构与 [src/kernel/](src/kernel/) 一致。[集成测试](tests/morphopt/)覆盖任务校验、梯度、优化和续算。

```sh
cmake --build build -j 4
ctest --test-dir build -L unit --output-on-failure
ctest --test-dir build -L morphopt -LE ral --output-on-failure
python -m pytest tests/python tests/ui
```

测试 Python 回调和归档回读时，请在上面的 Python 环境中额外安装 CPGEO 和 PyVista。如果本地有[五个论文算例](docs/cpp-migration.md#原始-ui-任务)，请将 `MORPHOPT_TASK_DIR` 设为这些外部 `.morph` 文件所在的目录。没有这些文件时，省略该选项即可。

```sh
cmake -S . -B build -DMORPHOPT_TEST_PYTHON="$(command -v python3)" \
    -DMORPHOPT_TASK_DIR=/path/to/optimization
cmake --build build -j 4
ctest --test-dir build -L morphopt -j 4 --output-on-failure
```

`ral` 测试在 CPU 上按原始网格尺寸分别执行一步伸长、扭转、弯曲、三输入工作空间和夹爪优化。夹爪还会从归档续算第 2 步。结果保留在 `build/tests/morphopt/outputs/`。

## 文档

[内核与任务定义](docs/cpp-migration.md) · [设计灵敏度](docs/cpp-migration.md#端到端设计灵敏度) · [结果目录](docs/cpp-migration.md#结果目录) · [编码规范](docs/coding-rules.md)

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
