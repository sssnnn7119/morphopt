# Continuous integration and releases

[release.yml](workflows/release.yml) builds a source distribution, then builds a native wheel from that archive on each platform. All jobs use Python 3.12 and CPU PyTorch 2.9.1.

| Target | Runner | Toolchain |
|---|---|---|
| Linux x64 | ubuntu-24.04 | GCC 14, auditwheel targeting manylinux_2_39 |
| Windows x64 | windows-2022 | MSVC, Ninja |
| macOS arm64 | macos-15 | Apple Clang, static Qt/VTK SDK target 14.0, MorphOpt target 15.0 |

Pull requests to `main` or `develop`, merge queues, pushes to `main`, version tags and manual runs trigger validation. Protect the release branch with the aggregate **CI** check.

Each platform builds and tests three executables, `morphopt`, `morphopt-ui` and `morphopt-tui`. The installed-wheel test checks their native dependencies, opens the bending task with a Python objective, runs a small CPU optimization and opens its result directory at iteration 1. Both desktop checks use `--check` and the Qt offscreen platform. CI installs PyVista only after testing the Python launchers and native desktop. Integration tests use it to read the VTK snapshots independently. CTest also covers the native unit tests, all five example definitions, Python objectives, sensitivities and archive recovery. Full-resolution optimizations remain available locally.

The desktop statically links the reduced Qt and VTK builds from [BuildDesktopSDK.cmake](../cmake/BuildDesktopSDK.cmake). On a cache miss, CI builds them in a temporary folder and removes the intermediate objects before installing PyTorch. It caches only `build/desktop-sdk/install`, keyed by runner OS, CPU architecture, desktop SDK scripts and the [VTK component list](../cmake/DesktopVTK.cmake). The SDK builds those components and their dependencies with MPI, language wrappers and the optional loguru backend disabled. The portability check verifies CAD preview and STEP export and rejects PETSc initialization errors. The standalone desktop and wheel share the Ninja build tree in `build/ci`. Enabling the kernel reuses the compiled desktop objects. Both builds use `MORPHOPT_UI_SDK` with `MORPHOPT_STATIC_UI=ON`. On Windows, Qt and VTK link the same static FreeType library to keep the Qt offscreen plugin available and avoid duplicate symbols. The Linux build uses Wayland, XCB, XKB, font and OpenGL development packages for display and ICU for file name sorting.

Local builds and CI install the SDK wheels pinned in [pyproject.toml](../pyproject.toml). [CMake](../cmake/Dependencies.cmake) links the CLI against the shared libraries in those packages. The solver uses external TorchFEA, CPGEO and LibTorch packages. The desktop carries its own CPGEO and Gmsh libraries. The installed-wheel check verifies the imports and runs the packaged CLI. Publish the matching SDK wheels on all three platforms before releasing MorphOpt.

The [standalone build](../scripts/ci/desktop.py) runs before PyTorch is installed. It builds with `MORPHOPT_BUILD_KERNEL=OFF`, runs the desktop tests, then checks the installed program in an isolated directory with its native CPGEO and Gmsh libraries. The [portability check](../scripts/ci/portable.py) relocates the installed desktop from both distributions, omits the solver, clears search paths and tests task loading, CAD meshing, surface sampling and STEP solid export from a native `.cpgeo` model. After the platform tests pass, the `distribution-<platform>` artifact contains both the tested wheel and the standalone desktop archive. The publishing job selects wheels from the platform bundles and the source archive from `distribution-source`.

## GitHub Release assets

Push a tag matching `v<project.version>`. After the three platform tests pass, the workflow attaches the three wheels and three standalone UI archives to the matching GitHub Release. If the release is already public, the files appear under **Assets**. Otherwise, open the prepared draft in **Releases**, review the notes and choose **Publish release**. Reruns add missing files and preserve existing attachments and release notes.

## PyPI publishing

