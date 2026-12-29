# MorphOpt 桌面界面逐文件对照

[开发文档](README.md) · [当前界面源码](../../src/gui/) · [界面测试](../../tests/gui/)

2026 年 12 月 21 日对照范围涵盖 Python 4.1 与原生桌面版。旧版文件相对 `src/morphopt/ui`，当前界面文件相对 `src/gui`，共享任务模型文件以 `src/model/` 开头。按职责核对了旧版 120 个 Python 文件，含包入口。下表列出对应的 C++ 实现文件，同名头文件从略。

| 结论 | 文件数 | 判定依据 |
|---|---:|---|
| 对应 | 53 | 可以定位主要功能或交互 |
| 调整 | 54 | 受原生任务、内核、Qt 或 VTK 架构影响，职责或数据格式有变化 |
| 部分 | 8 | 对应功能存在，仍有具体差异 |
| 缺项 | 5 | 未找到旧功能的直接入口，当前文件列给出相关边界 |

统计以旧版文件为单位。一个文件可以对应多个实现。“对应”以主要交互为判定范围。表中结论结合源码、回归用例与运行时检查。

## 界面回归检查

自动测试入口见[测试配置](../../tests/gui/CMakeLists.txt)。在启用桌面程序及 `MORPHOPT_TEST_PYTHON` 的构建目录中，`ctest --test-dir build -L desktop --output-on-failure` 覆盖下列用例。交互验收采用 Linux 虚拟 X11 显示和软件 OpenGL，分别检查中文深色与英文浅色界面。

| 场景 | 核对内容 | 用例 |
|---|---|---|
| 向导与定义 | 修改总长、气腔数和压力通道，核对目标联动、距离矩阵逐格校验和编辑撤销 | `workbench`、`definition` |
| 脚本与引用 | 重命名工况，改变高斯点数量，确认被引用工况保留。删除工况后检查目标定位、更换工况和撤销。检查多行缩进、补全及旧脚本诊断 | `definition`、`loaders`、`workbench` |
| 几何与视口 | 查看同名曲面、剖视及装配标记，验证选中项、图层、漫游退出和相机复位 | `viewport`、`cad`、`assets` |
| 优化过程 | 启动、停止、重新打开及续算，定位历史指标。检查同一迭代重新写入后的几何、图层设置和日志滚动位置 | `launch`、`results` |
| 工况与后处理 | 切换迭代、工况、场量及语言，检查窄栏参数、结果副本和导出设置 | `fea`、`archive`、`exports`、`step_export` |

图形检查使用 `03_bending_actuator` 和 `05_gripper` 的实际计算结果，分别查看指标、日志、设计变量、工况与有限元。场量加载后切换至 `S_Mises`，核对模型与色标位置。打开动画、可更新组件和 Abaqus INP 三个导出页签，核对当前视图与导出设置。另在 1280 像素宽窗口中检查 `04_workspace3T` 和 `05_gripper_python` 的表单。

## 迁移边界

- **原生任务解析器**（`src/kernel/optcore/task_parser.cpp`）不接受旧版自定义 `BasePart` 或 `brep_surface`。CAD 仍可导入和导出 STEP，转为边界部件后得到固定 STL 壳体，无法保留可更新曲面和旧集合元数据。
- **原生目标项**支持参考点位移、转角和工作空间，指标支持参考点位移和转角。旧版 `custom_loss`、`custom` 的正文保留在原条目中，模型树标记迁移位置。当前可将自定义计算写为 Python 目标变量回调，目标变量与原生目标项可共同参与含四则运算、乘方和数学函数的表达式。
- **Python 编辑器**没有全局辅助变量和函数编辑页、类继承及方法重写入口，参数框也不解析旧辅助表达式。工况改名同步修改内嵌脚本中完全匹配的字符串字面量。外部文件和动态拼接的工况名需要单独核对。
- **材料和工况页**采用平铺卡片。SIMP 自动计算范围，偏置约束随厚度调整。普通节点提供三个位移自由度，参考点另有三个转动自由度。
- **只读源码页**显示任务 JSON。导出的 Python 脚本启动原生任务，外部脚本也可单独运行。界面续算依赖原生重启任务。线程设备保存在本机，工况分组随任务保存。

