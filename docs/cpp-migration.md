# MorphOpt 全量 C++ 迁移计划

**状态为设计提案，基线为 MorphOpt 的 `c987070`。** 目标是交付一个可独立运行的 C++ 优化系统。C++ 应用和 Python 二次开发共用一份动态库、同一套数值实现和存档。内置任务从建模、求解、更新、重启到结果浏览均可脱离 Python 运行。只有用户选择 Python 脚本或自定义 Python 组件时才需要解释器。

**第一项开发任务是打通最小的可微优化算例。** 用一份固定的四面体网格、一个设计变量和一个参考点转角目标，同时从 C 和 Python 驱动同一轮求解与更新。先验证跨库梯度、所有权和部署，再从基础组件开始实现各个模块。桌面端采用 Qt 6 与 VTK C++。

## 旧工程的使用边界

从空工作树开始，原 Python 工程仅用作行为参考、数值基准和算例来源。新工程不导入旧包，不保留旧类的兼容分支。文中提到的旧源码、测试和算例路径均相对于基线提交。可以在仓库外解包基线，使用独立环境运行对照实验。

```bash
baseline=$(mktemp -d)
git archive c987070 | tar -x -C "$baseline"
printf 'Python baseline: %s\n' "$baseline"
```

先从 `examples/` 和 `tests/` 提取最小可复现输入和预期输出。每个样本记录来源、单位、输入顺序、随机种子和容差。新测试独立加载这些数据，发布包无需访问 Git 或旧工程。

## 现状与可行性

按基线中 `src/morphopt` 下 Git 跟踪的 Python 文件统计，含注释和空行。UI 占约 66%，应独立安排工作量。行数不能推断加速比。

| 当前范围 | Python 行数 | 目标职责 |
|---|---:|---|
| `optcore/` | 6,954 | 控制器、设计变量布局、模型装配、求解适配、优化器与历史 |
| `shapeopt/` | 9,008 | 曲面、采样映射、约束、子问题与几何更新 |
| `simp/` 和 `codesign/` | 2,583 | 密度场、体积分数、偏置层及协同更新 |
| `postprocess/` | 2,590 | 无界面归档读取、场量、不可变快照和导出 |
| 包根与 `utils/` | 2,039 | 配置、进程监督、日志、积分和梯度校验 |
| `ui/` | 44,192 | 问题定义、编辑、脚本生成、预览、运行监控与结果查看 |

本机已用 C99 编译相邻 TorchFEA 的 `tests/c/test_capi.c`，直接链接其 Python 包中的 `libtorchfea.so`。CPU 测试覆盖模型与结果读写、多工况灵敏度和载荷 Jacobian 灵敏度。`tests/python/test_capi_graph.py` 的 CPU 往返梯度检查也已通过。这些结果验证了 TorchFEA 接口，MorphOpt 自身的动态库、跨两库求导、CUDA 和跨平台打包仍待实现与验收。

| 依赖 | 复用方式 | 开工前要验证的边界 |
|---|---|---|
| TorchFEA | 使用 `torchfea.h` 和 `TorchFEA::capi`，通过 RAII 管理句柄 | 工况链、热启动、装配参数写回、伴随回调、Jacobian 和拓扑材料。线程与设备调度继续由 TorchFEA 负责 |
| LibTorch | C++20、ATen、Autograd，沿用项目锁定的 PyTorch 2.9.1 与 float64 | 库和 Python 必须实际加载同一套 LibTorch，核对编译器 ABI、CPU/CUDA 构建与运行库 |
| CPGEO / BSPMap | 使用 `cpgeo.h` 和 `bspmap.h` 导出的原生函数 | 核对基函数、导数、偏移和索引类型、重建与错误语义。BSPMap 头含 C++ 声明，仅由内部 C++ 适配器包含 |
| torchfea_cad | 继续由该项目管理 CAD 历史、拓扑与网格 | 目前依赖 Python、Gmsh 和 OCP。先定义网格与面集交换结构，再由该项目提供 Gmsh/OCCT 原生接口。此项阻塞独立 CAD 任务 |
| SciPy、NumPy、PyVista 等 | 逐项替换最近邻、三角剖分、插值、数组存档及可视化调用 | 固定退化输入、距离并列和面方向测试。用 VTK C++ 实现显示与几何导出，渲染依赖留在应用侧 |

