cmake_minimum_required(VERSION 3.24)
project(MorphOpt LANGUAGES C CXX)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include(GNUInstallDirs)

option(MORPHOPT_BUILD_KERNEL "Build the optimizer and its command line interface" ON)
option(MORPHOPT_BUILD_UI "Build the native desktop application" ON)
option(MORPHOPT_STATIC_UI "Require the reduced static Qt and VTK SDK for distribution" OFF)
option(MORPHOPT_BUILD_TUI "Build the terminal application" ON)
include(CTest)
if(NOT MORPHOPT_BUILD_KERNEL AND NOT MORPHOPT_BUILD_UI AND NOT MORPHOPT_BUILD_TUI)
    message(FATAL_ERROR "Enable a MorphOpt application")
endif()

add_custom_target(morphopt_package)
install(FILES NOTICE.txt DESTINATION share/licenses/morphopt)

# Archive metadata and paths require no numerical or graphical runtime.
set(record_sources
    src/kernel/postprocess/history_table.cpp
    src/kernel/utils/platform.cpp
    src/kernel/utils/validation.cpp)
list(TRANSFORM record_sources PREPEND "${PROJECT_SOURCE_DIR}/")
add_library(morphopt_records STATIC ${record_sources})
target_compile_features(morphopt_records PUBLIC cxx_std_20)
target_include_directories(morphopt_records PUBLIC src/include)
target_include_directories(morphopt_records SYSTEM PUBLIC thirdparty)
if(MSVC)
    target_compile_options(morphopt_records PUBLIC /utf-8 /bigobj /Zc:__cplusplus /Zc:preprocessor)
    target_compile_definitions(morphopt_records PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
endif()
add_subdirectory(src/model)
if(MORPHOPT_BUILD_TUI)
    add_subdirectory(src/tui)
    add_dependencies(morphopt_package morphopt-tui)
endif()
if(NOT MORPHOPT_BUILD_KERNEL AND NOT MORPHOPT_BUILD_UI)
    return()
endif()
include(cmake/Dependencies.cmake)

# Both executables can sample checkpoints and export STEP without linking each other.
set(archive_sources
    src/kernel/postprocess/dataset.cpp
    src/kernel/postprocess/sample.cpp
    src/kernel/postprocess/step_export.cpp
    src/kernel/utils/bsp_basis.cpp
    src/kernel/utils/bsp_solid.cpp
    src/kernel/utils/gmsh.cpp
    src/kernel/utils/npz_reader.cpp
    src/kernel/utils/simp_field.cpp)
list(TRANSFORM archive_sources PREPEND "${PROJECT_SOURCE_DIR}/")
add_library(morphopt_archive STATIC ${archive_sources})
target_compile_features(morphopt_archive PUBLIC cxx_std_20)
target_include_directories(morphopt_archive PUBLIC src/include)
target_include_directories(morphopt_archive SYSTEM PUBLIC thirdparty)
target_link_libraries(morphopt_archive PUBLIC morphopt_records CPGEO::cpp PRIVATE Gmsh::gmsh libzip::zip morphopt_zlib)
if(MSVC)
    target_compile_options(morphopt_archive PRIVATE /utf-8 /bigobj /Zc:__cplusplus /Zc:preprocessor)
    target_compile_definitions(morphopt_archive PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
endif()

if(MORPHOPT_BUILD_KERNEL)
    # Bundle the optional helper as text. Only custom variables launch an interpreter.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/python/objective.py)
    file(READ src/python/objective.py objective_script)
    configure_file(src/cli/objective_script.h.in generated/objective_script.h @ONLY)

    file(GLOB_RECURSE kernel_sources CONFIGURE_DEPENDS "src/kernel/*.cpp")
    list(REMOVE_ITEM kernel_sources ${archive_sources} ${record_sources})
    add_library(morphopt_kernel STATIC ${kernel_sources})
    target_compile_features(morphopt_kernel PUBLIC cxx_std_20)
    target_include_directories(morphopt_kernel PUBLIC src/include PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_include_directories(morphopt_kernel SYSTEM PUBLIC "${PROJECT_SOURCE_DIR}/thirdparty")
    target_precompile_headers(morphopt_kernel PRIVATE <torchfea.hpp> <ATen/ATen.h> <nlohmann/json.hpp>)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND "stdc++" IN_LIST CMAKE_CXX_IMPLICIT_LINK_LIBRARIES)
        # Some LibTorch builds export their own std::filesystem symbols. Resolve
        # those from the compiler's standard library before loading libtorch.so.
        target_link_libraries(morphopt_kernel PUBLIC stdc++)
    endif()
    target_link_libraries(morphopt_kernel PUBLIC morphopt_archive TorchFEA::cpp torch
        Threads::Threads morphopt_model
        PRIVATE Gmsh::gmsh libzip::zip morphopt_zlib)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND IS_DIRECTORY "${TORCH_INSTALL_PREFIX}/../torch.libs")
        target_link_options(morphopt_kernel PUBLIC "LINKER:-rpath-link,${TORCH_INSTALL_PREFIX}/../torch.libs")
    endif()
    if(MSVC)
        target_compile_options(morphopt_kernel PUBLIC /utf-8 /bigobj /Zc:__cplusplus /Zc:preprocessor)
        target_compile_definitions(morphopt_kernel PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
        target_sources(morphopt_kernel INTERFACE "${PROJECT_SOURCE_DIR}/src/utf8.manifest")
    endif()

    add_library(morphopt_cli OBJECT src/cli/analysis.cpp src/cli/command.cpp src/cli/preview.cpp)
    target_include_directories(morphopt_cli PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(morphopt_cli PUBLIC morphopt_kernel ${CMAKE_DL_LIBS})

    add_executable(morphopt src/cli/main.cpp)
    target_link_libraries(morphopt PRIVATE morphopt_cli)
    # CMake resolves build-tree dependencies and removes build paths on installation.
    install(TARGETS morphopt RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT morphopt)
    add_dependencies(morphopt_package morphopt)
    add_subdirectory(example)
    if(BUILD_TESTING)
        set(MORPHOPT_TEST_PYTHON "" CACHE FILEPATH "Python with TorchFEA, CPGEO, NumPy and PyVista")
        # Both kernel and desktop integration tests must use the platform's MKL runtime.
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            set(test_runtime "MKL_THREADING_LAYER=GNU")
        endif()
        add_subdirectory(tests)
    endif()
endif()

if(MORPHOPT_BUILD_UI)
    add_subdirectory(src/gui)
    add_dependencies(morphopt_package morphopt-ui)
endif()