## 启动、工作台与任务运行

| 旧版 Python 文件 | 当前主要文件 | 结论 | 功能与差异 |
|---|---|---|---|
| `__init__.py` | `main.cpp` | 调整 | run_app 入口改为桌面可执行程序 |
| `__main__.py` | `main.cpp` | 调整 | 命令行可打开任务或通过 --result 打开结果目录 |
| `app.py` | `main.cpp` | 对应 | Qt 初始化与滚轮转发，避免滚动面板时改动数值 |
| `application_icon.py` | `main.cpp`、`resources/assets/morphopt.svg` | 对应 | 窗口图标及 Windows 任务栏标识 |
| `mainwindow.py` | `main_window.cpp` | 对应 | 新建、打开、保存、另存和退出沿用系统快捷键。Ctrl+Shift+E 打开算例，F7 检查任务 |
| `workbench.py` | `main_window.cpp`、`widgets/definition_editor.cpp`、`widgets/definition_fields_collection.cpp` | 对应 | 聚焦卡片时模型树跟随选中。输入框和代码页优先执行局部撤销或重做，局部历史用尽后切换到文档历史 |
| `refresh.py` | `main_window.cpp`、`widgets/definition_editor.cpp`、`visualization/viewport.cpp` | 调整 | 通过 Qt 信号、计时器和延迟渲染更新，无独立 RefreshCoordinator |
| `i18n.py` | `main_window.cpp`、`widgets/definition_editor.cpp`、`src/model/definitions.json` | 调整 | 中英文由控件与字段字典提供，未找到独立语言包注册 |
| `launcher.py` | `main_window.cpp`、`application/kernel.cpp`、`application/run_dialog.cpp` | 调整 | launch 支持外部脚本，原生任务由内核执行和续算 |
| `processes.py` | `application/kernel.cpp`、`main_window.cpp` | 调整 | configureJob 和 stopJob 管理桌面子进程 |
| `worker.py` | `main.cpp`、`visualization/cad_worker.cpp`、`postprocess/fea_analysis.cpp`、`postprocess/component_export.cpp` | 调整 | --worker 处理预览、分析及归档导出 |
| `observe_panel.py` | `main_window.cpp`、`postprocess/results_page.cpp`、`postprocess/live_log.cpp` | 对应 | 迭代选择、跟随最新、日志及优化进度 |
| `application/runs.py` | `main_window.cpp`、`application/kernel.cpp`、`application/run_dialog.cpp` | 调整 | 任务启动、输出解析、停止和续算，继续按钮要求原生重启任务 |
| `widgets/run_dialogs.py` | `application/run_dialog.cpp` | 对应 | 续算起点、设备、追加步数、保留原目录与覆盖确认 |
| `widgets/labels.py` | `main_window.cpp` | 对应 | 长路径按宽度省略，点击或回车、空格复制完整结果目录 |
| `widgets/file_dialogs.py` | `widgets/file_dialogs.cpp` | 对应 | 双语文件和目录选择、扩展名、覆盖确认与导航图标 |

## 定义、持久化与编辑历史

