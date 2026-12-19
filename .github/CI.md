# Continuous integration and PyPI releases

[release.yml](workflows/release.yml) builds a source distribution, then builds a native wheel from that archive on each platform. All jobs use Python 3.12 and CPU PyTorch 2.9.1.

| Target | Runner | Toolchain |
|---|---|---|
| Linux x64 | ubuntu-24.04 | GCC 14, auditwheel targeting manylinux_2_39 |
| Windows x64 | windows-2022 | MSVC, Ninja |
| macOS arm64 | macos-15 | Apple Clang, deployment target 15.0 |

Pull requests to `main` or `develop`, merge queues, pushes to `main`, version tags and manual runs trigger validation. Protect the release branch with the aggregate **CI** check.

Each job checks package metadata, CLI and UI entry points, desktop resources and loading the bending task. It runs a CPU optimization and resumes from a checkpoint with the installed wheel. CTest covers the native unit tests, all five example definitions, Python objectives, sensitivities and archive recovery. The full UI suite and full-resolution optimizations remain available locally.

Local builds and CI share [cmake/Dependencies.cmake](../cmake/Dependencies.cmake). On first configure, CMake shallow-clones TorchFEA `v2.0.3` and CPGEO `v2.1.5` from GitHub. To upgrade either dependency, change its `GIT_TAG` and reconfigure. The CLI statically links both libraries and Qhull. The wheel includes private TorchFEA and CPGEO Python bindings and their runtimes for the desktop app, result readers and custom objectives. Only the Python app and result readers use VTK.

## Publishing

Configure the [PyPI Trusted Publisher](https://docs.pypi.org/trusted-publishers/adding-a-publisher/) for `sssnnn7119/MorphOpt` with workflow `release.yml` and GitHub environment `pypi`. Only the publishing job receives an OIDC token.

To release MorphOpt, update `project.version` in `pyproject.toml` and push the matching `v<version>` tag to the MorphOpt repository. Once all three platforms pass, the workflow uploads the tested wheels and source archive to [PyPI](https://pypi.org/project/morphopt/). Branch pushes, pull requests and manual runs only validate.

## 中文说明

工作流从同一份源码包分别构建 Linux x64、Windows x64 和 macOS arm64 的 wheel。每个平台安装自己的 wheel，验证桌面窗口加载任务、命令行、CPU 优化和续算，并运行内核单元测试、五个算例的定义检查及小规模联调测试。完整 UI 测试和原始网格算例可在本地运行。

本地和 CI 共用 [cmake/Dependencies.cmake](../cmake/Dependencies.cmake)。首次配置时，CMake 从 GitHub 浅克隆 TorchFEA `v2.0.3` 和 CPGEO `v2.1.5`。升级依赖时，修改对应的 `GIT_TAG` 并重新配置。命令行程序静态链接两个库和 Qhull。wheel 内置两套私有 Python 绑定及其运行库，供桌面界面、结果读取和自定义目标使用。

面向 `main` 或 `develop` 的拉取请求、合并队列、推送至 `main`、版本标签和手动运行均触发检查。只有推送到 MorphOpt 仓库且与 `pyproject.toml` 中 `project.version` 完全匹配的 `v<版本号>` 标签才会触发发布。三个平台均通过后，同一批 wheel 和源码包才会发布。

PyPI 可信发布者使用仓库 `sssnnn7119/MorphOpt`、工作流 `release.yml` 和环境 `pypi`。GitHub 中需配置同名环境。