Configure the [PyPI Trusted Publisher](https://docs.pypi.org/trusted-publishers/adding-a-publisher/) for `sssnnn7119/MorphOpt` with workflow `release.yml` and GitHub environment `pypi`. Only the publishing job receives an OIDC token.

To release MorphOpt, update `project.version` in `pyproject.toml` and push the matching `v<version>` tag to the MorphOpt repository. Once all three platforms pass, the workflow uploads the tested wheels and source archive to [PyPI](https://pypi.org/project/morphopt/). Branch pushes, pull requests and manual runs only validate.

## 中文说明

在安装 PyTorch 之前，[独立版构建脚本](../scripts/ci/desktop.py) 通过 `MORPHOPT_BUILD_KERNEL=OFF` 跳过优化内核，运行桌面测试，再从独立目录验证安装后的程序和随附的 CPGEO、Gmsh 运行库。[便携性测试](../scripts/ci/portable.py) 会分别把独立版和 wheel 中的桌面程序复制到新目录，去掉内核和外部搜索路径，再验证任务加载、CAD 网格生成、曲面采样和 `.cpgeo` 模型的 STEP 实体导出。各平台测试通过后，工作流将该平台的 wheel 和独立桌面压缩包合并上传为 `distribution-<平台>`。PyPI 发布任务从平台包中提取 wheel，从 `distribution-source` 中提取源码包。

工作流从同一份源码包分别构建 Linux x64、Windows x64 和 macOS arm64 的 wheel。每个平台安装自己的 wheel，检查 `morphopt` 和 `morphopt-ui` 的动态依赖。桌面程序通过 `--check` 离屏加载含 Python 目标函数的弯曲任务，再打开一次小规模 CPU 优化的结果目录并核对第 1 步。Python 启动器和原生桌面测试通过后，CI 单独安装 PyVista，供集成测试独立读取并校验 VTK 快照。CTest 还覆盖内核单元测试、五个算例的定义、Python 目标函数、灵敏度和续算。原始网格的完整优化可在本地运行。

桌面程序静态链接精简的 Qt 和 VTK。首次运行时，[BuildDesktopSDK.cmake](../cmake/BuildDesktopSDK.cmake) 在临时目录编译这两个库，随后清理中间产物，再安装 PyTorch。CI 按操作系统、处理器架构、桌面 SDK 构建脚本和 [VTK 模块清单](../cmake/DesktopVTK.cmake) 的内容缓存 `build/desktop-sdk/install`。SDK 仅构建清单中的模块和必要依赖，关闭 MPI、语言绑定和可选的 loguru 日志后端。便携性测试覆盖 CAD 预览与 STEP 导出，出现 PETSc 初始化错误时测试失败。macOS 上，Qt 6.9 的 Cocoa 插件要求桌面 SDK 的部署目标为 14.0 或更低，MorphOpt 仍以 15.0 为部署目标。独立桌面程序与 wheel 共用 `build/ci` 构建目录，启用优化内核时复用已编译的桌面目标文件。两次构建统一使用 `MORPHOPT_UI_SDK` 指向该目录并启用 `MORPHOPT_STATIC_UI=ON`。Windows 上，Qt 和 VTK 共用一份静态 FreeType 库，保留 Qt 离屏插件并避免重复符号。Linux 构建使用 Wayland、XCB、XKB、字体和 OpenGL 开发包，并通过 ICU 支持文件名排序。

本地和 CI 使用 [pyproject.toml](../pyproject.toml) 锁定的 SDK wheel。[CMake](../cmake/Dependencies.cmake) 动态链接这些包中的共享库。内核使用外部 TorchFEA、CPGEO 和 LibTorch，桌面版另行携带 CPGEO 和 Gmsh。安装测试检查动态库依赖并运行打包后的程序。发布 MorphOpt 前应先发布三个平台对应版本的 SDK wheel。

面向 `main` 或 `develop` 的拉取请求、合并队列、推送至 `main`、版本标签和手动运行均触发检查。推送与 `pyproject.toml` 中 `project.version` 匹配的 `v<版本号>` 标签后，三个平台的测试通过时，工作流会并行执行两项任务。

- **GitHub Release** 直接附上三个 wheel 和三个独立桌面压缩包。已有同标签的 Release 时，工作流补齐缺少的附件并保留原有说明。首次创建时，工作流准备好草稿和附件，维护者在 **Releases** 页面确认说明后点击 **Publish release**。
- **PyPI** 接收同一批 wheel 和源码包。GitHub Release 草稿的公开时间由维护者决定。

PyPI 可信发布者使用仓库 `sssnnn7119/MorphOpt`、工作流 `release.yml` 和环境 `pypi`。GitHub 中需配置同名环境。