| 旧版 Python 文件 | 当前主要文件 | 结论 | 功能与差异 |
|---|---|---|---|
| `application/definitions.py` | `application/definitions.cpp`、`widgets/definition_editor.cpp`、`main_window.cpp` | 调整 | 创建、读取、迁移路径、保存和导出，工作副本保存在 JSON 文档 |
| `application/edit_history.py` | `widgets/definition_editor.cpp`、`widgets/definition_fields_collection.cpp` | 对应 | 连续键入合并为一次编辑，回车或移焦结束合并。保存点和分支保留选择位置 |
| `application/editing.py` | `widgets/definition_editor.cpp`、`application/editor_bindings.cpp`、`src/model/references.cpp` | 部分 | 添加、复制、重排和改名已接入，旧辅助代码及自定义类的命令缺失 |
| `application/editor_routing.py` | `widgets/definition_fields.cpp` | 调整 | editPage 按节点路径与类别选取编辑器 |
| `application/validation.py` | `src/model/validation.cpp`、`src/model/python.cpp`、`widgets/definition_editor.cpp`、`widgets/definition_fields.cpp`、`application/editor_bindings.cpp`、`widgets/python_assist.cpp` | 对应 | 模型树、问题列表和启动检查共用工作空间、载荷引用等诊断。无效输入尚未提交时也会提示 |
| `model/base_nodes.py` | `src/model/document.cpp`、`application/editor_bindings.cpp`、`src/model/definitions.json` | 调整 | node、spec 和 defaults 组合 JSON 节点，类型信息由字段表提供 |
| `model/problem.py` | `src/model/document.cpp`、`src/model/references.cpp`、`widgets/definition_editor.cpp` | 调整 | 文档路径访问、名称引用、集合和曲面索引重排 |
| `model/registry.py` | `src/model/definitions.json`、`application/editor_bindings.cpp` | 调整 | 有序类型字典供菜单、字段与默认值共用 |
| `model/fields.py` | `src/model/definitions.json`、`widgets/definition_fields.cpp` | 调整 | 字段声明、界限、分量标签和说明集中在 JSON |
| `model/loaders.py` | `src/model/import.cpp`、`application/definitions.cpp` | 部分 | 导入器提示无法识别的字段。旧 custom_loss 与 custom 的正文可只读查看，模型检查提示迁移 |
| `model/node_types/structural.py` | `src/model/definitions.json`、`application/editor_bindings.cpp` | 调整 | 模型、几何、实例、工况、材料、求解器及更新器的基础结构 |
| `presentation/edit_history.py` | `widgets/definition_editor.cpp` | 对应 | refreshHistory 生成操作标题、当前及已保存标记 |
| `presentation/labels.py` | `widgets/definition_editor.cpp`、`widgets/definition_fields_collection.cpp` | 对应 | 标题包含模型名、类型、可更新性和选择信息 |
| `presentation/navigation.py` | `widgets/definition_editor.cpp`、`application/editor_bindings.cpp` | 调整 | 用 JSON 路径和临时分组定位树节点，child 转义名称中的斜杠 |
| `widgets/definition_actions.py` | `widgets/definition_editor.cpp`、`widgets/definition_fields_collection.cpp` | 对应 | 模型树菜单与卡片按钮共享新增、移动、删除、转换操作 |
| `widgets/editor_pages.py` | `widgets/definition_fields.cpp` | 调整 | 页面入口合并到 editPage |
| `widgets/model_tree.py` | `widgets/definition_editor.cpp` | 对应 | 树形分组、上下文菜单、错误上溯、提示和选中恢复 |
| `widgets/problems.py` | `main_window.cpp`、`widgets/definition_editor.cpp` | 对应 | 问题按钮显示首条诊断，问题列表可直接定位到具体节点，树节点提示包含原因 |
| `widgets/edit_history.py` | `widgets/definition_editor.cpp` | 对应 | 分支图显示保存点和当前位置。双击或按回车恢复历史版本，撤销与重做提示列出动作和快捷键 |
| `widgets/history_dialogs.py` | `widgets/definition_editor.cpp` | 对应 | historyCapacity 与 setHistoryLimit 处理容量上限 |
| `widgets/controller_editor.py` | `widgets/definition_fields.cpp`、`widgets/definition_editor.cpp` | 调整 | 任务名和结果目录随任务保存，计算设备通过运行偏好管理 |

## 几何、材料、载荷与工况

