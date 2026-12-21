# MorphOpt 编码规范

[开发文档](README.md) · [项目首页](../../README.md) · [原生内核与任务定义](cpp-migration.md) · [格式配置](../../.clang-format)

适用于 C++20 内核、命令行程序、内嵌 Python 变量及测试。命名和排版参考 TorchFEA。

## 迁移原则

所有模块默认沿用原 Python 工程（Git 提交 `c987070`）的目录、类层次、对象归属和调用顺序。迁移前先定位 Python 对应实现。只有 C++ 对象生命周期、外部库接口或已验证的性能需求等具体原因要求调整时，才偏离原架构，并在[迁移文档](cpp-migration.md)中记录对应关系和原因。

[`.morph` 文件](../../example/03_bending_actuator.morph)和 [C++ 算例](../../example/03_bending_actuator.cpp)共用同一套组件接口，Python 扩展限于自定义变量。未实现的操作应明确报错。

- 任务 JSON 的字段读取和类型检查集中在 `TaskParser`。业务组件接收具体的 C++ 参数，模型引用和参数范围由两种入口共用的构造与校验逻辑检查。
- 只允许 CPGEO 和 BSP 参与形状更新。BRep 和 NURBS 面保留静态几何用途，详见[可更新曲面](cpp-migration.md#可更新曲面)。
- `modelparams/params` 组合三个参数集合，协调重初始化、有限元建模和参数保存。部件和实例、有限元组件、材料分别放在 `parts/`、`fea/`、`materials/`。所有部件共用 `Part` 的实例定义。
- 通用子优化器保留在 `optcore/updaters` 的 `BaseUpdater::Optimizer` 下。形状更新、策略和各几何约束分别归属 `shapeopt/update_boundary_part`、`shapeopt/strategies` 和 `shapeopt/objectivefuncs/`。
- 跨模块共用且不依赖优化流程的功能放在 `utils/`，例如张量转换、NPZ 读写和路径处理。各模块直接引用所需的工具头文件，`utils/` 不引入业务模块的头文件。
- 算例参数留在任务文件中，避免在通用组件中硬编码。

## 1. 计算与依赖选择

**默认用原生 C++ 和 STL 完成计算。** 从输入、算法到结果都能用标准库表达时，直接使用标准库。即使上游或下游调用 TorchFEA，也不要求 MorphOpt 内部使用 Tensor。

| 任务 | 默认写法 |
|---|---|
| 标量、三维点、固定阶矩阵、积分表 | `double`、`std::array`、`constexpr`、`<cmath>` |
| 设计变量、梯度、控制点、L-BFGS 历史 | `std::vector<double>` 持有，`std::span` 传入数值函数 |
| 点积、向量更新、线搜索、SR1、收敛判据 | 标准算法或明确的循环，复用工作缓冲区 |
| 曲面基函数、SIMP 稀疏映射及转置 | 行偏移、列索引和权重分开连续存储，遍历有效项 |
| 拓扑、集合、名称查找、参数表、存档 | 具名结构体、标准容器、文件系统与流 |
| FEA 求解、工况调度、伴随灵敏度 | 使用 TorchFEA 接口。工况并发和设备调度由 TorchFEA 负责 |

### STL 与 LibTorch 的使用

**STL 优先只约束具体算法的实现。** 内核和测试可以正常链接 LibTorch。同一模块中可以同时使用 STL 和 LibTorch，无需为此拆分构建目标或维护两套实现。

- 普通 CPU 数据直接用标准库处理。例如 L-BFGS 的历史向量已存为 `std::vector<double>`，点积和向量更新就直接在原有存储上计算。
- 需要自动微分、保留 TorchFEA 的计算图或在 GPU 上连续计算时，可直接在相应的 C++ 接口和实现中使用 Tensor。例如转角已是可微张量时，直接用张量计算目标误差，避免提取标量导致梯度中断。
- 避免为了统一数据类型而在 STL 和 Tensor 之间来回复制。跨库交换 ATen 对象时核对 LibTorch ABI、设备、数据类型、所有权和失败释放路径。禁止把 GPU 地址包装成 CPU 的 `std::span`。

### 数值计算示例

固定权重的映射 `y = W x` 在 CPU 上直接遍历稀疏行。反向计算为 `Wᵀ g`，相同列的贡献必须累加。只有权重与设计变量无关时，才能把权重视为常量。控制点改变后读取新坐标，拓扑或采样改变后重建索引和权重。

以下示例展示输入借用、形状校验、空输入和异常约定。生产代码可以在构造固定映射时一次校验索引，避免在每次求值时重复检查。

```cpp
#include <cstddef>
#include <span>
#include <stdexcept>

namespace morphopt
{
    /// Evaluates one sparse basis row for a scalar control field.
    ///
    /// @param[in] p_columns Zero-based control indices in this row.
    /// @param[in] p_weights Fixed coefficients in the same order as p_columns.
    /// @param[in] p_values Control values borrowed for this call.
    /// @return Weighted sum in the units of p_values, or zero for an empty row.
    /// @throws std::invalid_argument If the index and weight counts differ.
    /// @throws std::out_of_range If a column lies outside p_values.
    [[nodiscard]] double evaluate_row(std::span<const std::size_t> p_columns, std::span<const double> p_weights,
                                      std::span<const double> p_values)
    {
        if (p_columns.size() != p_weights.size())
        {
            throw std::invalid_argument("Column and weight counts differ.");
        }

        double sum = 0.0;
        for (std::size_t entry = 0; entry < p_columns.size(); ++entry)
        {
            const auto column = p_columns[entry];
            if (column >= p_values.size())
            {
                throw std::out_of_range("Control index outside the input field.");
            }
            sum += p_weights[entry] * p_values[column];
        }
        return sum;
    }
} // namespace morphopt
```

## 2. 文件组织与依赖方向

| 路径 | 职责 |
|---|---|
| `src/include/`、`src/kernel/` | 内核头文件与实现文件按相同的相对路径和文件名一一对应 |
| `src/cli/` | 命令行入口、命令接口及其实现 |
| `example/` | 可直接打开的 `.morph` 任务、同名的独立 C++ 算例和自定义变量脚本 |
| `tests/unit/` | 按 `src/kernel/` 的相对路径组织独立组件测试 |
| `tests/morphopt/` | 命令行、跨组件求解、归档和续算测试 |

- 同一模块的声明和实现集中在对应的 `.h` 和 `.cpp` 文件中。例如，`TaskParser` 的解析方法统一在 `optcore/task_parser.cpp` 实现。模板定义保留在所属模块的头文件中。
- 头文件直接包含声明所需依赖。私有头用 `#pragma once`。
- `.cpp` 首先包含对应头文件。其余按项目头、第三方头、标准库头分组，组间空行，组内按路径排序。仅实现需要的依赖放在源文件。
- 私有头相对 `src/include/` 引用，如 `"optcore/updaters.h"`。内核使用 `morphopt` 命名空间，跨文件实现细节使用 `morphopt::detail`。单个源文件的局部实现放入匿名命名空间。禁止在头文件里写 `using namespace`。
- 单一调用点的简单转发或短辅助逻辑直接写在调用处。独立算法、资源管理、公开协议和多态扩展点可单独保留。依赖对象状态的辅助函数设为私有成员，仅依赖参数的局部算法写成源文件内自由函数。

## 3. 命名与排版

| 对象 | 规则 | 示例 |
|---|---|---|
| C++ 类型、类型别名 | `PascalCase`，保留已有专业名称 | `Controller`、`QuadraticHistory`、`LBFGS` |
| 命名空间、文件名 | `snake_case` | `morphopt::detail`、`controller.h` |
| 函数和方法 | `snake_case`，属性用 `get_*`、`set_*`，布尔查询用 `is_*`、`has_*` | `evaluate_row`、`get_iteration`、`is_converged` |
| C/C++ 具名形参 | `p_`，涵盖构造函数、lambda、声明与定义 | `p_weights`、`p_out_result` |
| 数据成员 | `m_`，涵盖公有、私有、静态成员及 C 结构体字段 | `m_values`、`m_iteration` |
| 局部变量、命名空间常量、C++ 枚举值 | `snake_case`，枚举使用 `enum class` | `point_index`、`StepStatus::accepted` |

计数用 `_count`，下标用 `_index`，偏移用 `_offset`。容易混淆的量注明单位，如 `angle_rad`。同一概念在各层使用相同术语。外部库沿用正式名称，Python 中直接 `import torchfea`。

- C/C++ 使用根目录的 `.clang-format`，缩进 4 个空格，行宽 120，左花括号独占一行。简单类内函数允许按配置单行排版。控制语句即使只有一条语句也加花括号。每条声明只引入一个变量。
- 指针和引用符号靠近变量名，如 `const Params &p_params`。访问当前对象的非静态成员必须显式写 `this->`，构造初始化列表中的成员名除外。单参数转换构造函数默认 `explicit`，覆写函数写 `override`。
- 类内依次排列 `public`、`protected`、`private`。每区依次放嵌套类型、成员与常量、生命周期函数、属性、业务操作、友元。省略空区。初始化列表遵循成员声明顺序。源文件定义与头文件声明同序，重载相邻。
- 只读变量与成员函数用 `const`。固定维数、索引表、积分常量优先 `constexpr`。纯数据用 `struct`，资源管理和需要维持不变量的类型用 `class`。结果不可忽略时用 `[[nodiscard]]`。

## 4. 数据布局、所有权与运行状态

- 默认浮点计算用 `double`。容器计数和索引用 `std::size_t`，内部从零编号。跨接口转换检查负数、越界和维数乘积溢出。数组注明形状、存储顺序和单位。反映物理维度的固定长度优先用 `std::array`。
- 只读连续区间按值传 `std::span<const T>`，可写区间用 `std::span<T>`。字符串短期借用用 `std::string_view`。跨调用保存时由对象持有数据或明确绑定所有者。扩容、重建、切换设计后不得继续使用失效视图。
- 小对象按值传递，大对象只读用 `const T &`。优先值语义和 RAII，独占资源用 `std::unique_ptr`，确有共享生命周期时才用 `std::shared_ptr`。
- 内核函数禁止使用输出参数。单项结果直接按值返回，多项结果使用 `std::tuple` 或具名 `struct`。禁止通过引用、指针或可写缓冲区让调用方接收计算结果。需要接管已有对象时按值接收，使用移动语义传递所有权并返回处理后的对象。
- 注册接口沿用原方法的参数和返回值。用 `std::vector` 记录注册顺序，用映射表查名称。查询已有键用 `find()` 或 `at()`。梯度布局、工况输出、存档顺序不依赖哈希表遍历。
- `Controller` 持有 `params`、`solver`、`updater`、`objfun` 和 `history`。`Solver` 与 `Updaters` 共用该控制器的 `Params`。区分固定拓扑、连续设计量与试算缓冲区，试算失败不得污染已接受状态。
- 同一控制器串行修改。只读数据可以共享，可写临时量由对应组件或线程持有。工况并发和设备调度由 TorchFEA 负责。并行转置累加必须避免数据竞争。保存完成后再发布进度。

## 5. 接口注释

C/C++ 接口使用英文 `///`。首句一行描述职责，空一行后按声明顺序列 `@tparam`、`@param[in]`，再写 `@return` 与必要的 `@throws`。参数名与签名逐字一致。构造、析构和 `void` 函数省略 `@return`，写清副作用和所有权。对于需要操作已有运行状态的接口和第三方规定的回调，使用 `@param[in,out]` 标明状态变化。

声明处覆盖所有访问区、重载、覆写和内联定义。只有源文件定义的函数在定义处写。类型、成员、枚举值和具名常量注明含义。接口变更时同步维护形状、设备、单位、借用期限、失败状态与求导关系。实现内的注释解释算法依据或边界条件。

Python 手写函数使用一行摘要和 `Args:`、`Returns:`，无显式参数时可省略参数表，返回空值写明 `None` 及实际影响。必要时补充 `Raises:`。类型声明、实现和文档使用相同参数名。

## 6. 自定义变量

- 原生任务构建和运行均无需 Python。仅在任务包含自定义变量时启动独立解释器。检查时禁止执行用户代码。求值时传入声明的工况状态，并在返回后检查目标和梯度。
- 每次调用使用当前计算图的张量。禁止跨迭代缓存工况视图、可微张量或变形后的网格。
- 用 `[载荷名, 参数下标]` 声明雅可比依赖。不要根据脚本字符串猜测载荷名。
- 表达式仅使用内核支持的运算。不能将任意表达式字符串交给 Python 执行。

## 7. 提交前检查

- 对照基线和算例检查组件职责、工况顺序、坐标及单位。新增配置要补充合法与非法输入测试。
- 使用 `clang-format --dry-run --Werror` 检查变更的 C++ 文件，Python 测试和示例使用 `ruff format --target-version py312`。
- 按[项目首页](../../README.md)构建并运行 CTest。可微算子另做方向差分，记录实际使用的模型和误差。
