# Continuous integration and PyPI releases

[`.github/workflows/release.yml`](workflows/release.yml) builds one universal Python wheel and a source distribution. The wheel is built from the source distribution, then installed and tested on Python 3.12 on all three supported targets:

| System | GitHub runner | Python architecture |
|---|---|---|
| Linux | `ubuntu-24.04` | x64 |
| Windows | `windows-2022` | x64 |
| macOS | `macos-15` | ARM64 |

Each target installs the published native dependencies, runs `pip check`, verifies the installed UI resources and both UI entry points, and runs the complete test suite against the wheel. Linux uses Xvfb and Openbox; Windows uses Mesa; macOS uses its native display. CUDA-only tests skip on hosted runners without a GPU. ARM64 Linux and Windows are outside this matrix.

Pull requests targeting `main` or `develop`, pushes to `main` (including PR merges), merge queues, version tags, and manual runs execute these checks. Direct pushes to `develop` do not start a separate CI run; updates to an open PR still run its PR checks. Protect the release branch with the aggregate **CI** check. A failure or cancellation on any platform blocks publication.

## PyPI setup

Configure the `morphopt` project's [PyPI Trusted Publisher](https://docs.pypi.org/trusted-publishers/adding-a-publisher/) with:

- GitHub owner: `sssnnn7119`
- Repository: `morphopt`
- Workflow filename: `release.yml`
- Environment: `pypi`

Create the matching GitHub Actions environment `pypi`. The publish job uses OIDC with `id-token: write`; no PyPI API token is required. Set environment protection rules in GitHub if release review is desired.

## Release

CI installs dependencies from PyPI, not from neighboring editable checkouts. Publish any required native dependency changes before tagging MorphOpt; an unpublished local fix cannot make the release checks pass.

Update `project.version` in `pyproject.toml`, commit the release, and push a matching tag. For version `4.2.0`:

```bash
git tag v4.2.0
git push origin v4.2.0
```

The tag must match the package version exactly. All three platform tests must pass before the same tested wheel and source distribution are uploaded to PyPI. Ordinary branch pushes and manual runs never publish. PyPI does not allow replacing an existing version; use a new version for a new release.

## 中文说明

流水线覆盖 Linux x64、Windows x64 和 macOS ARM64，均使用 Python 3.12。先构建源码包，再从源码包构建通用 wheel；三个平台安装同一个 wheel，检查依赖、中文和英文资源、UI 入口，并运行完整测试。Linux 使用 Xvfb 和 Openbox 浮动窗口管理器，Windows 使用 Mesa，macOS 使用原生显示。无 GPU 的运行器跳过 CUDA 专项测试，Linux ARM64 和 Windows ARM64 不在当前支持矩阵中。

直接推送 `develop` 不触发独立的 CI。面向 `main` 或 `develop` 的 PR 及其后续更新、合并到 `main`、合并队列、版本标签和手动执行均触发检查。

首次发布前，在 PyPI 的 `morphopt` 项目中配置可信发布者：所有者 `sssnnn7119`、仓库 `morphopt`、工作流 `release.yml`、环境 `pypi`；同时在 GitHub 建立同名环境。认证采用 OIDC，无需保存 PyPI 密钥。

CI 从 PyPI 安装依赖，不使用本机相邻目录的可编辑源码。若依赖库存在尚未发布的修改，应先发布依赖，再发布 MorphOpt。

将 `pyproject.toml` 中的版本更新后，提交并推送对应的 `v版本号` 标签即可发布。标签和包版本必须完全一致，且三个平台全部通过。分支推送、拉取请求和手动执行只验证，不发布。PyPI 的已有版本不能覆盖。