| 旧版 Python 文件 | 当前主要文件 | 结论 | 功能与差异 |
|---|---|---|---|
| `application/fields.py` | `widgets/definition_fields.cpp`、`application/editor_bindings.cpp` | 对应 | 按实例筛选集合，按对象类别切换罚约束，按本构切换系数 |
| `application/values.py` | `widgets/definition_fields.cpp`、`application/editor_bindings.cpp` | 部分 | 有限数、整数和序列逐项解析，数字框没有旧辅助常量引用 |
| `application/part_mesh.py` | `visualization/scene.cpp`、`visualization/cad_worker.cpp`、`visualization/inp.cpp` | 调整 | 预览按几何类型构造，求解网格由内核生成 |
| `application/part_sets.py` | `src/model/part_sets.cpp`、`widgets/definition_fields_collection.cpp` | 部分 | 根据部件、实例和端盖状态列出集合。INP 单元块优先读取 ELSET，缺省时使用 TYPE。旧 BREP 元数据集合无法恢复 |
| `application/cad.py` | `visualization/cad.cpp`、`visualization/cad_worker.cpp` | 调整 | 历史重放、STEP 导入导出，转换边界部件会生成固定 STL 壳体 |
| `application/load_cases.py` | `src/model/document.cpp`、`src/model/references.cpp`、`widgets/definition_editor_cases.cpp` | 对应 | 重采样保护其他目标、求解分组和内嵌回调引用的工况。改名同步更新显式引用和完全匹配的字符串字面量 |
| `model/node_types/parts.py` | `src/model/definitions.json`、`widgets/definition_fields_collection.cpp` | 部分 | 支持边界、偏置边界、箱体、CAD 和 INP 部件。原生解析器不接受旧自定义 BasePart 类型 |
| `model/node_types/cad.py` | `src/model/definitions.json`、`visualization/cad_worker.cpp` | 对应 | 六种基本体、三种布尔、四种变换及 STEP，按剩余特征筛选输入 |
| `model/node_types/surfaces.py` | `src/model/definitions.json`、`visualization/scene.cpp` | 部分 | 支持 BSP 圆柱、CPGEO 圆柱和球面、固定 STL。原生解析器不接受 brep_surface |
| `model/node_types/loads.py` | `src/model/definitions.json`、`widgets/definition_fields.cpp` | 调整 | 15 种载荷和边界组件，普通节点按内核只列三个位移，参考点列六项 |
| `model/material_models.py` | `src/model/definitions.json`、`application/editor_bindings.cpp` | 调整 | 八种模型的系数表固定在 material_parameters |
| `model/node_types/materials.py` | `src/model/definitions.json`、`widgets/definition_fields.cpp`、`widgets/definition_editor.cpp` | 对应 | 均质、SIMP、自动设计域、单元集和 Ogden 系数配对 |
| `widgets/collection_controls.py` | `widgets/definition_editor.cpp`、`widgets/definition_fields_collection.cpp` | 对应 | 卡片支持新增、移动和删除。删除最后一个材料或实例时，模型树标记缺失项。撤销时一并恢复引用 |
| `widgets/definition_manager.py` | `widgets/definition_fields_collection.cpp` | 调整 | 部件按树选择，材料、载荷和工况平铺卡片 |
| `widgets/editor.py` | `widgets/definition_fields.cpp`、`widgets/definition_fields_collection.cpp`、`src/model/references.cpp` | 对应 | 按实例筛选集合，曲面重排时同步更新引用。删除目标时仅清除受影响的载荷或接触一侧 |
| `widgets/param_form.py` | `widgets/definition_fields.cpp` | 部分 | 参数名提示、文件浏览、数值、下拉及自由度选择，没有旧版通用代码编辑入口 |
| `widgets/sequence_input.py` | `widgets/definition_fields.cpp` | 部分 | 固定分量、补齐缺项、变长项增删与焦点恢复，不支持整组引用辅助常量 |
| `widgets/part_set_list.py` | `widgets/definition_fields_collection.cpp`、`widgets/definition_fields.cpp`、`visualization/viewport.cpp` | 对应 | 表单刷新时按部件、集合类型和名称恢复选中项。集合失效时清除视口高亮，同名节点集与表面集分开匹配 |
| `widgets/load_cases.py` | `widgets/definition_fields_collection.cpp`、`widgets/definition_editor.cpp` | 对应 | 按组件分量编辑工况，支持跳到工作空间目标及稀疏载荷补默认值 |
| `widgets/case_deletion.py` | `widgets/case_deletion.cpp`、`widgets/definition_editor_cases.cpp` | 对应 | 保留、联删与取消三种分支，清理前可查看未引用工况清单 |
| `widgets/asset_browser.py` | `widgets/definition_assets.cpp`、`application/definitions.cpp` | 对应 | 资产引用、路径、刷新、脚本文本与几何预览 |
| `visualization/assets.py` | `widgets/definition_assets.cpp`、`visualization/scene.cpp` | 对应 | 按文件本地坐标预览几何，显示点数和面片数量 |

