cmake_minimum_required(VERSION 3.24)
project(MorphOpt LANGUAGES C CXX)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
option(MORPHOPT_PYTHON_PACKAGE "Build the Python UI and objective bindings" OFF)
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
target_include_directories(morphopt_kernel SYSTEM PUBLIC "${torchfea_SOURCE_DIR}/thirdparty"
    PRIVATE "${MORPHOPT_QHULL_INCLUDE}")
target_precompile_headers(morphopt_kernel PRIVATE <controller.h> <nlohmann/json.hpp>)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND "stdc++" IN_LIST CMAKE_CXX_IMPLICIT_LINK_LIBRARIES)
    # Some LibTorch builds export their own std::filesystem symbols. Resolve
    # those from the compiler's standard library before loading libtorch.so.
    target_link_libraries(morphopt_kernel PUBLIC stdc++)
    if(TARGET torchfea_capi)
        target_link_libraries(torchfea_capi PRIVATE stdc++)
    endif()
endif()
target_link_libraries(morphopt_kernel PUBLIC cpgeo_static torchfea_cad torchfea_sensitivity torchfea_topology
    "${MORPHOPT_QHULL}" Threads::Threads ${CMAKE_DL_LIBS}
    PRIVATE libzip::zip torchfea_zlib)
if(MSVC)
    target_compile_options(morphopt_kernel PUBLIC /utf-8 /bigobj /Zc:__cplusplus /Zc:preprocessor)
    target_compile_definitions(morphopt_kernel PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
    target_sources(morphopt_kernel INTERFACE "${PROJECT_SOURCE_DIR}/src/cli/utf8.manifest")
endif()

add_library(morphopt_cli OBJECT src/cli/command.cpp)
target_include_directories(morphopt_cli PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(morphopt_cli PUBLIC morphopt_kernel)

add_executable(morphopt src/cli/main.cpp)
target_link_libraries(morphopt PRIVATE morphopt_cli)
# CMake resolves build-tree dependencies and removes build paths on installation.
install(TARGETS morphopt RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT morphopt)
install(FILES NOTICE.txt DESTINATION share/licenses/morphopt)

if(MORPHOPT_PYTHON_PACKAGE)
    # Only the desktop application, result readers and Python callbacks use ctypes.
    # The native CLI always links the two kernels statically.
    add_library(cpgeo_python SHARED "${cpgeo_SOURCE_DIR}/src/cpgeo.cpp")
    target_link_libraries(cpgeo_python PRIVATE cpgeo_kernel)
    target_compile_definitions(cpgeo_python PRIVATE CPGEO_BUILDING_LIBRARY)
    set_target_properties(cpgeo_python PROPERTIES OUTPUT_NAME cpgeo CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN YES)
    add_custom_target(morphopt_python ALL DEPENDS morphopt torchfea_capi cpgeo_python)
    foreach(name IN ITEMS torchfea cpgeo)
        install(DIRECTORY "${${name}_SOURCE_DIR}/python/${name}" DESTINATION _vendor
            COMPONENT morphopt FILES_MATCHING PATTERN "*.py" PATTERN "*.pyi" PATTERN "py.typed"
            PATTERN "__pycache__" EXCLUDE)
    endforeach()
    install(TARGETS torchfea_capi
        LIBRARY DESTINATION _vendor/torchfea COMPONENT morphopt
        RUNTIME DESTINATION _vendor/torchfea COMPONENT morphopt)
    install(TARGETS cpgeo_python
        LIBRARY DESTINATION _vendor/cpgeo/lib COMPONENT morphopt
        RUNTIME DESTINATION _vendor/cpgeo/lib COMPONENT morphopt)
endif()

include(CTest)
add_subdirectory(example)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
