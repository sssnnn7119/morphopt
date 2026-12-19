# MorphOpt

用一个 `morphopt` 可执行文件读取 `.morph` 任务。两份弯曲驱动器示例使用相同的几何、材料、正负压工况、形状约束和目标表达式 `-positive_ry + negative_ry`。

| 任务 | 正压转角 | 负压转角 | Python 依赖 |
|---|---|---|---|
| [原生弯曲](example/03_bending_actuator.morph) | 内置 `displacement` | 内置 `displacement` | 无 |
| [自定义弯曲](example/03_bending_actuator_python.morph) | 内联 Python 函数 | 内置 `displacement` | 独立进程使用 PyTorch、TorchFEA 和 NumPy |

## 运行原有优化任务

原有 UI 导出的伸长、扭转、弯曲、三输入工作空间和夹爪任务可直接交给同一可执行文件。前四项更新曲面，夹爪使用 CAD 历史、二次四面体和 SIMP 材料场。内置目标、载荷雅可比和设计灵敏度均在 C++ 内核计算。

```bash
tasks=/run/media/song/SS/minedata/learning/Publications/RAL2026FEA/results/optimization
./build/morphopt check "$tasks/04_workspace3T.morph"
./build/morphopt run "$tasks/04_workspace3T.morph" --device cpu --iterations 1 --output outputs
./build/morphopt run "$tasks/05_gripper.morph" --device cuda:0 --iterations 1 --output outputs
```

`.morph` 只定义任务。每次运行和续算都通过 `--device` 指定主设备。求解器默认使用同一设备，也可用 `--solver-devices` 单独分配。每次启动的设备列表和起始步记录在 `log/morphopt.log` 中。

在一张卡上依次运行五项任务，每项完成三轮外层更新。

```bash
for task in "$tasks"/0[1-5]_*.morph; do
    ./build/morphopt run "$task" --device cuda:0 --iterations 3 --output outputs/ral-gpu || break
done
```

每项任务单独创建带时间戳的目录。`log/history_record.csv` 记录目标和子求解次数，`log/views/` 保存求解时的模型与位移，`log/params/` 保存更新后的设计预览。

## 运行弯曲示例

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
- `run` 和 `resume` 都需要 `--device cpu` 或 `--device cuda:0` 等主设备参数，用于形状和材料更新。`check` 无需设备参数。
- `--solver-devices cuda:0,cuda:1` 为两个 TorchFEA 工作线程各分配一张卡。`--solver-devices cpu,cpu` 在 CPU 上使用两个工作线程。省略时使用主设备上的一个工作线程。
- `--output DIR` 指定新任务的结果父目录。默认使用任务中的 `result_folder`，相对路径从启动目录解析。
- `--iterations N` 指定本次新增的外层更新数。省略时持续运行，可用 Ctrl+C 停止。两个示例独立划分体网格，尺寸存在随机扰动。精确比较两种目标时应使用同一份求解存档。

## 用 C++ 定义任务

[完整弯曲算例](example/03_bending_actuator.cpp) 的 `define_task()` 注册部件、工况、材料、求解器、更新器和目标函数。文件末尾的 `main()` 选择设备并启动优化。直接运行时使用 `cuda:0` 更新设计，使用 `cuda:0` 和 `cuda:1` 求解工况，共执行 100 步。

```bash
cmake --build build --target bending_cpp -j 4
./build/bending_cpp
```

临时切换设备或步数时可直接传命令行参数。下面的命令检查算例，然后在 CPU 上优化一步。

```bash
./build/bending_cpp check
./build/bending_cpp run --device cpu --iterations 1
```

