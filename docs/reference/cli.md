# 命令行与 Python

[接口参考](README.md) · [单步算例](../guide/workflow.md) · [命令解析](../../src/cli/command.cpp) · [Python 声明](../../python/morphopt/cli.py)

## 任务命令

```text
morphopt check TASK.morph
morphopt run TASK.morph --device DEVICE [--iterations N] [--solver-devices D1,D2,...] [--output DIR]
morphopt resume RUN --device DEVICE [--iterations N] [--solver-devices D1,D2,...] [--start-step N] [--keep-original]
morphopt-ui [TASK.morph]
morphopt-ui --result RUN
```

`TASK.morph` 指任务文件，`RUN` 指单次运行目录。`check` 检查任务结构与组件引用并列出工况分组。静力收敛和 Python 回调返回值在实际计算时验证。`run` 和 `resume` 在 `Result:` 行输出结果目录。Python 安装环境还可使用 `python -m morphopt` 调用内核。

| 参数 | 作用与取值 |
| --- | --- |
| `--device` | 运行和续算必填。设计更新的主设备，例如 `cpu` 或 `cuda:0` |
| `--solver-devices` | 每个求解线程对应一个设备，默认一个线程使用主设备。`cpu,cpu` 表示两个 CPU 线程 |
| `--iterations` | 本次执行的外层步数，正整数。省略时持续运行 |
| `--output` | 新任务的结果父目录，默认取任务的 `result_folder`。相对路径以启动目录为基准 |
| `--start-step` | 续算的第一步，范围为 1 至最后已提交步号加 1，默认取上界 |
| `--keep-original` | 复制起始步之前的存档到同级新目录，保留原目录。原地回退会在计算前删除起始步及后续结果 |

## 终端界面

`morphopt-tui` 在本地终端和 SSH 会话中支持任务定义、计算监视和结果导出。空参数启动时打开目录浏览器。指定任务文件时显示任务摘要，指定运行目录时显示最新已保存的迭代结果。

```sh
morphopt-tui --new
morphopt-tui --edit example/03_bending_actuator.morph
morphopt-tui example/03_bending_actuator.morph --iterations 5 --device cpu
morphopt-tui /path/to/run
morphopt-tui --attach /path/to/run --page history --lang en
morphopt-tui --attach /path/to/run --snapshot
```

![弯曲驱动器第 9 步的终端总览](../guide/terminal.png)

| 按键 | 功能 |
| --- | --- |
| `1` 至 `5`、`Tab` | 依次切换任务、总览、迭代历史、优化器和日志 |
| `←`、`→` | 在总览和历史页切换目标值、指标、耗时和约束等数值曲线 |
| `↑`、`↓`、`PgUp`、`PgDn` | 选择迭代步或滚动列表。优化器页沿用选中的迭代步 |
| 任务页 `↑`、`↓` | 切换左侧模块。按 `Enter` 或 `→` 进入右侧参数列表后，上下键逐行浏览。按 `←` 或 `Esc` 返回模块列表 |
| `Home`、`End` | 定位首行或末行。`End` 恢复跟随最新记录 |
| `L` | 在日志页切换 `morphopt.log`、`torchfea.log` 和本次进程输出。每项保留末尾约 128 KiB |
| `N`、`D` | 新建空白任务、编辑当前任务 |
| `W` | 打开快速开始向导 |
| `X` | 打开 CAD 部件导出或所选迭代步的分析与导出工具 |
| `O`、`C` | 打开任务或结果目录，检查任务 |
| `R` | 新建计算或续算。按 `Tab` 或上下键依次设置新增步数、主设备、工作线程数、各线程设备和输出目录或起始步。续算时 `F` 切换保留原结果选项，回车确认 |
| `S` | 立即中断当前迭代。状态变为“已停止”后，按 `D` 返回优化定义，按 `R` 从最近一次完整保存的迭代续算。若首步尚未保存，按 `R` 重新开始 |
| `Q`、`Esc` | 空闲时退出监视页。关闭终端时，当前会话启动的优化进程随之结束。对话框中按 `Esc` 取消 |
| `E`、`?` | 切换中英文或显示快捷键 |

**任务页**（`1`）显示当前 `.morph` 的几何尺寸、工况值、材料模型、目标表达式、更新策略和约束。打开已有结果时，任务定义取自运行目录中的 `scripts/MAIN_SCRIPT_FOR_RESTART.morph`。左侧“下次运行”显示本次终端会话拟采用的设备和步数。

![弯曲驱动器的任务摘要与模块导航](../guide/terminal-task.png)

