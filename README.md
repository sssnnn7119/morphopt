# MorphOpt

用一个 `morphopt` 可执行文件读取 `.morph` 任务。两份弯曲驱动器示例使用相同的几何、材料、正负压工况、形状约束和目标表达式 `-positive_ry + negative_ry`。

| 任务 | 正压转角 | 负压转角 | Python 依赖 |
|---|---|---|---|
| [原生弯曲](example/03_bending_actuator.morph) | 内置 `displacement` | 内置 `displacement` | 无 |
| [自定义弯曲](example/03_bending_actuator_python.morph) | 内联 Python 函数 | 内置 `displacement` | 独立进程使用 PyTorch、TorchFEA 和 NumPy |

## 运行

```bash
./build/morphopt check example/03_bending_actuator.morph
./build/morphopt run example/03_bending_actuator.morph --device cuda:0 --iterations 5
```

含自定义变量的任务需要 Python 3.10 以上。首次计算灵敏度时启动常驻子进程，后续迭代复用，本次优化退出时回收。默认从 PATH 查找 `python3`，也可指定解释器路径。本机的 `mine` 环境可这样运行。

```bash
export MORPHOPT_PYTHON="$HOME/.conda/envs/mine/bin/python"
./build/morphopt check example/03_bending_actuator_python.morph
./build/morphopt run example/03_bending_actuator_python.morph --device cuda:0 --iterations 5
```

- `check` 检查任务和引用。遇到 Python 变量时还会检查语法和函数名，跳过用户代码执行。独立进程仍拥有当前用户的权限，只对可信任务和归档使用 `run` 和 `resume`。
- 默认设备为 `cuda:0`。`--device cpu` 可切换到 CPU。指定设备后求解器使用一个 TorchFEA 工作线程，更新器使用同一设备。
- `--output DIR` 指定新任务的结果父目录。默认使用任务中的 `result_folder`，相对路径从启动目录解析。
- `--iterations N` 指定本次新增的外层更新数。省略时持续运行，可用 Ctrl+C 停止。两个示例独立划分体网格，尺寸存在随机扰动。精确比较两种目标时应使用同一份求解存档。

## 用 C++ 定义任务

[完整弯曲算例](example/03_bending_actuator.cpp) 的 `define_task()` 直接注册部件、工况、材料、求解器、更新器和目标函数。`objective_function(states, design)` 使用 TorchFEA 的工况和设计张量，返回可求导的标量。修改后重新编译该目标即可。

```bash
cmake --build build --target bending_cpp -j 4
./build/bending_cpp check
./build/bending_cpp run --device cpu --iterations 1
```

也可以[保留 .morph 参数，只用 C++ 写目标函数](docs/cpp-migration.md#用-c-定义目标函数)。两种入口最终都构造同一个 `Controller`。

## 设计灵敏度

两份示例每轮都在 `log/femodel&results/design_gradient_N.npz` 保存物理目标对 CPGEO 控制点、参考点位置和材料参数的总导数。优化器仍只更新控制点。自定义目标可用 `fn(states, design)` 直接读取设计变量。新增非线性参数化和梯度字段见[端到端设计灵敏度](docs/cpp-migration.md#端到端设计灵敏度)。

## 恢复

优化在当前进程中连续运行。发生错误时程序记录错误并退出，已提交的步骤可手动续算。

将 `run_dir` 换成首次运行输出的完整结果路径。历史记录最后一行对应最近一次已提交的更新。可选用当前程序或归档中的同版程序。

```bash
run_dir=outputs/03_bending_actuator/03_bending_actuator_TYYYYMMDD_HHMMSS
./build/morphopt resume "$run_dir" --iterations 5
# 使用归档中的程序时改用下一行
"$run_dir/scripts/morphopt/morphopt" resume "$run_dir" --iterations 5
```

纯 C++ 算例使用 `./build/bending_cpp resume "$run_dir" --iterations 5`，也可以使用归档的程序。恢复时请使用相同的任务定义。

## 构建

Linux 下需要 CMake 3.20 以上、支持 `std::format` 的 C++20 编译器、LibTorch、TorchFEA 的内核及 CAD 和灵敏度静态库、CPGEO 原生库、nlohmann/json、libzip、Qhull 和 VTK 9.4 以上的原生开发库。运行时需要兼容的动态库、Gmsh、MKL 和可离屏渲染的 OpenGL 环境。使用 CUDA 时还需要相应的驱动和运行库。

默认从相邻的 `../torchfea/build/native` 和 `../cpgeo/build/lib` 读取已编译的库。可通过 `TORCHFEA_ROOT`、`TORCHFEA_BUILD`、`CPGEO_ROOT` 和 `CPGEO_LIBRARY` 覆盖路径。LibTorch 和 TorchFEA 的 C++ ABI 需一致。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DLIBTORCH_ROOT=/opt/libtorch
cmake --build build -j 4
ctest --test-dir build --output-on-failure
```

本机可把 `-DLIBTORCH_ROOT=/opt/libtorch` 换成 `-DMORPHOPT_PREFIX="$HOME/.conda/envs/mine"`，直接使用该目录里的原生库。Gmsh 和 MKL 也可用环境变量 `TORCHFEA_GMSH_LIBRARY` 和 `PYPARDISO_MKL_RT` 指定。

可选的跨进程和归档回读测试还需要 Python 环境中的 CPGEO 与 PyVista。

```bash
cmake -S . -B build -DMORPHOPT_TEST_PYTHON="$HOME/.conda/envs/mine/bin/python"
cmake --build build -j 4
ctest --test-dir build --output-on-failure
```

[实现与结果目录](docs/cpp-migration.md) · [编码规范](docs/coding-rules.md) · 原 Python 基线 `c987070`
