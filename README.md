# MorphOpt

**English** · [简体中文](README.zh-CN.md)

**Differentiable shape and topology optimization for soft robots** · C++20 · Linux · CPU / CUDA

MorphOpt uses [TorchFEA](https://github.com/sssnnn7119/torchfea) to solve nonlinear static load cases and compute adjoint sensitivities. In the [pneumatic bending actuator](example/03_bending_actuator.morph), the design variables are the control points of the outer wall and the internal cavity. MorphOpt moves them to increase the difference in tip rotation between positive and negative pressure.

[Quick start](#quick-start) · [Python launcher](#python-launcher) · [Build from source](#build-from-source) · [Bending actuator](#optimize-a-bending-actuator) · [Examples](#examples) · [Resume a run](#resume-a-run) · [Documentation](#documentation) · [Citation](#citation)

## Capabilities

| Task | Features | Examples and interfaces |
| --- | --- | --- |
| Optimize a boundary shape | [CPGEO](https://github.com/sssnnn7119/cpgeo) and periodic B-spline surfaces, symmetry, curvature, clearance and envelope constraints | [Shape updater](src/kernel/shapeopt/update_boundary_part.cpp) |
| Optimize material distribution | SIMP with a B-spline density field, material interpolation and a volume fraction constraint | [SIMP](src/kernel/simp/) |
| Compare load cases | Independent and sequential load cases, follower pressure, contact and self-contact, CPU and CUDA workers | [Solver](src/include/optcore/solver.h) |
| Optimize a robot workspace | Load Jacobians and their design derivatives for planar, spatial, rotational and pose workspaces | [Workspace objectives](src/kernel/optcore/workspace.cpp) |
| Define a custom objective | Combine built-in responses with a Python variable or write a differentiable C++ objective | [Python variable](example/03_bending_actuator_python.morph) · [C++ example](example/03_bending_actuator.cpp) |

## Quick start

### Python launcher

The MorphOpt package installs the desktop app (`morphopt-ui`), command line (`morphopt`) and Python launcher together. All three use the same C++ executable. Use Linux, Python 3.12 or newer and a PyTorch 2.9.1 build matching the executable. The system must provide compatible native VTK and reentrant Qhull libraries.

Use `python -m pip install morphopt` for a published release. To run this checkout, prepare the [native dependencies](#build-from-source) and install from the repository root.

```sh
python -m pip install -e .
morphopt-ui example/03_bending_actuator.morph
```

### Desktop app

```sh
morphopt-ui
morphopt-ui example/03_bending_actuator_python.morph
morphopt-ui --result /path/to/run
```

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

`check` validates the task and prints the load groups. `run` prints a timestamped directory after `Result:`. Open `log/views/iteration_000001.vtm` in ParaView to inspect the two displacement fields. Compare the solved geometry with the **updated** shape in `log/params/1.jpg`. The first data row of `log/history_record.csv` records the objective for the solved geometry.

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

This example updates only the control points. The shape updater uses the physical gradient in a local L-BFGS subproblem with symmetry and step limits. It penalizes excessive curvature, insufficient clearance and excursions outside the cylinder. The updated control points in `log/geometry/actuator/Surface-0_iter-1.npz` and `Surface-1_iter-1.npz` define the starting design for step 2.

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

```sh
cmake --build build --target examples -j 4
./build/bending_cpp check
./build/bending_cpp run --device cpu --iterations 1
```

With no arguments, the first four programs use two GPUs and the gripper uses one. The default entry point in `bending_cpp` runs the following code.

```cpp
auto controller = define_task();
controller.m_solver.set_devices({"cuda:0", "cuda:1"});
controller.optimize("cuda:0", 100);
```

The second argument limits this run to 100 outer updates. Omit it for an unlimited run. Rebuild `bending_cpp` after editing the example. Applications with their own `main()` can link directly to the `morphopt_kernel` CMake target.

### Define an objective in Python

Use a Python environment with PyTorch, TorchFEA and NumPy. The TorchFEA Python package on the `develop` branch uses Python 3.12 or newer, PyTorch 2.9.1 and NumPy 2 or newer. The Python launcher uses its own interpreter for callbacks. The standalone executable looks for `python3` on `PATH`. Set `MORPHOPT_PYTHON` to override either default.

```sh
export MORPHOPT_PYTHON="$(command -v python3)"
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

### Get the source

The commands below use three sibling checkouts of the `develop` branches. If you already have them, start in the MorphOpt repository.

```sh
git clone --branch develop https://github.com/sssnnn7119/MorphOpt.git
git clone --branch develop https://github.com/sssnnn7119/torchfea.git
git clone --branch develop https://github.com/sssnnn7119/cpgeo.git
cd MorphOpt
```

### Build the native dependencies and executable

Use Linux, CMake 3.20 or newer, a C compiler and a C++20 compiler with `std::format`. Install the development files for LibTorch, reentrant Qhull and VTK 9.4 or newer. MorphOpt builds and statically links libzip and zlib from [thirdparty/](thirdparty/) for NPZ archives. TorchFEA includes nlohmann/json. The bending example also needs Gmsh 4.15 at runtime and OpenGL support for offscreen rendering. For CUDA, use a CUDA-enabled LibTorch build and a compatible driver.

Set `LIBTORCH_ROOT` to your SDK directory. Build TorchFEA and MorphOpt with the same LibTorch distribution and compatible C++ ABIs.

```sh
export LIBTORCH_ROOT=/opt/libtorch

cmake -S ../cpgeo -B ../cpgeo/build -DCMAKE_BUILD_TYPE=Release
cmake --build ../cpgeo/build --target cpgeo -j 4

cmake -S ../torchfea -B ../torchfea/build/native -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_PREFIX_PATH="$LIBTORCH_ROOT" -DTORCHFEA_BUILD_PYTHON=OFF
cmake --build ../torchfea/build/native -j 4 \
    --target torchfea_kernel torchfea_cad torchfea_sensitivity

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DLIBTORCH_ROOT="$LIBTORCH_ROOT"
cmake --build build --target morphopt -j 4
```

- **Using PyTorch's bundled LibTorch** — In a fresh build, replace `-DCMAKE_PREFIX_PATH="$LIBTORCH_ROOT"` with `-DPython3_EXECUTABLE="$(command -v python3)"` for TorchFEA. For MorphOpt, replace `-DLIBTORCH_ROOT="$LIBTORCH_ROOT"` with `-DMORPHOPT_PREFIX="$(python3 -c 'import sys; print(sys.prefix)')"`. Leave `LIBTORCH_ROOT` unset.
- **Other locations** — Set the CMake variables `TORCHFEA_ROOT`, `TORCHFEA_BUILD`, `CPGEO_ROOT` and `CPGEO_LIBRARY` as needed. Keep the TorchFEA sources available. MorphOpt compiles the topology module from that tree.
- **Runtime libraries** — Set `TORCHFEA_GMSH_LIBRARY` and `PYPARDISO_MKL_RT` to full library paths if needed. TorchFEA can use Eigen SparseLU when MKL PARDISO is unavailable.

### Install the Python launcher from source

Prepare the CPGEO headers and library, TorchFEA sources and static libraries built against PyTorch 2.9.1 as described above. Run `python -m pip install -e .` to build the executable with CMake and install the package in editable mode. To build a single distributable wheel, run the following command from the repository root.

```sh
python -m pip wheel --no-deps --wheel-dir dist .
```

Install the wheel with `python -m pip install ./dist/morphopt-*.whl` on a compatible Linux system. If PyTorch 2.9.1, CMake and setuptools 70.1 or newer are already available locally, you can reuse an existing executable with its current library search paths.

```sh
MORPHOPT_EXECUTABLE="$PWD/build/morphopt" python -m pip install --no-build-isolation -e .
```

At runtime, set `MORPHOPT_EXECUTABLE` to the absolute path of a native executable to override the packaged copy.

## Tests

[Unit tests](tests/unit/) mirror [src/kernel/](src/kernel/). [Integration tests](tests/morphopt/) cover task validation, gradients, optimization and restart.

```sh
cmake --build build -j 4
ctest --test-dir build -L unit --output-on-failure
ctest --test-dir build -L morphopt -LE ral --output-on-failure
python -m pytest tests/python tests/ui
```

To include Python callbacks and archive checks, install CPGEO and PyVista in the Python environment described above. The full-resolution tests use the five tasks in [example/](example/) by default. To test another set of files with the same names, pass `-DMORPHOPT_TASK_DIR=/path/to/optimization` when configuring CMake.

```sh
cmake -S . -B build -DMORPHOPT_TEST_PYTHON="$(command -v python3)"
cmake --build build -j 4
ctest --test-dir build -L morphopt -j 4 --output-on-failure
```

The `ral` tests run one full-resolution CPU update for extension, twist, bending, a three-input workspace and a gripper. The gripper also resumes for a second step. Results remain in `build/tests/morphopt/outputs/`.

## Documentation

[Kernel and task definitions](docs/cpp-migration.md) · [Design sensitivities](docs/cpp-migration.md#端到端设计灵敏度) · [Result files](docs/cpp-migration.md#结果目录) · [Coding conventions](docs/coding-rules.md) (Chinese)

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
