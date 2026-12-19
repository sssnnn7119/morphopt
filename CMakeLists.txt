cmake_minimum_required(VERSION 3.20)
project(MorphOpt LANGUAGES CXX)

# Also accept the single-header distribution used by a sibling TorchFEA checkout.
find_path(MORPHOPT_JSON_INCLUDE_DIR nlohmann/json.hpp
          HINTS "${CMAKE_CURRENT_SOURCE_DIR}/../torchfea/thirdparty" REQUIRED)
find_package(Python 3.10 REQUIRED COMPONENTS Interpreter Development.Embed)
find_package(pybind11 CONFIG REQUIRED)

set(CMAKE_CXX_VISIBILITY_PRESET hidden)
add_library(morphopt_kernel STATIC
    src/kernel/opt_runner.cpp
    src/kernel/optcore/controller.cpp
    src/kernel/shapeopt/surfaces/control_mesh.cpp
    src/kernel/shapeopt/surfaces/grouped_basis.cpp
    src/kernel/optcore/modelparams/fea/boundary_condition.cpp
    src/kernel/optcore/modelparams/fea/contact.cpp
    src/kernel/optcore/modelparams/fea/couple.cpp
    src/kernel/optcore/modelparams/fea/pressure.cpp
    src/kernel/optcore/modelparams/fea/reference_point.cpp
    src/kernel/optcore/modelparams/feaparams.cpp
    src/kernel/optcore/modelparams/geometry.cpp
    src/kernel/optcore/modelparams/materials/base_material.cpp
    src/kernel/optcore/modelparams/materials/homogeneous_material.cpp
    src/kernel/optcore/modelparams/materialsparams.cpp
    src/kernel/optcore/modelparams/params.cpp
    src/kernel/optcore/modelparams/parts/base_part.cpp
    src/kernel/optcore/objfunc.cpp
    src/kernel/optcore/python_variable.cpp
    src/kernel/optcore/solver.cpp
    src/kernel/optcore/updaters.cpp
    src/kernel/shapeopt/boundary_part.cpp
    src/kernel/shapeopt/barriers.cpp
    src/kernel/optcore/history.cpp
    src/kernel/postprocess/snapshots.cpp
    src/kernel/shapeopt/objectivefuncs/boundarys.cpp
    src/kernel/shapeopt/objectivefuncs/distancesurface.cpp
    src/kernel/shapeopt/objectivefuncs/shapederivative.cpp
    src/kernel/shapeopt/objectivefuncs/surfacefairness.cpp
    src/kernel/shapeopt/strategies.cpp
    src/kernel/shapeopt/surfaces/cpgeo_constraints.cpp
    src/kernel/shapeopt/surfaces/cpgeo_surface.cpp
    src/kernel/shapeopt/update_boundary_part.cpp)
set_target_properties(morphopt_kernel PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_features(morphopt_kernel PUBLIC cxx_std_20)
target_link_libraries(morphopt_kernel PUBLIC pybind11::embed)
target_include_directories(morphopt_kernel PUBLIC src/include)
target_include_directories(morphopt_kernel SYSTEM PUBLIC "${MORPHOPT_JSON_INCLUDE_DIR}")
target_precompile_headers(morphopt_kernel PRIVATE <nlohmann/json.hpp>)

# Load the same ATen and autograd libraries as the embedded TorchFEA interpreter.
execute_process(COMMAND "${Python_EXECUTABLE}" -B -c
    "import torch, pathlib; print(pathlib.Path(torch.__file__).parent); print(int(torch._C._GLIBCXX_USE_CXX11_ABI))"
    OUTPUT_VARIABLE torch_info OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
string(REPLACE "\n" ";" torch_info "${torch_info}")
list(GET torch_info 0 torch_root)
list(GET torch_info 1 torch_abi)
target_compile_definitions(morphopt_kernel PUBLIC _GLIBCXX_USE_CXX11_ABI=${torch_abi})
target_include_directories(morphopt_kernel SYSTEM PUBLIC "${torch_root}/include" "${torch_root}/include/torch/csrc/api/include")
foreach(lib torch_cpu c10)
    find_library(morphopt_${lib} ${lib} PATHS "${torch_root}/lib" NO_DEFAULT_PATH REQUIRED)
    target_link_libraries(morphopt_kernel PRIVATE "${morphopt_${lib}}")
endforeach()

# Keep ATen out of the global symbol scope used by TorchFEA's native linear solver.
add_library(morphopt_runtime SHARED src/cli/main.cpp)
target_link_libraries(morphopt_runtime PRIVATE morphopt_kernel)
set_target_properties(morphopt_runtime PROPERTIES OUTPUT_NAME morphopt)
add_executable(morphopt src/cli/launcher.cpp)
target_compile_features(morphopt PRIVATE cxx_std_20)
target_link_libraries(morphopt PRIVATE Python::Python ${CMAKE_DL_LIBS})
add_dependencies(morphopt morphopt_runtime)
set_target_properties(morphopt morphopt_runtime PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
install(TARGETS morphopt morphopt_runtime RUNTIME DESTINATION bin LIBRARY DESTINATION bin)

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