## 仓库和构建目标

沿用 TorchFEA 的内核静态库、C99 动态库和 ctypes 封装布局。以下是目标目录。按每阶段实际需要创建文件，首期只建立内核、公开接口、Python 封装及相应测试。

```text
CMakeLists.txt   cmake/               依赖发现、导出规则、运行库定位
include/morphopt.h                    唯一公共 C 头文件
src/include/                          私有 C++ 接口、所有权与数据结构
src/kernel/                           runtime、model、solver、optimization、archive
src/adapters/                         torchfea、cpgeo、bspmap、cad
src/api/                              句柄、错误转换、张量桥和回调
modules/                              shapeopt、simp、codesign、postprocess
applications/                         cli、worker、desktop
python/morphopt/                      _ffi、自动生成的签名、类型化 API、脚本入口
tests/                                c、cpp、python、integration、benchmarks
examples/   scripts/   docs/          共用算例、开发工具和双语文档
```

- `morphopt_kernel` 为内部静态库，使用位置无关代码。模块依赖内核协议，最终在组装层注册。内核不包含 Python、Qt 或 PyVista 头文件。
- `morphopt_capi` 只导出 `morphopt_*`，安装 `morphopt.h` 与 `MorphOpt::capi`。产物为 `libmorphopt.so`、`libmorphopt.dylib` 或 `morphopt.dll`。同一进程只装载一份内核。
- CLI、工作进程和桌面端通过公共接口访问任务与归档。C++ 客户端可用薄 RAII 封装。桌面和 Python 分别设构建开关，关闭两者仍可运行内置算例。
- `morphopt_python` 打包动态库、Python 包、生成的 ctypes 签名、类型声明和 `py.typed`。所有指针操作集中在 `_ffi.py`。签名由公共头生成，CI 检查一致性。

## 公共接口与 Python 二次开发

建议以任务和会话为中心组织接口。下列名称用于说明设计，尚未发布。只维护一套执行逻辑。新脚本、UI 生成器和示例直接面向新接口。

| 对象 | 主要操作 | 生命周期 |
|---|---|---|
| `Problem` | 注册部件、材料、工况、目标、更新器和资产，校验引用 | 可编辑。创建会话时冻结定义快照 |
| `Session` | 初始化、执行一步、分段运行、请求停止、保存和恢复 | 独占运行状态、设备、缓存与优化历史。同一会话串行操作 |
| `ObjectiveState` | 按名称读取 `motion`、`jacobian` 及设计量 | 仅在同步回调中借用。离开回调后视图失效 |
| `StepResult` / `Archive` | 查询目标分项、指标、梯度、几何、历史与有限元结果 | 只读。跨迭代保留的数据必须拥有独立存储或明确的共享所有权 |

**Python 目标示意**，沿用弯曲驱动器 `examples/bending_actuator/bending_actuator.py` 的工况、参考点和目标转角。假设调用方已经配置好 `problem` 的几何、载荷、材料和更新器。

```python
import morphopt


def bending_loss(state):
    """计算参考点绕 y 轴的转角误差平方。

    Args:
        state: 本次目标回调借用的可微工况状态。

    Returns:
        torch.Tensor: 保留计算图的标量损失。
    """
    ry = state.motion("load_case_1", "RP_1")[4]
    return (ry - 2.0).square()


problem.set_objective(bending_loss)
with morphopt.Session(problem, device="cpu") as session:
    result = session.step()
```

1. **C 边界。** 采用不透明句柄、UTF-8 字符串、定宽整数、长度和输出参数。每个创建函数配销毁函数。借用对象记录所有者，销毁允许空指针。所有异常在导出层转为状态码和线程局部错误详情。普通 C 调用者可用可复制的 CPU 数组。
2. **可微张量。** 两个库各自拥有自己的句柄类型。经 TorchFEA 的 `Tensor_to_aten` / `Tensor_from_aten` 传递独立的 `at::Tensor` 包装对象，保留存储、设备与计算图。成功后按接口转移所有权，失败由原分配方释放。禁止传裸数据指针代替张量或混用两个库的句柄。Python 端将 TorchFEA 采用的私有 AOTI 操作隔离在张量桥，启动时检查能力，缺失时明确报错。
3. **扩展层次。** 首先开放物理目标、指标和事件订阅，再开放局部目标、约束、设计映射、自定义部件和更新策略。内置组件走原生实现。自定义组件批量收发张量，避免逐点穿越 Python。回调与上下文由会话持有，回调线程获取 GIL，异常保留原始堆栈并中断当前步。禁止回调重入同一会话。
4. **脚本与恢复。** 内置任务持久化声明式定义及资产。Python 扩展保存脚本、入口名和必要状态，恢复时重新注册。纯原生入口遇到 Python 扩展应明确提示所需运行方式。查看已保存结果无需执行用户脚本。