在“载荷与边界条件”中可核对载荷的作用位置，在“载荷工况”中可核对各工况的参数值。工况超过四个时，摘要仅列出工况总数。“设计更新器”按行列出最小距离矩阵及各项约束的参数。参数名沿用任务文件中的字段名。内嵌脚本与编码资产仅显示字节数。

**任务编辑器**

按 `N` 或执行 `morphopt-tui --new` 直接进入空白任务编辑器。初始模型包含一个空工况 `load_case_1`，几何、载荷、材料、目标和更新器由用户定义。按 `D` 或执行 `morphopt-tui --edit FILE.morph` 可修改已有定义。从 `.morph` 文件启动优化后，`D` 返回原任务文件。直接打开结果目录时，`D` 读取该次运行归档的模型，保存时需要指定新文件。

编辑完成后，在“任务设置”中选择“进入总览”，或在任意模块按 `M`。新任务需要指定保存路径，已有任务仅在内容有改动时提示确认保存。总览页中，按 `C` 检查任务，按 `R` 设置计算参数并启动优化。监视页的 `1` 和 `2` 分别对应任务和总览。

按 `W` 打开快速开始向导。选择气动驱动器形状优化或梁拓扑优化后，可编辑几何尺寸、网格、材料、目标及相应的气腔层、通道或体积分数。按 `S` 生成可编辑任务，按 `U` 返回向导。生成后再按 `S` 保存文件。向导直接调用共享任务模型，支持独立终端版和无显示器环境。

![终端任务编辑器](../guide/terminal-editor.png)

| 编辑器按键 | 操作 |
| --- | --- |
| `1` 至 `8`、`Tab` | 切换任务设置、几何部件、载荷与边界条件、载荷工况、材料、目标与指标、求解器、设计更新器 |
| `←` | 返回上一级表单。在模块顶层返回左栏，左栏继续按此键保持当前选择 |
| `↑`、`↓` | 在左栏选择模块并预览表单，或在右栏选择条目 |
| `→`、`Enter` | 从左栏进入右侧表单，或打开当前条目。输入文本时左右键移动光标 |
| `+`、`-`、`[`、`]` | 添加、删除、上移、下移 |
| `F2`、`Esc` | 确认多行输入，取消本次输入或返回上一级 |
| `F3` | 在文件参数上浏览目录，选择几何、材料或 Python 文件 |
| `F4` | 编辑当前条目的 JSON。任务设置页还提供完整的 `.morph` 源码编辑 |
| `U`、`Y` | 撤销、重做 |
| `S`、`A` | 保存、另存为。两项操作均复制任务引用的外部资产 |
| `M` | 进入总览。新任务或修改后的任务经确认保存后进入总览 |
| `Q` | 返回监视页。尚有未保存的修改时，编辑器提示确认 |

“任务设置”页提供“保存”和“另存为”。首次保存时指定 `.morph` 文件名，另存后继续编辑新文件。编辑器将外部脚本、网格和几何或材料初始文件复制到任务文件旁的 `morphopt_assets/`，并以相对路径引用。同名同内容的文件可直接复用，同名但内容不同的文件自动添加序号。迁移任务时，将 `.morph` 与对应的 `morphopt_assets/` 一并复制。内嵌内容保留在任务文件中。

“目标与指标”页汇总内置目标和命名目标。“添加目标”提供参考点位移或转角、工作空间、Python 内联函数和 Python 文件。新增目标默认与当前表达式相加。选择“目标表达式”可修改组合方式或恢复全部相加。“添加指标”用于单独记录参考点响应，目标表达式保持不变。

Python 内联函数提供位移、转角、力、积分点响应和雅可比矩阵等函数模板。选择模板和关联对象后，编辑器显示生成的代码。确认后同步替换该变量的源代码、工况和雅可比列。按 `Esc` 可取消修改。

在源码根目录执行 `morphopt-tui --edit example/03_bending_actuator.morph` 打开弯曲驱动器示例。按 `4` 选择工况、压力载荷及其数值，输入压力并回车。按 `6` 核对参考点、转角分量和目标表达式。按 `A` 另存为新的 `.morph` 文件，按 `M` 进入总览。按 `C` 调用内核检查保存的任务，通过后按 `R` 设置计算参数并启动。

**分析与导出**

在历史页选择迭代步后按 `X`。终端按当前归档提供的模型、工况和组件列出可用操作。有限元结果可导出节点、单元和参考点数据，也可修改载荷参数的 JSON 并按 `F2` 提交复算。Abaqus INP 支持全部工况、指定工况或仅部件网格。设计组件可按类型导出原始文件、STEP、STL、VTP 或体素 OBJ。内核生成的文件写入新目录。任务包含 CAD 部件时，`X` 还提供各部件的 STEP 导出选项。