修改 C++ 算例后重新编译 `bending_cpp` 即可。也可以[保留 .morph 参数，只用 C++ 写目标函数](docs/cpp-migration.md#用-c-定义目标函数)。

## 设计灵敏度

两份示例每轮都在 `log/femodel&results/design_gradient_N.npz` 保存物理目标对 CPGEO 控制点、参考点位置和材料参数的总导数。优化器仍只更新控制点。自定义目标可用 `fn(states, design)` 直接读取设计变量。新增非线性参数化和梯度字段见[端到端设计灵敏度](docs/cpp-migration.md#端到端设计灵敏度)。

## 恢复

优化在当前进程中连续运行。发生错误时程序记录错误并退出，已提交的步骤可手动续算。

将 `run_dir` 换成首次运行输出的完整结果路径。默认从最后一次已提交的更新继续。下面的命令改用 GPU 更新设计，在 CPU 上求解工况，再计算 5 步。

```bash
run_dir=outputs/03_bending_actuator/03_bending_actuator_TYYYYMMDD_HHMMSS
./build/morphopt resume "$run_dir" --device cuda:0 --solver-devices cpu,cpu --iterations 5
```

**指定 `--start-step N` 时，默认在原目录删除第 N 步及以后的旧结果，再从第 N 步开始计算。** 步号从 1 开始，最多为最后已提交步号加 1。即使重算失败，已删除的结果也不会自动恢复。要保留原目录，添加 `--keep-original`，程序会复制前 N−1 步到同级新目录。

```bash
# 保留原结果，在新目录读取第 9 步的设计并计算第 10 至 14 步
./build/morphopt resume "$run_dir" --device cpu --start-step 10 --iterations 5 --keep-original
```

纯 C++ 算例使用 `./build/bending_cpp resume "$run_dir" --device cpu --iterations 5`。两类任务都可使用归档中的 `"$run_dir/scripts/morphopt/morphopt"` 执行相同的续算命令。纯 C++ 任务需使用相同的任务定义。

## 构建

Linux 下需要 CMake 3.20 以上、支持 `std::format` 的 C++20 编译器、LibTorch、TorchFEA 的内核及 CAD 和灵敏度静态库、CPGEO 原生库、nlohmann/json、libzip、Qhull 和 VTK 9.4 以上的原生开发库。运行时需要兼容的动态库、Gmsh、MKL 和可离屏渲染的 OpenGL 环境。使用 CUDA 时还需要相应的驱动和运行库。

默认从相邻的 `../torchfea/build/native` 和 `../cpgeo/build/lib` 读取已编译的库。拓扑模块使用同一 TorchFEA 源码树中的 `modules/topology` 编译，确保与当前内核使用相同的头文件。可通过 `TORCHFEA_ROOT`、`TORCHFEA_BUILD`、`CPGEO_ROOT` 和 `CPGEO_LIBRARY` 覆盖路径。LibTorch 和 TorchFEA 的 C++ ABI 需一致。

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

## 测试

`tests/unit/` 按 `src/kernel/` 的目录组织，每份 C++ 测试可以独立运行。命令行、任务组装、梯度与归档联调在 `tests/morphopt/`。配置上述测试解释器后，还可显式指定论文任务目录来启用原尺寸算例。

```bash
cmake -S . -B build -DMORPHOPT_TASK_DIR="$tasks" -DMORPHOPT_TEST_PYTHON="$HOME/.conda/envs/mine/bin/python"
cmake --build build -j 4
ctest --test-dir build -L unit --output-on-failure
ctest --test-dir build -L morphopt -LE ral --output-on-failure
ctest --test-dir build -L ral -j 4 --output-on-failure
```

原尺寸测试使用 CPU，保留任务的原始网格与子优化预算。每项执行一轮，夹爪还会用归档程序续算一轮。结果保留在 `build/tests/morphopt/outputs/<任务名>/`，可直接打开每轮的 `log/views/iteration_NNNNNN.vtm`。Python 仅用于测试驱动和回读验证，这五项优化均禁用 Python 回调。

[实现与结果目录](docs/cpp-migration.md) · [编码规范](docs/coding-rules.md) · 原 Python 基线 `c987070`