## 快速开始、求解与优化

| 旧版 Python 文件 | 当前主要文件 | 结论 | 功能与差异 |
|---|---|---|---|
| `application/quickstart.py` | `src/model/quickstart.cpp`、`widgets/definition_quickstart.cpp` | 调整 | quick_document 生成可继续编辑的任务，混合接触目标可生成 Python 变量 |
| `model/chamberlayout.py` | `src/model/quickstart.cpp` | 对应 | cavity_layout 生成串联层、并联气腔和压力通道 |
| `widgets/quickstart.py` | `widgets/definition_quickstart.cpp` | 对应 | 分层编辑、总长缩放和初始设计预览。气腔数暂时无效时保留通道，工作空间按维度限制并补齐驱动选择 |
| `application/devices.py` | `application/editor_bindings.cpp` | 调整 | devices 动态探测可用 CUDA 设备，CPU 可独立选用 |
| `widgets/solver_editor.py` | `widgets/definition_optimization.cpp` | 调整 | 线程数限 1 至 4096，输入无效时禁用设备分配并保留原值。设备保存在本机，工况分组和顺序随任务保存 |
| `model/configuration.py` | `src/model/updaters.cpp`、`widgets/definition_optimization.cpp` | 调整 | updaterDefaults、updaterItem 和目标菜单提供初始结构 |
| `model/node_types/objectives.py` | `src/model/definitions.json`、`widgets/definition_optimization_updater.cpp` | 对应 | 形状导数、灵敏度及二次目标等五类更新器目标 |
| `model/node_types/penalties.py` | `src/model/definitions.json`、`widgets/definition_optimization_updater.cpp` | 对应 | 十类约束，偏置厚度联动和体积分数单元集继承 |
| `model/node_types/symmetry.py` | `src/model/definitions.json`、`widgets/definition_optimization_updater.cpp` | 对应 | 九种 BSP 与 CPGEO 对称约束或关联关系 |
| `model/strategies.py` | `src/model/definitions.json`、`widgets/definition_optimization_updater.cpp` | 对应 | 固定、灵敏度、自适应三种更新策略，按目标类型筛选 |
| `application/updaters.py` | `src/model/updaters.cpp`、`src/model/references.cpp`、`widgets/definition_optimization_updater.cpp` | 对应 | 切换部件、矩阵维数、曲面重排和约束适配 |
| `widgets/updater_editor.py` | `widgets/definition_optimization_updater.cpp`、`widgets/definition_fields.cpp` | 调整 | 分区编辑、独立优化器、矩阵弹窗，偏置约束随部件调整 |
| `widgets/objective_editor.py` | `widgets/definition_optimization.cpp`、`widgets/definition_optimization_python.cpp` | 调整 | 原生目标和 Python 变量可组合为数学表达式，观测指标单独记录，旧类方法式目标需迁移 |
| `widgets/workspace_objective.py` | `src/model/workspace.cpp`、`widgets/definition_optimization_workspace.cpp`、`application/editor_bindings.cpp`、`widgets/definition_editor.cpp` | 对应 | 四类工作空间共用输入和工况校验。切换参考点保留手调幅值及已清空的引用，改变输入、阶数或维度时重新采样 |

## Python 扩展与任务导出

