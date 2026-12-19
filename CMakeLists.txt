cmake_minimum_required(VERSION 3.20)
project(MorphOpt LANGUAGES CXX)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(TORCHFEA_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../torchfea" CACHE PATH "TorchFEA source directory")
set(TORCHFEA_BUILD "${TORCHFEA_ROOT}/build/native" CACHE PATH "Built TorchFEA kernel, CAD and sensitivity modules")
set(CPGEO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../cpgeo" CACHE PATH "CPGEO SDK or source directory")
set(MORPHOPT_PREFIX "$ENV{CONDA_PREFIX}" CACHE PATH "Optional native runtime prefix")
file(GLOB torch_hints "${MORPHOPT_PREFIX}/lib/python*/site-packages/torch")
find_path(LIBTORCH_ROOT include/ATen/ATen.h HINTS ENV LIBTORCH_ROOT "${MORPHOPT_PREFIX}" ${torch_hints} REQUIRED)
find_path(CPGEO_INCLUDE cpgeo.h HINTS "${CPGEO_ROOT}/include" REQUIRED)
find_library(CPGEO_LIBRARY cpgeo HINTS "${CPGEO_ROOT}/lib" "${CPGEO_ROOT}/build/lib" REQUIRED)
find_path(MORPHOPT_JSON_INCLUDE_DIR nlohmann/json.hpp HINTS "${TORCHFEA_ROOT}/thirdparty" REQUIRED)
find_library(MORPHOPT_ZIP zip REQUIRED)
find_library(MORPHOPT_QHULL qhull_r REQUIRED)
# Locate native shared libraries directly, without VTK's optional wrapper packages.
find_path(VTK_INCLUDE vtkPolyData.h PATH_SUFFIXES vtk vtk-9.6 vtk-9.5 vtk-9.4 REQUIRED)
get_filename_component(vtk_suffix "${VTK_INCLUDE}" NAME)
string(REPLACE "vtk" "" vtk_suffix "${vtk_suffix}")
foreach(module RenderingOpenGL2 RenderingCore IOImage IOXML FiltersCore CommonExecutionModel CommonDataModel CommonCore sys)
    find_library(vtk_${module} NAMES vtk${module}${vtk_suffix} vtk${module} REQUIRED)
    list(APPEND VTK_LIBRARIES "${vtk_${module}}")
endforeach()
find_library(MORPHOPT_GMSH NAMES libgmsh.so.4.15 HINTS "${MORPHOPT_PREFIX}/lib")
find_library(MORPHOPT_MKL NAMES libmkl_rt.so.3 libmkl_rt.so.2 mkl_rt HINTS "${MORPHOPT_PREFIX}/lib")
find_package(Threads REQUIRED)

# Bundle the optional helper as text. Only custom variables launch an interpreter.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/python/objective.py)
file(READ src/python/objective.py objective_script)
configure_file(src/cli/objective_script.h.in generated/objective_script.h @ONLY)

add_library(morphopt_kernel STATIC
    src/kernel/opt_runner.cpp
    src/kernel/optcore/logging.cpp
    src/kernel/shapeopt/surfaces/npz.cpp
    src/kernel/optcore/controller.cpp
    src/kernel/optcore/task_parser.cpp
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

target_compile_features(morphopt_kernel PUBLIC cxx_std_20)
target_include_directories(morphopt_kernel PUBLIC src/include PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(morphopt_kernel SYSTEM PUBLIC "${MORPHOPT_JSON_INCLUDE_DIR}" "${CPGEO_INCLUDE}"
    "${TORCHFEA_ROOT}/src/include" "${TORCHFEA_ROOT}/modules" "${LIBTORCH_ROOT}/include"
    "${LIBTORCH_ROOT}/include/torch/csrc/api/include")
target_include_directories(morphopt_kernel SYSTEM PRIVATE "${VTK_INCLUDE}")
target_precompile_headers(morphopt_kernel PRIVATE <controller.h> <nlohmann/json.hpp>)
foreach(runtime GMSH MKL)
    if(MORPHOPT_${runtime})
        target_compile_definitions(morphopt_kernel PRIVATE MORPHOPT_${runtime}="${MORPHOPT_${runtime}}")
    endif()
endforeach()
target_link_libraries(morphopt_kernel PUBLIC "${CPGEO_LIBRARY}"
    "${TORCHFEA_BUILD}/modules/cad/libtorchfea_cad.a"
    "${TORCHFEA_BUILD}/modules/sensitivity/libtorchfea_sensitivity.a"
    # Keep all element and material registrations needed by the archive reader.
    -Wl,--whole-archive "${TORCHFEA_BUILD}/libtorchfea_kernel.a" -Wl,--no-whole-archive
    "${MORPHOPT_ZIP}" "${MORPHOPT_QHULL}" ${VTK_LIBRARIES} Threads::Threads ${CMAKE_DL_LIBS})
foreach(lib torch_cpu c10 torch_cuda)
    find_library(morphopt_${lib} ${lib} PATHS "${LIBTORCH_ROOT}/lib" NO_DEFAULT_PATH)
    if(morphopt_${lib})
        if(lib STREQUAL torch_cuda)
            # CUDA backends register at load time, even without a direct symbol reference.
            target_link_libraries(morphopt_kernel PUBLIC -Wl,--push-state,--no-as-needed "${morphopt_${lib}}" -Wl,--pop-state)
        else()
            target_link_libraries(morphopt_kernel PUBLIC "${morphopt_${lib}}")
        endif()
    elseif(NOT lib STREQUAL torch_cuda)
        message(FATAL_ERROR "Missing LibTorch library: ${lib}")
    endif()
endforeach()

add_executable(morphopt src/cli/main.cpp)
target_link_libraries(morphopt PRIVATE morphopt_kernel)
set_target_properties(morphopt PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
install(TARGETS morphopt RUNTIME DESTINATION bin)
include(CTest)
add_executable(bending_cpp EXCLUDE_FROM_ALL example/03_bending_actuator.cpp)
target_link_libraries(bending_cpp PRIVATE morphopt_kernel)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
