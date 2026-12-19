cmake_minimum_required(VERSION 3.20)
project(MorphOpt LANGUAGES CXX)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
option(MORPHOPT_PYTHON_PACKAGE "Enable the Python launcher and its packaging tests" ON)
set(MORPHOPT_PYTHON_OUTPUT_DIRECTORY "" CACHE PATH "Executable staging directory supplied by setuptools")

set(TORCHFEA_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../torchfea" CACHE PATH "TorchFEA source directory")
set(TORCHFEA_BUILD "${TORCHFEA_ROOT}/build/native" CACHE PATH "Built TorchFEA kernel, CAD and sensitivity modules")
set(CPGEO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../cpgeo" CACHE PATH "CPGEO SDK or source directory")
set(MORPHOPT_PREFIX "$ENV{CONDA_PREFIX}" CACHE PATH "Optional native runtime prefix")
file(GLOB torch_hints "${MORPHOPT_PREFIX}/lib/python*/site-packages/torch")
find_path(LIBTORCH_ROOT include/ATen/ATen.h HINTS ENV LIBTORCH_ROOT "${MORPHOPT_PREFIX}" ${torch_hints} REQUIRED)
find_path(CPGEO_INCLUDE cpgeo.h HINTS "${CPGEO_ROOT}/include" REQUIRED)
find_library(CPGEO_LIBRARY cpgeo HINTS "${CPGEO_ROOT}/lib" "${CPGEO_ROOT}/build/lib" "${CPGEO_ROOT}/python/cpgeo/lib" REQUIRED)
find_path(MORPHOPT_JSON_INCLUDE_DIR nlohmann/json.hpp HINTS "${TORCHFEA_ROOT}/thirdparty" REQUIRED)
find_library(MORPHOPT_ZIP zip REQUIRED)
find_library(MORPHOPT_QHULL qhull_r REQUIRED)
# Locate native shared libraries directly, without VTK's optional wrapper packages.
find_path(VTK_INCLUDE vtkPolyData.h PATH_SUFFIXES vtk vtk-9.6 vtk-9.5 vtk-9.4 REQUIRED)
get_filename_component(vtk_suffix "${VTK_INCLUDE}" NAME)
string(REPLACE "vtk" "" vtk_suffix "${vtk_suffix}")
foreach(module RenderingOpenGL2 RenderingCore IOImage IOGeometry IOXML FiltersGeometry FiltersCore CommonExecutionModel CommonDataModel CommonCore sys)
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

file(GLOB_RECURSE kernel_sources CONFIGURE_DEPENDS "src/kernel/*.cpp")
add_library(morphopt_kernel STATIC ${kernel_sources}
    "${TORCHFEA_ROOT}/modules/topology/weighted_material.cpp"
    "${TORCHFEA_ROOT}/modules/topology/fskew_penalty.cpp")
target_compile_features(morphopt_kernel PUBLIC cxx_std_20)
target_include_directories(morphopt_kernel PUBLIC src/include PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(morphopt_kernel SYSTEM PUBLIC "${MORPHOPT_JSON_INCLUDE_DIR}" "${CPGEO_INCLUDE}"
    "${TORCHFEA_ROOT}/src/include" "${TORCHFEA_ROOT}/modules" "${LIBTORCH_ROOT}/include"
    "${LIBTORCH_ROOT}/include/torch/csrc/api/include")
target_include_directories(morphopt_kernel SYSTEM PRIVATE "${VTK_INCLUDE}")
target_precompile_headers(morphopt_kernel PRIVATE <controller.h> <nlohmann/json.hpp>)
target_link_libraries(morphopt_kernel PUBLIC "${CPGEO_LIBRARY}"
    "${TORCHFEA_BUILD}/modules/cad/libtorchfea_cad.a"
    "${TORCHFEA_BUILD}/modules/sensitivity/libtorchfea_sensitivity.a"
    # Keep all element and material registrations needed by the archive reader.
    -Wl,--whole-archive "${TORCHFEA_BUILD}/libtorchfea_kernel.a"
        -Wl,--no-whole-archive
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

add_library(morphopt_cli OBJECT src/cli/command.cpp)
target_include_directories(morphopt_cli PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(morphopt_cli PUBLIC morphopt_kernel)

add_executable(morphopt src/cli/main.cpp)
target_link_libraries(morphopt PRIVATE morphopt_cli)
if(MORPHOPT_PYTHON_PACKAGE AND MORPHOPT_PYTHON_OUTPUT_DIRECTORY)
    # The launcher supplies editable package paths and optional MKL/Gmsh locations.
    set_target_properties(morphopt PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${MORPHOPT_PYTHON_OUTPUT_DIRECTORY}"
        BUILD_WITH_INSTALL_RPATH TRUE
        INSTALL_RPATH "$ORIGIN/../../torch/lib;$ORIGIN/../../cpgeo/lib")
else()
    foreach(runtime GMSH MKL)
        if(MORPHOPT_${runtime})
            target_compile_definitions(morphopt_kernel PUBLIC MORPHOPT_${runtime}="${MORPHOPT_${runtime}}")
        endif()
    endforeach()
    set_target_properties(morphopt PROPERTIES INSTALL_RPATH_USE_LINK_PATH TRUE)
endif()
install(TARGETS morphopt RUNTIME DESTINATION bin)
include(CTest)
add_executable(bending_cpp EXCLUDE_FROM_ALL example/03_bending_actuator.cpp)
target_link_libraries(bending_cpp PRIVATE morphopt_cli)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
