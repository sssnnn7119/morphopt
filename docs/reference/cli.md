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