以恒力夹爪 `examples/force_gripper/force_gripper.py` 检验扩展能力。分别迁移 `FingerPartBuilder` 的网格生成、`ForceObjective` 的力误差积分和 `ForceMaterial` 的厚度方向平均更新。用 Python 回调验证二次开发接口，再为该算例提供等价的原生组件。两种实现逐项对照力曲线、体积分数和更新后的控制点。任意用户脚本继续由 Python 执行。

## 运行和数值约定

对照旧工程的 `src/morphopt/optcore/{controller,objfunc,updaters}.py`，先固定以下行为。

```text
Problem → Session → 几何检查和网格 → TorchFEA 装配、工况求解
                 → 目标及伴随灵敏度 → 按设计变量分块 → 局部优化
                 → 统一写回 → 提交检查点 → 发布进度
```

- **状态隔离。** 用显式会话替换 `morphopt.controller`、递归设备迁移和全局默认设备。固定 `geometry → feamodel → materials` 顺序，记录名称、形状、偏移和设备。处理空块、多个更新器与共享对象。TorchFEA 使用 CPU 设计叶张量，切片到优化设备的复制须可微，返回原始物理梯度。
- **求解。** 保持工况父子链、根工况初值、固定几何热启动和结果注册顺序。用 TorchFEA 的设计写回与目标回调完成伴随分析。含载荷 Jacobian 的任务单独验证。FEA 线程池只由 TorchFEA 创建。
- **子优化。** 区分跨外迭代的 SR1 物理代理和每次试算重置的 L-BFGS 历史。保留无历史时按方向最大分量确定初始步长、回退线搜索、步长限制和连续小步停止条件。固定、灵敏度、自适应策略分别验证权重、约束分项与最终接受步。迁移期间不同时调整收敛算法。
- **曲面。** `GroupedBasis` 缓存固定索引、权重与逆排列，每次读取实时控制点。位置和五个导数共用分组，核对翻面、空行、非顺序索引及梯度累加。先做 ATen 基线，标量用反向求导，多输出用分块 VJP。验证 JVP 与二阶导数。C++ 迁移不会自动获得 `torch.compile` 的融合效果，根据实测决定是否增加专用 CPU/CUDA 算子。
- **重建。** CPGEO 新建时首次重建，恢复和连续计算都按最大影响面积是否超过阈值乘最小影响面积判断。重建后刷新采样、映射和受影响的历史，进程重启本身不触发重建。
- **存档。** 本轮有限元结果和快照对应更新前的设计，恢复参数对应更新后的设计。保留 `.tfea`、`.tres`，另存设计、代理历史、策略状态、指标和资产。先写临时文件并校验，再原子发布完成记录。只从已提交轮次恢复，支持指定轮次。重启后缓存由设计重建。
- **故障。** 将 `opt_runner.py` 的监督逻辑放入独立父进程。首个检查点前失败直接报告，之后失败或 CUDA OOM 时回收工作进程并从最近完成步重启。正常暂停、用户停止和异常分开处理。原生任务启动原生 worker，脚本任务启动 Python worker。库内单步调用返回错误，进程监督由宿主选择。

## 实施顺序与验收

