cmake_minimum_required(VERSION 3.24)
project(MorphOpt LANGUAGES C CXX)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
include(GNUInstallDirs)

include(cmake/Dependencies.cmake)

# Bundle the optional helper as text. Only custom variables launch an interpreter.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/python/objective.py)
file(READ src/python/objective.py objective_script)
configure_file(src/cli/objective_script.h.in generated/objective_script.h @ONLY)

file(GLOB_RECURSE kernel_sources CONFIGURE_DEPENDS "src/kernel/*.cpp")
add_library(morphopt_kernel STATIC ${kernel_sources})
target_compile_features(morphopt_kernel PUBLIC cxx_std_20)
target_include_directories(morphopt_kernel PUBLIC src/include PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(morphopt_kernel SYSTEM PUBLIC "${PROJECT_SOURCE_DIR}/thirdparty"
    PRIVATE "${MORPHOPT_QHULL_INCLUDE}")
target_precompile_headers(morphopt_kernel PRIVATE <torchfea.hpp> <ATen/ATen.h> <nlohmann/json.hpp>)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND "stdc++" IN_LIST CMAKE_CXX_IMPLICIT_LINK_LIBRARIES)
    # Some LibTorch builds export their own std::filesystem symbols. Resolve
    # those from the compiler's standard library before loading libtorch.so.
    target_link_libraries(morphopt_kernel PUBLIC stdc++)
endif()
target_link_libraries(morphopt_kernel PUBLIC CPGEO::cpp TorchFEA::cpp torch
    "${MORPHOPT_QHULL}" Threads::Threads ${CMAKE_DL_LIBS}
    PRIVATE libzip::zip morphopt_zlib)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND IS_DIRECTORY "${TORCH_INSTALL_PREFIX}/../torch.libs")
    target_link_options(morphopt_kernel PUBLIC "LINKER:-rpath-link,${TORCH_INSTALL_PREFIX}/../torch.libs")
endif()
if(MSVC)
    target_compile_options(morphopt_kernel PUBLIC /utf-8 /bigobj /Zc:__cplusplus /Zc:preprocessor)
    target_compile_definitions(morphopt_kernel PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    target_sources(morphopt_kernel INTERFACE "${PROJECT_SOURCE_DIR}/src/cli/utf8.manifest")
endif()

add_library(morphopt_cli OBJECT src/cli/analysis.cpp src/cli/command.cpp src/cli/preview.cpp src/cli/step.cpp)
target_include_directories(morphopt_cli PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(morphopt_cli PUBLIC morphopt_kernel)

add_executable(morphopt src/cli/main.cpp)
target_link_libraries(morphopt PRIVATE morphopt_cli)
# CMake resolves build-tree dependencies and removes build paths on installation.
install(TARGETS morphopt RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT morphopt)
install(FILES NOTICE.txt DESTINATION share/licenses/morphopt)

option(MORPHOPT_BUILD_UI "Build the native desktop application" ON)
option(MORPHOPT_STATIC_UI "Require the reduced static Qt and VTK SDK for distribution" OFF)
include(CTest)
set(MORPHOPT_TEST_PYTHON "" CACHE FILEPATH "Python with TorchFEA, CPGEO, NumPy and PyVista")
if(MORPHOPT_BUILD_UI)
    add_subdirectory(src/ui)
endif()
add_custom_target(morphopt_package DEPENDS morphopt)
if(MORPHOPT_BUILD_UI)
    add_dependencies(morphopt_package morphopt-ui)
endif()
add_subdirectory(example)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
