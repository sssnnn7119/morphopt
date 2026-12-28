# MorphOpt

**English** · [简体中文](README.zh-CN.md)

**Differentiable shape and topology optimization for soft robots** · C++20 · Windows x64 · Linux x64 · macOS arm64

MorphOpt uses [TorchFEA](https://github.com/sssnnn7119/torchfea) to solve nonlinear static load cases and compute adjoint sensitivities. In the [pneumatic bending actuator](example/03_bending_actuator.morph), the design variables are the control points of the outer wall and the internal cavity. MorphOpt moves them to increase the difference in tip rotation between positive and negative pressure.

[Quick start](#quick-start) · [Python launcher](#python-launcher) · [Build from source](#build-from-source) · [Bending actuator](#optimize-a-bending-actuator) · [Examples](#examples) · [Resume a run](#resume-a-run) · [Documentation](#documentation) · [Citation](#citation)

## Capabilities

| Task | Features | Examples and interfaces |
| --- | --- | --- |
| Optimize a boundary shape | [CPGEO](https://github.com/sssnnn7119/cpgeo) and periodic B-spline surfaces, symmetry, curvature, clearance and envelope constraints | [Shape updater](src/kernel/shapeopt/update_boundary_part.cpp) |
| Optimize material distribution | SIMP with a B-spline density field, material interpolation and a volume fraction constraint | [SIMP](src/kernel/simp/) |
| Compare load cases | Independent and sequential load cases, follower pressure, contact and self-contact, CPU and CUDA workers | [Solver](src/include/optcore/solver.h) |
| Optimize a robot workspace | Load Jacobians and their design derivatives for planar, spatial, rotational and pose workspaces | [Workspace objectives](src/kernel/optcore/objectivevars/workspace.cpp) |
| Define a custom objective | Combine built-in responses with a Python variable or write a differentiable C++ objective | [Python variable](example/03_bending_actuator_python.morph) · [C++ example](example/03_bending_actuator.cpp) |

## Quick start

### Standalone desktop

Download the wheel or the standalone desktop from **Assets** on the [Releases page](https://github.com/sssnnn7119/MorphOpt/releases). For development builds, open a successful [GitHub Actions run](https://github.com/sssnnn7119/MorphOpt/actions/workflows/release.yml) and download `distribution-<platform>` from **Artifacts**. Each ZIP contains the tested Python wheel and a standalone `MorphOpt-UI-*` archive for the same platform (`linux-x86_64`, `windows-x86_64` or `macos-arm64`).

For task editing and result inspection, extract the inner desktop archive (`.zip` on Windows, `.tar.gz` on Linux and macOS) and keep its directory structure intact. The standalone desktop runs independently of Python, Torch and CUDA. Launch `MorphOpt/bin/morphopt-ui` (`morphopt-ui.exe` on Windows) and choose a `.morph` file or a run directory. The desktop includes CPGEO, Gmsh, FFmpeg and their runtime libraries. The Python wheel carries the same portable desktop. To move it, copy the complete `morphopt/bin/` and `morphopt/licenses/` directories. You may omit the `morphopt` optimizer executable. Use a compatible OS and architecture with a working display and graphics driver.

You can edit and save tasks with external assets, preview CAD and INP parts, inspect saved displacements and stresses, and export geometry, tables and animations. Python objectives can be edited without executing them. Set `MORPHOPT_PYTHON` to an interpreter for full syntax checks. The standalone editor checks the callback name and supports template insertion without an interpreter.

On a touchscreen, drag one finger to orbit the model. Use two fingers to pan, pinch to zoom around their midpoint, or twist to rotate the view. Double-tap to fit the model. These gestures also work in the animation preview. In the main viewport, press and hold for the context menu. Tap a face in the task editor to select it, or tap the background to clear the selection. In the fly-through window, drag one finger to look around and double-tap to reset the camera.

When exporting iteration history, choose MP4 (H.264) for a solid background or GIF for optional transparency. The complete GIF frame shares 256 palette entries, including one reserved for transparency when enabled. You can choose the color bar font and size and toggle the color bar and axes independently.

The desktop enables optimization, resume and new finite element solves when it finds the `morphopt` engine beside the desktop executable or at `MORPHOPT_EXECUTABLE`. These operations require a configured solver environment. The standard Python installation includes the engine, desktop and terminal applications.

### Python launcher

MorphOpt installs three C++ applications. The terminal application (`morphopt-tui`) works over SSH. The Qt 6 and VTK desktop (`morphopt-ui`) launches the optimization engine (`morphopt`) as a child process for validation, computation and restart. The Python launcher locates the applications and their native dependencies. You can open a window from a terminal or a notebook.

Use Python 3.12 or newer and PyTorch 2.9.1. pip installs `torchfea`, `cpgeo` and `gmsh` automatically. The desktop and optimizer use the bundled Gmsh 4.15.2 runtime by default. CPU execution is available on all three targets. CUDA requires a compatible PyTorch build and driver on Windows or Linux. The standard install includes the native desktop for editing tasks, viewing results and exporting data.

Use `python -m pip install morphopt` for a published release. To run this checkout, prepare the [native dependencies](#build-from-source) and install from the repository root.

```sh
python -m pip install -e .
morphopt-ui example/03_bending_actuator.morph
```

### Terminal monitor

Open `morphopt-tui` in a local or SSH terminal to browse tasks and results. To open a specific task or follow a run in read-only mode, supply the path directly.

```sh
morphopt-tui --new
morphopt-tui --edit example/03_bending_actuator.morph
morphopt-tui --attach /path/to/run
```

Press `N` to create a blank task or `D` to edit the open task. Press `W` for the quick start wizard. The editor groups geometry, loads, load cases, materials, objectives, solver settings and updaters into separate forms. Use `S` to save, `A` to save as a new file and `Q` to return to the monitor. Press `M` to open the overview directly from the editor. New tasks prompt for a file name first. In the monitor, press `1` for the task, `2` for the overview and `R` to configure a run. Both save commands copy external inputs into `morphopt_assets/` beside the `.morph` file and store relative paths. From the monitor, press `X` for the selected iteration's analysis and export tools.

Press `C` to check the task. Press `R` to review the output directory, main device, and device for each solver thread. Enter starts continuous computation by default. Set a positive step count to limit the run. The optimization process runs for the lifetime of the terminal session. Press `S` to interrupt the current iteration immediately. Once the status reads `STOPPED`, press `D` to edit the task or `Q` to quit. Press `R` to resume from the last saved iteration or start again if the first iteration was interrupted. To resume in a new session, open the run directory as a positional argument. Press `E` to switch languages and `?` for shortcuts.

[Terminal preview](docs/guide/terminal.png) · [Terminal sources](src/tui/)

### Desktop app

Use `morphopt-ui` to edit a task or inspect an optimization run.

```sh
morphopt-ui
morphopt-ui example/03_bending_actuator_python.morph
morphopt-ui --result /path/to/run
```

Choose one of the three calls to open an empty editor, a task or a result directory.

```python
import morphopt

morphopt.open_ui()
morphopt.open_ui(task="example/03_bending_actuator.morph")
viewer = morphopt.open_ui(result_dir="/path/to/run")
```

Pass the directory for a single run containing `log/` and `scripts/`. The results page selects the most recent completed iteration. Each call immediately returns a `subprocess.Popen` object. Call `viewer.wait()` to wait for the window to close.

The desktop reads saved `.tfea` models and `.tres` results directly. Changing loads and solving a new equilibrium uses the engine and leaves the original archive intact.

To export a saved surface as a STEP solid, run `morphopt step SURFACE.cpgeo OUTPUT.step` with the engine or `morphopt-ui --worker step SURFACE.cpgeo OUTPUT.step` with the standalone desktop. Both commands accept native CPGEO models (`.cpgeo`) and BSP checkpoints (`.npz`) and run without opening a window.

Use the model tree to edit geometry, materials, loads, solver groups and updates. The source tab shows the current task JSON. In the objective editor, combine reference-point responses with Python variables. Each Python variable has an embedded script or a `.py` file, a function name, the steps it reads and any required Jacobian columns. See the [script example](example/03_bending_actuator_python.morph). Run only trusted scripts.

Choose the main device and solver workers before starting. The observer follows the native result directory, plots history and displays the saved meshes and fields. Resume from a saved iteration with new devices or keep the original as a separate branch. The finite element workspace edits and solves a private copy of a saved model.

### Python and CLI examples

```sh
morphopt check example/03_bending_actuator.morph
morphopt run example/03_bending_actuator.morph --device cpu --iterations 1
```

Use `morphopt` or `python -m morphopt` in place of `./build/morphopt` for any `check`, `run` or `resume` command below. To continue a run from Python, pass the returned directory directly to `resume`.

```python
import morphopt

task = "example/03_bending_actuator.morph"
morphopt.check(task)
run_dir = morphopt.run(task, device="cpu", iterations=1, output="outputs")
branch = morphopt.resume(
    run_dir, device="cpu", solver_devices=["cpu", "cpu"],
    start_step=2, iterations=1, keep_original=True,
)
```

`check` returns `None`. Both `run` and `resume` wait for the executable and return a `pathlib.Path`. Omit `iterations` to run until interrupted or an error occurs. A nonzero exit raises `subprocess.CalledProcessError`.

### Run one optimization step on the CPU

After [building MorphOpt](#build-from-source), run these commands from the repository root. The `morphopt` executable reads a JSON task file with the `.morph` extension. This example requires no Python interpreter.

```sh
./build/morphopt check example/03_bending_actuator.morph
./build/morphopt run example/03_bending_actuator.morph --device cpu --iterations 1
```

`check` validates the task and prints the load groups. `run` prints a timestamped directory after `Result:`. Open the result directory in MorphOpt to inspect the solved geometry and both displacement fields. The kernel writes numerical data under `log/views/` without generating preview images. You can export images from the desktop app or open `iteration_000001.vtm` in ParaView. The first data row of `log/history_record.csv` records the objective for the solved geometry.

### Choose devices and iteration count

The `.morph` file defines the model, load groups, objective and update rules. Choose devices each time you run or resume. This command updates the shape on the first GPU and assigns one TorchFEA worker to each GPU.

```sh
./build/morphopt run example/03_bending_actuator.morph \
    --device cuda:0 --solver-devices cuda:0,cuda:1 --iterations 5
```

| Option | Behavior |
| --- | --- |
| `--device` | Required for `run` and `resume`. Selects the main device for shape and material updates. |
| `--solver-devices` | Comma-separated devices, one per worker. Use `cpu,cpu` for two CPU workers. Defaults to one worker on the main device. |
| `--iterations N` | Executes N outer updates in this invocation. Omit it to continue until interrupted or an error occurs. |
| `--output DIR` | Sets the parent directory for a new run. Defaults to the task's `result_folder`, relative to the working directory. |

## Optimize a bending actuator

### 1. Define two load cases and one objective

The [bending task](example/03_bending_actuator.morph) fixes the base and couples the tip to reference point `RP_1`. The two load cases start from the same unloaded geometry. They apply pressures of +0.06 and −0.06 to the cavity. The `objective_function` block reads the tip rotation about Y in radians from each equilibrium.

```json
{
  "variables": {
    "positive_ry": {
      "type": "displacement",
      "step": "load_case_1",
      "reference_point": "RP_1",
      "component": "ry"
    },
    "negative_ry": {
      "type": "displacement",
      "step": "load_case_2",
      "reference_point": "RP_1",
      "component": "ry"
    }
  },
  "expression": "-positive_ry + negative_ry"
}
```

MorphOpt minimizes the expression. A lower objective means a larger signed difference `positive_ry - negative_ry`. The objective can be negative.

### 2. Compute the gradient and update the shape

After both load cases converge, MorphOpt differentiates the objective with respect to the design variables. For the first step, `log/femodel&results/design_gradient_1.npz` contains three arrays.

| Array | Shape | Derivatives with respect to |
| --- | --- | --- |
| `geometry/actuator` | `[number of control points, 3]` | X, Y and Z coordinates of the control points on both surfaces |
| `feamodel/RP_1` | `[3]` | Initial tip reference point position |
| `materials/material_1` | `[2]` | Neo-Hookean material parameters `mu` and `kappa` |

This example updates only the control points. The shape updater uses the physical gradient in a local L-BFGS subproblem with symmetry and step limits. It penalizes excessive curvature, insufficient clearance and excursions outside the cylinder. The updated control points in `log/geometry/actuator/Surface-0_iter-1.cpgeo` and `Surface-1_iter-1.cpgeo` define the starting design for step 2.

## Examples

Each [example](example/) includes a native task, a task with a Python objective and a standalone C++ definition. Open either `.morph` file in the UI or run it from the command line. To customize the Python objective, edit the corresponding `*_objective.py`. The kernel calls `objective(states)` during sensitivity analysis.

| Example | Objective | Native task | Python objective | C++ source | Build target |
| --- | --- | --- | --- | --- | --- |
| 01 Extension | Maximize the difference in tip displacement along Z | [`.morph`](example/01_extension_actuator.morph) | [`.morph`](example/01_extension_actuator_python.morph) · [`extension_objective.py`](example/extension_objective.py) | [`.cpp`](example/01_extension_actuator.cpp) | `extension_cpp` |
| 02 Twist | Maximize the difference in tip rotation about Z | [`.morph`](example/02_twist_actuator.morph) | [`.morph`](example/02_twist_actuator_python.morph) · [`twist_objective.py`](example/twist_objective.py) | [`.cpp`](example/02_twist_actuator.cpp) | `twist_cpp` |
| 03 Bending | Maximize the difference in tip rotation about Y | [`.morph`](example/03_bending_actuator.morph) | [`.morph`](example/03_bending_actuator_python.morph) · [`bending_objective.py`](example/bending_objective.py) | [`.cpp`](example/03_bending_actuator.cpp) | `bending_cpp` |
| 04 Three-input workspace | Maximize the tip pose workspace over 24 pressure cases | [`.morph`](example/04_workspace3T.morph) | [`.morph`](example/04_workspace3T_python.morph) · [`workspace_objective.py`](example/workspace_objective.py) | [`.cpp`](example/04_workspace3T.cpp) | `workspace3T_cpp` |
| 05 Gripper | Minimize jaw displacement along Y with a 40% volume fraction | [`.morph`](example/05_gripper.morph) | [`.morph`](example/05_gripper_python.morph) · [`gripper_objective.py`](example/gripper_objective.py) | [`.cpp`](example/05_gripper.cpp) | `gripper_cpp` |

The Python workspace objective uses 24 load cases and Jacobian columns for three pressures. If you change the pressure range or quadrature order, update both the sampled cases in the task and the integration weights in the script. Shape optimization uses a small random variation in volume mesh size. Use the same saved equilibrium when comparing gradients.

### Run the C++ examples

Build all five programs with `examples`, or replace it with an individual target such as `bending_cpp`.

Each [C++ example](example/03_bending_actuator.cpp) defines a `ThisController` subclass. Its nested classes define the model, load cases, solver, objective and design updates. Override `objective_function` to change the physical objective or `define_objective` to change a local subproblem. The [extension reference](docs/reference/core.md) describes the registration order and object lifetimes.

```sh
cmake --build build --target examples -j 4
./build/bending_cpp check
./build/bending_cpp run --device cpu --iterations 1
```

With no arguments, the first four programs use two GPUs and the gripper uses one. The default entry point in `bending_cpp` runs the following code.

```cpp
ThisController controller;
controller.m_solver->set_devices({"cuda:0", "cuda:1"});
controller.optimize("cuda:0", 100);
```

The second argument limits this run to 100 outer updates. Omit it for an unlimited run. Rebuild `bending_cpp` after editing the example. Applications with their own `main()` can link directly to the `morphopt_kernel` CMake target.

### Define an objective in Python

The launcher runs callbacks with its own Python interpreter by default. The standalone executable looks for `python3` on Linux and macOS or `python.exe` on Windows. Set `MORPHOPT_PYTHON` to select an interpreter explicitly.

The objective process imports `torchfea`, `torch`, NumPy and any other modules your script uses from the selected environment. Installing MorphOpt with pip provides the standard dependencies. Select the same interpreter in your editor so code completion matches the packages used during optimization.

```sh
export MORPHOPT_PYTHON="$(python -c 'import sys; print(sys.executable)')"
./build/morphopt check example/03_bending_actuator_python.morph
./build/morphopt run example/03_bending_actuator_python.morph --device cpu --iterations 1
```

The [bending task](example/03_bending_actuator_python.morph) declares one Python variable in `params.objective_function`. The expression uses the scalar returned by [bending_objective.py](example/bending_objective.py) directly. The function subtracts the positive-pressure tip rotation from the negative-pressure rotation.

```json
{
  "variables": {
    "objective": {
      "type": "python",
      "function": "objective",
      "steps": ["load_case_1", "load_case_2"],
      "loads": [],
      "file": "bending_objective.py"
    }
  },
  "expression": "objective"
}
```

Each Python variable requires exactly one of `file` or inline `source`. MorphOpt resolves relative paths from the `.morph` directory and reads the script as UTF-8. Set `function` to the name of a top-level function with the signature `fn(states)` or `fn(states, design)`. Return a scalar tensor with its gradient graph intact. MorphOpt reuses a separate Python process across iterations.

Use `steps` to select the states passed to this function. Leave `loads` empty for a displacement or rotation. For a derivative with respect to the Y component of a force, set `"loads": [["force_1", 1]]` and read `states["load_case_1"].jacobian["force_1"][:, 1]`. MorphOpt computes each requested column once per step, even when several variables use it. Each function sees only its declared loads. Matrices keep the original zero-based task indices, with zeros in unselected columns. These zeros are placeholders, so select every column the function uses.

MorphOpt copies the script to `scripts/morphopt_assets/` in the result directory. If you use inline `source`, MorphOpt writes it to a `.py` file there. The archived variable uses `file` in both cases. The archive excludes imported modules, so keep them available in the Python environment.

`check` validates the syntax and function name without running the callback. **Only run or resume trusted tasks.** Python code executes with your user permissions.

## Resume a run

Set `run_dir` to the directory printed by `run`. By default, MorphOpt continues after the last committed row in `log/history_record.csv`. You can change the main device and worker assignments on restart. MorphOpt records the starting step and devices in `log/morphopt.log`.

```sh
run_dir=outputs/03_bending_actuator/03_bending_actuator_TYYYYMMDD_HHMMSS
./build/morphopt resume "$run_dir" --device cpu --solver-devices cpu,cpu --iterations 1
```

> **Recomputing a saved step deletes later results by default.** With `--start-step N`, MorphOpt removes the old results for step N and all subsequent steps in the same directory before recomputing. A failed run cannot restore them. Add `--keep-original` to copy the preceding steps to a new sibling directory and leave the original intact.

Valid starting steps range from 1 to the last committed step plus one. To repeat step 2 from the design saved after step 1 and keep the original run, use the following command.

```sh
./build/morphopt resume "$run_dir" --device cpu --start-step 2 --iterations 1 --keep-original
```

**You can move the entire result directory.** For a `.morph` task, `scripts/MAIN_SCRIPT_FOR_RESTART.morph` uses relative paths into `scripts/morphopt_assets/` for Python scripts, INP meshes (`mesh_file`), STL surfaces (`path_stl`) and STEP models. A CAD `StepImport` can use embedded `data` or a `file` path. The archive uses `file` for both. MorphOpt resolves filename collisions and leaves your original task and files unchanged. Both `resume` and `resume --keep-original` read the archived copies.

When the input specifies an absolute `result_folder`, the archived task uses `outputs/<label>`. The original run still uses your chosen directory.

For a compiled task, use `./build/bending_cpp resume "$run_dir" --device cpu --iterations 1` with the same task definition. Both types of run archive their executable at `scripts/morphopt/morphopt`. Keep the required native libraries available.

## Build from source

### Build the native CLI

Use Git, CMake 3.24 or newer, a C compiler and a C++20 compiler with `std::format`. The following POSIX commands use PyTorch 2.9.1 from your active Python environment. On Windows, use Ninja in an x64 MSVC developer shell. On Apple Silicon, build for arm64.

```sh
git clone --branch develop https://github.com/sssnnn7119/MorphOpt.git
cd MorphOpt
python -m pip install torch==2.9.1 torchfea==2.0.5 cpgeo==2.1.8 gmsh==4.15.2
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DMORPHOPT_BUILD_UI=OFF \
    -DPython3_EXECUTABLE="$(python -c 'import sys; print(sys.executable)')"
cmake --build build --config Release --target morphopt -j 4
```

[CMake](cmake/Dependencies.cmake) discovers the TorchFEA, CPGEO and Gmsh SDKs in the selected Python environment. MorphOpt includes `<torchfea.hpp>` and `<cpgeo.hpp>` and links their shared libraries through `TorchFEA::cpp` and `CPGEO::cpp`. No source checkout or private headers are required for either dependency. Native tasks run without Python, VTK or a display server.

### Use standalone C++ SDKs

Set `TORCHFEA_PREFIX` and `CPGEO_PREFIX` to the CMake installation prefixes. Point `LIBTORCH_ROOT` to a LibTorch SDK matching the TorchFEA build and ABI. Set `GMSH_ROOT` to the Gmsh 4.15.2 SDK prefix containing `include/gmshc.h` and the native library. MorphOpt shares ATen tensors and their autograd history with TorchFEA. Replace the configure step above with the following command.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DMORPHOPT_BUILD_UI=OFF \
    -DCMAKE_PREFIX_PATH="$TORCHFEA_PREFIX;$CPGEO_PREFIX" \
    -DLIBTORCH_ROOT="$LIBTORCH_ROOT" -DGMSH_ROOT="$GMSH_ROOT"
```

To install the CLI, set `INSTALL_PREFIX` to your destination. CMake removes the build-tree RPATH during installation.

```sh
cmake --install build --config Release --component morphopt --prefix "$INSTALL_PREFIX"
```

When running an installed or archived binary directly, expose TorchFEA, CPGEO, Gmsh, LibTorch and their runtime dependencies through `PATH` on Windows, `LD_LIBRARY_PATH` on Linux or `DYLD_LIBRARY_PATH` on macOS. CUDA requires a compatible PyTorch or LibTorch build and driver. CPGEO links Gmsh at startup. To select specific libraries for TorchFEA, set `TORCHFEA_GMSH_LIBRARY` and `PYPARDISO_MKL_RT` to their full file paths. TorchFEA can use Eigen SparseLU when MKL PARDISO is unavailable.

### Build the native desktop

Install Ninja and your platform’s graphics development libraries. Linux needs Wayland, X11, XCB, XKB, ICU, font and OpenGL development packages. See the [release workflow](.github/workflows/release.yml) for the package list. The first static configure downloads, verifies and builds Qt Base, Qt SVG and VTK. Allow about 10 GB for intermediate files.

To create a standalone desktop archive, run the following commands in a Python environment with CPGEO, Gmsh and NumPy installed.

```sh
python -m pip install imageio-ffmpeg==0.6.0
python scripts/ci/desktop.py
```

The script detects the host platform, builds and tests the desktop in `build/desktop-only`, checks that it runs after relocation and writes the archive to `build/standalone-dist/`. It reuses static Qt and VTK from `build/desktop-sdk/install` by default. Set `MORPHOPT_UI_SDK` only if the SDK is elsewhere. Keep the directory structure intact when distributing the archive.

The build copies the FFmpeg executable from the [imageio-ffmpeg wheel](https://pypi.org/project/imageio-ffmpeg/0.6.0/) into `bin/`. You can also supply a standalone FFmpeg with libx264, palettegen and paletteuse via `-DMORPHOPT_FFMPEG_EXECUTABLE=/path/to/ffmpeg` or place it in the desktop SDK's `bin/` directory. The desktop runs FFmpeg directly without Python.

For the desktop alone, point CMake to the CPGEO 2.1.8 SDK prefix and the Gmsh 4.15.2 SDK prefix. Installation places the native libraries alongside the desktop. The optimizer, TorchFEA and LibTorch are omitted.

```sh
cmake -G Ninja -S . -B build-ui -DCMAKE_BUILD_TYPE=Release \
    -DMORPHOPT_BUILD_KERNEL=OFF -DMORPHOPT_STATIC_UI=ON \
    -DCMAKE_PREFIX_PATH=/path/to/cpgeo -DGMSH_ROOT=/path/to/gmsh
cmake --build build-ui --target morphopt-ui -j 4
cmake --install build-ui --prefix ./MorphOpt
./MorphOpt/bin/morphopt-ui
```

If the Gmsh runtime is outside the SDK prefix, set `MORPHOPT_GMSH_LIBRARY` to its full file path during configuration. To build all three applications with the engine dependencies above, use a separate build directory.

```sh
cmake -G Ninja -S . -B build-desktop -DCMAKE_BUILD_TYPE=Release \
    -DMORPHOPT_BUILD_UI=ON -DMORPHOPT_STATIC_UI=ON \
    -DPython3_EXECUTABLE="$(python -c 'import sys; print(sys.executable)')"
cmake --build build-desktop --target morphopt_package -j 4
./build-desktop/morphopt-ui example/03_bending_actuator.morph
```

The source distribution includes the [desktop sources](src/gui/) and [SDK build script](cmake/BuildDesktopSDK.cmake). Reuse a static SDK with `-DMORPHOPT_UI_SDK=/path/to/prefix`. To relink with a modified Qt build, point this option to your rebuilt SDK in a fresh build directory. For development with an existing Qt 6 and Qt-enabled VTK installation, set `-DMORPHOPT_STATIC_UI=OFF` and add their prefixes to `CMAKE_PREFIX_PATH`. Configure the engine's runtime libraries when launching both programs directly.

### Install the Python package from source

From the repository root, run the first command for an editable install or the second to build a wheel.

```sh
python -m pip install -e .
python -m pip wheel --no-deps --wheel-dir dist .
```

Packaging uses the static desktop SDK by default. Set the environment variable `MORPHOPT_UI_SDK` to reuse `build-desktop/desktop-sdk/install` from the preceding build. Set `MORPHOPT_BUILD_DIRECTORY` to choose the CMake build tree. The launcher accepts `MORPHOPT_EXECUTABLE` and `MORPHOPT_UI_EXECUTABLE` to override the engine and desktop paths independently.

For local development before a dependency release, install the matching packages into the same environment. These commands assume sibling checkouts at the versions in [pyproject.toml](pyproject.toml). Disabling build isolation lets MorphOpt use the SDKs just installed.

```sh
python -m pip install "setuptools>=70.1" "cmake>=3.24" ninja wheel torch==2.9.1
python -m pip install --no-build-isolation -e ../cpgeo -e ../torchfea
python -m pip install --no-build-isolation -e .
```

## Tests

[Unit tests](tests/unit/) mirror [src/kernel/](src/kernel/). [Integration tests](tests/morphopt/) cover task validation, gradients, optimization and restart. The [native desktop tests](tests/gui/) cover editing, rendering, archive browsing and process control. For independent checks of saved VTK files, install the test dependency with `python -m pip install "pyvista>=0.47.1"`.

```sh
cmake --build build -j 4
ctest --test-dir build -L unit --output-on-failure
ctest --test-dir build -L morphopt -LE ral --output-on-failure
python -m unittest discover -s tests/python
cmake -S . -B build-desktop -DMORPHOPT_TEST_PYTHON="$(python -c 'import sys; print(sys.executable)')"
cmake --build build-desktop -j 4
ctest --test-dir build-desktop -L desktop --output-on-failure
```

For Python callbacks and archive checks, use the interpreter from your MorphOpt installation. The full-resolution tests use the five tasks in [example/](example/) by default. To test another set of files with the same names, pass `-DMORPHOPT_TASK_DIR=/path/to/optimization` when configuring CMake.

```sh
cmake -S . -B build -DMORPHOPT_TEST_PYTHON="$(python -c 'import sys; print(sys.executable)')"
cmake --build build -j 4
ctest --test-dir build -L morphopt -j 4 --output-on-failure
```

The `ral` tests run one full-resolution CPU update for extension, twist, bending, a three-input workspace and a gripper. The gripper also resumes for a second step. Results remain in `build/tests/morphopt/outputs/`.

## Documentation

[Documentation index](docs/README.md) · [Guide](docs/guide/README.md) · [Reference](docs/reference/README.md) · [Developer documentation](docs/design/README.md) (Chinese)

Developed by Zenan Song

## Citation

If you use MorphOpt in your research, please cite the papers relevant to your work.

### TRO 2023

[Morphological Design for Pneumatic Soft Actuators and Robots With Desired Deformation Behavior](https://doi.org/10.1109/TRO.2023.3323825)<br>
Feifei Chen, Zenan Song, Shitong Chen, Guoying Gu, and Xiangyang Zhu. *IEEE Transactions on Robotics*, **39**(6), 4408–4428 (2023).

<details>
<summary>BibTeX</summary>

```bibtex
@ARTICLE{10296178,
  author  = {Chen, Feifei and Song, Zenan and Chen, Shitong and Gu, Guoying and Zhu, Xiangyang},
  title   = {Morphological Design for Pneumatic Soft Actuators and Robots With Desired Deformation Behavior},
  journal = {IEEE Transactions on Robotics},
  year    = {2023},
  volume  = {39},
  number  = {6},
  pages   = {4408--4428},
  doi     = {10.1109/TRO.2023.3323825}
}
```

</details>

### TRO 2026

[Continuum Jacobian-Based Computational Morphogenesis for Soft Robotic Workspace Optimization](https://doi.org/10.1109/TRO.2026.3716051)<br>
Zenan Song, Feifei Chen, Guoying Gu, and Xiangyang Zhu. *IEEE Transactions on Robotics*, **42**, 3048–3068 (2026).

<details>
<summary>BibTeX</summary>

```bibtex
@ARTICLE{11617347,
  author  = {Song, Zenan and Chen, Feifei and Gu, Guoying and Zhu, Xiangyang},
  title   = {Continuum Jacobian-Based Computational Morphogenesis for Soft Robotic Workspace Optimization},
  journal = {IEEE Transactions on Robotics},
  year    = {2026},
  volume  = {42},
  pages   = {3048--3068},
  doi     = {10.1109/TRO.2026.3716051}
}
```

</details>

### TMECH 2026

[Contact-Aware Soft Robot Design via Differentiable Simulation and Morphological Optimization](https://doi.org/10.1109/TMECH.2026.3692920)<br>
Zenan Song, Guozhen Zhou, and Feifei Chen. *IEEE/ASME Transactions on Mechatronics*, **31**(4), 4576–4584 (2026).

<details>
<summary>BibTeX</summary>

```bibtex
@ARTICLE{11536090,
  author  = {Song, Zenan and Zhou, Guozhen and Chen, Feifei},
  title   = {Contact-Aware Soft Robot Design via Differentiable Simulation and Morphological Optimization},
  journal = {IEEE/ASME Transactions on Mechatronics},
  year    = {2026},
  volume  = {31},
  number  = {4},
  pages   = {4576--4584},
  doi     = {10.1109/TMECH.2026.3692920}
}
```

</details>