| 阶段 | 可交付成果 | 通过条件 |
|---|---|---|
| P0 基线 | 固定输入网格、初值、种子、载荷、设备与依赖清单，导出 Python 基准数据 | 能独立复现目标、方向导数、线搜索、权重、更新量及恢复状态。记录已有 CPGEO 重建失败样本 |
| P1 单步优化 | CMake、C 头文件、动态库、ctypes、TorchFEA 适配、单变量目标与一步更新 | 无 Python 的 C 程序与 Python 回调得到一致的目标和梯度，中心差分通过。回调失败、过期视图和重复创建销毁有测试 |
| P2 通用内核 | 原生装配、工况链、设计布局、优化器、运行监督和检查点 | 多工况与 Jacobian 梯度通过。连续跑三步与跑一步后恢复两步结果一致。注入首轮失败、后续 OOM 和写盘中断 |
| P3 形状优化 | BSP、CPGEO、网格曲面、分组映射、几何约束、权重和代理 | 弯曲驱动器及工作空间算例对齐。至少覆盖一次重建和一次不重建。CAD 适配未完成时明确标记使用外部网格的测试 |
| P4 拓扑与协同 | SIMP 密度场、材料灵敏度、偏置层及多更新器 | SIMP 夹爪、恒力夹爪与新增的最小协同算例通过，分别校验几何和材料方向导数 |
| P5 原生几何与后处理 | CAD 历史、Gmsh 剖分、面集、BRep/NURBS、归档、场量和导出 | 混合圆柱与 STEP 单面通过。六个算例的原生等价定义均可由独立 CLI 运行、续算和读取，进程不加载 Python |
| P6 原生桌面 | Qt 6、VTK、问题编辑与撤销、双语资源、资产预览、任务管理、历史与导出 | 打开六份 `.morph`，修改、保存、重开、导出 Python 脚本，核对曲面预设、选面、监控、结果浏览及独立 FEA |
| P7 发布与收尾 | 原生 SDK、CLI、桌面安装包、平台 wheel、示例、API 参考和迁移指南 | 三平台干净安装通过。清除对基线目录和开发环境的引用，验证 SDK、示例、扩展与测试可独立使用 |

**依赖关系。** P0 → P1 → P2 为主线。P1 同时启动 CAD 原生接口验证与安装包试构建。P2 后形状和材料可分开推进，协同更新需要两者。桌面端先通过 CLI 验证问题定义和归档协议，再依次实现编辑、运行、观察与独立有限元页。旧 UI 仅用于核对交互与截图。

## 测试与发布

- **数值门槛建议。** 固定拓扑和光滑状态下，CPU float64 的代数与映射测试先用 `rtol=1e-9`、`atol=1e-11`。对单位方向做多步长中心差分，按 `abs(ad-fd) / max(1, abs(ad), abs(fd))` 计算误差，初始目标为 `1e-5` 以内。非线性求解另记残差、收敛状态与目标。接触切换和重新剖分单独做分支测试，避免跨不连续点比较导数。
- **回归入口。** 从旧工程的 `tests/optcore/`、`tests/shapeopt/`、`tests/postprocess/` 和 `tests/ui/` 提取固定样本。CTest 覆盖 C++ 数值与纯 C 接口，pytest 覆盖安装包、回调和生成脚本。增加双会话隔离、错误所有权、内存检查及长时间循环。
- **性能门槛。** 分别记录冷启动、预加载、求解、伴随、150 步子优化、写盘和峰值显存。对同一输入比较基线的分组编译、C++ ATen 和候选融合实现。预热后至少重复五次，CUDA 计时前后同步。另测更换曲面尺寸。以端到端耗时和内存决定是否优化算子。
- **发布。** 旧工程的通用 wheel 无法携带目标平台的动态库。新流水线从同一源码包分别构建 Linux x64、Windows x64、macOS ARM64 的平台 wheel。独立 SDK 用 CMake 安装包。单独验证 Python 依赖包能否提供头文件、导入库和运行库，缺少时从配套 SDK 构建。检查相对运行库路径、Windows DLL 查找和重复加载，禁止依赖相邻源码目录。另设真实 CUDA 测试。

## 首个合并请求清单

- [ ] 保存一个不需要 CAD 的固定网格样本及 Python 对照结果。以一个自由节点坐标作为设计量，验证转角对它的导数非零。
- [ ] 从已安装的 SDK 发现 LibTorch 和 TorchFEA。建立 `morphopt_kernel`、`morphopt_capi` 和 C99 测试，检查导出符号。
- [ ] 实现最小问题、会话、张量和错误接口。用原生目标跑通求解、伴随和单次更新。
- [ ] 生成 ctypes 签名，用等价 Python 目标重复该步，加入梯度、异常和生命周期测试。
- [ ] 从构建目录外运行 C 客户端和已安装的 wheel，记录两条路径的数值与耗时。通过后再迁移通用控制器。