| 旧版 Python 文件 | 当前主要文件 | 结论 | 功能与差异 |
|---|---|---|---|
| `application/completion.py` | `widgets/definition_optimization_python.cpp` | 调整 | 按当前工况、载荷和参考点补全，支持 gc 和 jacobian 分量的张量成员。旧自定义类曲面约束方法没有对应编辑位置 |
| `application/expressions.py` | `widgets/definition_fields.cpp` | 缺项 | 未找到按旧辅助变量和函数求值的预览入口 |
| `model/node_types/custom_code.py` | `src/model/import.cpp` | 缺项 | 未找到辅助变量、辅助函数、自定义类和重写方法对应的可编辑节点 |
| `codegen/assets.py` | `application/definitions.cpp` | 对应 | 收集 INP、STL、STEP 与 Python 文件，处理内嵌数据、同名冲突和相对路径 |
| `codegen/custom_classes.py` | `src/model/import.cpp` | 缺项 | 未找到框架类目录、方法签名发现和自定义子类生成 |
| `codegen/generator.py` | `application/definitions.cpp`、`main_window.cpp` | 调整 | taskSource 展开任务，exportScript 导出启动脚本、任务及资产 |
| `codegen/snippets.py` | `src/model/definitions.json`、`widgets/definition_optimization_python.cpp` | 调整 | 12 个模板面向目标回调，按当前模型填充参数和依赖 |
| `codegen/workspace.py` | `application/editor_bindings.cpp`、`src/model/quickstart.cpp` | 调整 | 常规工作空间积分由原生内核计算，界面负责生成边界采样工况 |
| `widgets/codeeditor.py` | `widgets/definition_optimization_python.cpp` | 对应 | 支持语法高亮、Ctrl+Space 补全、成员插入、冒号后自动缩进和多行 Tab、Shift+Tab。移动光标和撤销不会触发补全 |
| `widgets/custom_classes.py` | `widgets/definition_optimization_python.cpp` | 缺项 | 只有目标回调编辑器，未找到类选择、继承、成员排序或方法重写页 |
| `widgets/helper_editor.py` | `widgets/definition_optimization_python.cpp` | 缺项 | 未找到独立的全局辅助代码、函数和变量编辑页 |
| `widgets/source_view.py` | `widgets/definition_assets.cpp`、`application/definitions.cpp` | 调整 | 只读页显示解析后的任务 JSON，并保留滚动位置 |
| `widgets/template_insert_dialog.py` | `widgets/definition_optimization_python.cpp` | 对应 | insertSnippet 选择工况、节点集、参考点与分量并校验组合 |

## 预览、有限元与结果

| 旧版 Python 文件 | 当前主要文件 | 结论 | 功能与差异 |
|---|---|---|---|
| `visualization/geometry.py` | `visualization/scene.cpp`、`visualization/solid.cpp`、`visualization/inp.cpp`、`visualization/cad.cpp` | 调整 | 部件和实例位姿、外表面、集合及材料设计域由 VTK 场景构建 |
| `visualization/loads.py` | `visualization/scene.cpp`、`visualization/viewport.cpp` | 对应 | addLoads 构造载荷、力矩、弹簧、关节、耦合和边界标记 |
| `visualization/rendering.py` | `visualization/viewport.cpp`、`visualization/settings.cpp` | 调整 | 原生 VTK 管理相机适配、方向轴、光照和投影 |
| `visualization/scene.py` | `visualization/scene.cpp` | 调整 | 定义、资产和结果使用统一场景及图层数据 |
| `widgets/preview_renderer.py` | `visualization/viewport.cpp`、`visualization/scene.cpp` | 对应 | 剖切和刷新保留集合高亮，切换装配后清除局部选择。载荷目标缺失时跳过标记 |
| `widgets/viewer.py` | `visualization/viewport.cpp`、`main_window.cpp` | 对应 | 部件、装配与工况切换。拾取面时按所属部件定位模型树，点击空白处清除选择 |
| `widgets/viewport.py` | `visualization/viewport.cpp` | 对应 | Home 适应窗口，方向键旋转，加减键缩放。漫游中 R 复位、Esc 退出，窗口失焦时停止移动 |
| `widgets/scene_layers.py` | `visualization/viewport.cpp`、`widgets/analysis_page.cpp` | 对应 | 图层开关、颜色、透明度和轮廓可调。预设按部件或材料区分，播放中保留选中图层 |
| `application/finite_element.py` | `widgets/analysis_page.cpp`、`widgets/analysis_export.cpp`、`postprocess/fea_archive.cpp` | 调整 | 按迭代维护独立分析副本，读取原生模型与解并导出 |
| `widgets/finite_element.py` | `widgets/analysis_page.cpp`、`widgets/analysis_export.cpp`、`postprocess/fea_analysis.cpp` | 对应 | 编辑载荷、求解、停止、变形对比和导出。窄栏按载荷信息和参数值分列，接触及弹簧参数分量有独立名称。切换语言保留场量和日志，无数据的迭代清空上次参数 |
| `presentation/result_fields.py` | `widgets/analysis_page.cpp`、`widgets/analysis_export.cpp`、`postprocess/fea_fields.cpp` | 调整 | 字段标题、插值、应力应变等数值处理和导出选项分开 |
| `application/results.py` | `postprocess/results_page.cpp`、`postprocess/live_log.cpp`、`visualization/scene.cpp` | 调整 | 从迭代记录、VTM 视图和原生归档读取组件、工况和日志 |
| `presentation/history.py` | `postprocess/history.cpp`、`postprocess/history_plot.cpp` | 对应 | 展开嵌套指标供表格、曲线和 CSV 使用。数字外观的文本标识保留为文本 |
| `widgets/observation_pages.py` | `postprocess/results_page.cpp`、`postprocess/history_plot.cpp`、`postprocess/live_log.cpp` | 对应 | 指标表与曲线双向定位迭代，日志列表刷新保留所选文件。设计与工况视图共用迭代选择 |
| `widgets/history_export.py` | `postprocess/history_export.cpp`、`postprocess/animation.cpp`、`postprocess/component_export.cpp`、`postprocess/inp_export.cpp` | 调整 | 动画预览及 MP4、GIF、组件和 Abaqus INP 导出。按类别和名称区分同名几何与材料。切换页签时保留组件、材料格式和工况选择 |