终端默认持续计算（`--iterations 0`），正整数表示本次新增步数。启动窗口从任务的 `result_folder` 读取输出目录，`--output` 可指定本次运行的目录。

主设备和求解线程使用本机图形界面保存的设置。首次使用时默认一个 CPU 线程。编辑器的「任务设置」可修改主设备，「求解器」可调整线程数并逐个指定设备。新增线程默认使用 CPU，各线程并行处理独立工况组。设备选择在终端会话中生效，任务文件只保存模型定义和输出目录等任务参数。

打开结果目录续算时，终端从运行日志恢复最近一次设备分配。`--device` 可指定主设备，单独使用时求解线程随主设备运行。`--solver-devices cpu,cpu` 指定两个 CPU 求解线程。在启动窗口按 `Esc` 可放弃本次修改。

`--attach` 将会话限定为只读。`--snapshot` 输出一帧 120 列、36 行的终端画面，适合重定向和批处理。`--page` 可选 `task`、`overview`、`history`、`optimizers` 和 `logs`。交互界面至少需要 76 列、22 行。

独立终端程序使用 C++20 和随源码提供的 FTXUI，任务编辑与历史查看支持独立构建。执行检查、计算、复算与模型转换时，终端程序调用同目录的 `morphopt` 内核或 `MORPHOPT_EXECUTABLE` 指定的内核。

```sh
cmake -S . -B build-tui -DMORPHOPT_BUILD_KERNEL=OFF -DMORPHOPT_BUILD_UI=OFF -DMORPHOPT_BUILD_TUI=ON
cmake --build build-tui --config Release --target morphopt-tui
```

## Python 启动器

```text
morphopt.check(task)
morphopt.run(task, *, device, iterations=None, solver_devices=None, output=None)
morphopt.resume(run_dir, *, device, iterations=None, solver_devices=None,
                start_step=None, keep_original=False)
morphopt.open_ui(result_dir=None, *, task=None)
```

以上为调用签名。星号右侧的参数按名称传入。路径接受 `str` 或 `pathlib.Path`，`solver_devices` 接受字符串序列，例如 `["cpu", "cpu"]`。`None` 对应命令行中省略该选项。

| 函数 | 返回值 | 调用行为 |
| --- | --- | --- |
| `check` | `None` | 等待检查结束 |
| `run`、`resume` | `pathlib.Path` | 等待内核结束，返回实际运行目录 |
| `open_ui` | `subprocess.Popen` | 立即返回。空参数打开编辑器，`task` 打开任务，`result_dir` 打开结果。任务与结果入口二选一 |

同步调用的子进程以非零状态码退出时，启动器抛出 `subprocess.CalledProcessError`。窗口调用可通过 `viewer.wait()` 获取退出状态。

## 模型与结果转换

| 命令 | 输入与输出 |
| --- | --- |
| `morphopt step SURFACE OUTPUT.step` | CPGEO 的 `.cpgeo` 或 BSP 的 `.npz` 存档转 STEP 实体。桌面版入口为 `morphopt-ui --worker step SURFACE OUTPUT.step` |
| `morphopt inp MODEL.tfea OUTPUT.inp` | 按模型中的求解定义导出 Abaqus 输入文件 |
| `morphopt inp MODEL.tfea OUTPUT.inp CASE` | 读取同目录中匹配的工况结果，按该工况导出。模型文件名为 `femodel_N.tfea` |
| `morphopt inp MODEL.tfea OUTPUT.inp --parts` | 仅导出部件网格 |
| `morphopt mesh PART.json OUTPUT.tfea` | 按请求中的 `part` 节点和可选的 `geometry` 更新配置生成网格模型 |
| `morphopt preview PART.json OUTPUT.json` | 生成部件预览数据 |
| `morphopt cad-step PART.json OUTPUT.step` | 将 `part` 中的 CAD 特征历史写为 STEP |
| `morphopt analyze REQUEST.json OUTPUT_PREFIX` | 对请求指定的有限元模型执行独立分析 |
| `morphopt sample REQUEST.json OUTPUT.raw` | 对存档数据重新采样，输出可选 `.raw` 或 `.vtp` |

`inp` 的末尾可追加 `--linear`，关闭导出分析步的几何非线性。指定工况时，转换器校验工况名与模型哈希。部件和分析命令使用专用请求文件，完整优化任务由 `check`、`run` 读取。

## 程序定位

| 环境变量 | 作用 |
| --- | --- |
| `MORPHOPT_EXECUTABLE` | 指定桌面程序调用的优化内核路径 |
| `MORPHOPT_PYTHON` | 指定目标回调和脚本检查使用的 Python 解释器 |

独立桌面版的编辑与存档查看使用随附运行库。计算功能依赖优化内核，Python 目标变量另需具备脚本依赖的解释器。
