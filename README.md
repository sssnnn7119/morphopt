# MorphOpt

用 [弯曲驱动器任务](example/03_bending_actuator.morph) 定义 CPGEO 曲面、材料、正负压工况和形状约束。C++20 内核调用 TorchFEA 完成静力求解和伴随分析，再用 L-BFGS 更新控制点。自定义变量的 Python 函数内嵌在 `.morph` 中。

## 构建

当前工作进程管理使用 Linux。需要 CMake 3.20 以上、C++20、nlohmann/json、pybind11、带开发头文件的 Python，以及同一个环境中的 PyTorch、带灵敏度模块的 TorchFEA、torchfea_cad、CPGEO、Gmsh、NumPy、SciPy、tabulate 和 PyVista。构建时会从指定的 PyTorch 包读取 ATen 头文件、动态库和 C++ ABI 设置。JSON 头文件可从相邻 TorchFEA 仓库的 `thirdparty/` 读取。

```bash
conda activate mine
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DPython_EXECUTABLE="$(command -v python)"
cmake --build build -j 4
ctest --test-dir build --output-on-failure
```

命令行程序从同目录加载 `libmorphopt.so`。部署和复制程序时请保留这两个文件。使用局部符号加载可以避免主程序链接的 ATen 改变 TorchFEA 线性求解器所用的数值库。

## 运行

```bash
./build/morphopt check example/03_bending_actuator.morph
./build/morphopt run example/03_bending_actuator.morph --device cuda:0 --iterations 5
```

- `check` 只校验任务、引用、脚本语法和入口，不执行自定义代码。只对可信任务和归档使用 `run`、`resume`。
- 示例默认使用两张 GPU。单卡用 `--device cuda:0`，CPU 用 `--device cpu`。覆盖时，求解器只用一名工作线程，更新器也切换到指定设备。两个压力工况仍然独立。
- `--output DIR` 指定新任务的结果父目录，默认从任务的 `result_folder` 读取，相对路径以启动目录为准。
- `--iterations N` 指定本次新增的外层更新数。省略时持续运行，可用 Ctrl+C 停止。外层优化从第 0 步开始计数，完成求解后打印从 1 开始的迭代号和损失。历史记录落盘后才算该步提交。中断后读取最近一次完整保存的控制点和自适应系数。

使用当前二进制恢复时，把第一次运行输出的完整结果路径传给 `resume`。也可以用结果中保存的启动脚本和二进制继续。新任务不再复制依赖包源码，恢复时需要安装兼容的 TorchFEA、torchfea_cad 和 CPGEO。

```bash
run_dir=outputs/03_bending_actuator/03_bending_actuator_TYYYYMMDD_HHMMSS
./build/morphopt resume "$run_dir" --iterations 5
# 或使用归档内的程序
python "$run_dir/scripts/MAIN_SCRIPT_FOR_RESTART.py" --iterations 5
```

[实现与结果目录](docs/cpp-migration.md) · [编码规范](docs/coding-rules.md) · 原 Python 基线 `c987070`