## 字体、主题与图形设置

| 旧版 Python 文件 | 当前主要文件 | 结论 | 功能与差异 |
|---|---|---|---|
| `theme/fonts.py` | `theme/fonts.cpp`、`postprocess/history_plot.cpp` | 对应 | 界面、树、标题、代码、图表五类字体与中文字体回退 |
| `theme/manager.py` | `main_window.cpp` | 调整 | 浅深主题通过应用样式和偏好切换，未找到运行时注册第三方主题接口 |
| `theme/palette.py` | `theme/colors.json`、`theme/desktop.qss` | 调整 | 颜色、布局和控件样式分散在资源与控件实现 |
| `theme/stylesheet.py` | `theme/desktop.qss`、`main_window.cpp` | 调整 | applyTheme 载入统一样式表并替换颜色 |
| `theme/themes/dark.py` | `theme/colors.json`、`theme/desktop.qss` | 对应 | 深色主题 |
| `theme/themes/light.py` | `theme/colors.json`、`theme/desktop.qss` | 对应 | 浅色主题 |
| `theme/visualization.py` | `visualization/settings.cpp`、`visualization/viewport.cpp` | 对应 | 投影、光照强度、材质与平滑选项持久化 |
| `widgets/font_settings.py` | `theme/fonts.cpp` | 对应 | 分角色预览、应用、恢复当前项和全部恢复 |
| `widgets/visualization_settings.py` | `visualization/settings.cpp` | 对应 | 三维设置预览、应用和取消 |

## 包入口与聚合导出

| 旧版 Python 文件 | 当前主要文件 | 结论 | 功能与差异 |
|---|---|---|---|
| `application/__init__.py` | `application/definitions.h`、`application/kernel.h` | 调整 | 服务通过头文件声明 |
| `codegen/__init__.py` | `application/definitions.h` | 调整 | 任务和资产导出接口 |
| `model/__init__.py` | `src/model/document.h`、`src/model/task_io.h` | 调整 | 文档和导入接口 |
| `model/node_types/__init__.py` | `src/model/definitions.json` | 调整 | 按节点类别组织字段 |
| `presentation/__init__.py` | `widgets/definition_editor.h`、`postprocess/history.h` | 调整 | 显示策略分别归入编辑器和历史模块 |
| `theme/__init__.py` | `main_window.cpp` | 调整 | 内置主题切换，未找到 register_theme 扩展接口 |
| `theme/styles/__init__.py` | `theme/desktop.qss` | 调整 | 样式表资源合并 |
| `theme/themes/__init__.py` | `theme/colors.json` | 调整 | 内置主题颜色集中存放 |
| `visualization/__init__.py` | `visualization/scene.h`、`visualization/viewport.h` | 调整 | 场景和视口接口 |
| `widgets/__init__.py` | `widgets/definition_editor.h`、`widgets/analysis_page.h` | 调整 | 控件通过头文件提供 |
