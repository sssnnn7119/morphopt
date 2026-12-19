include(FetchContent)
find_package(Threads REQUIRED)
find_path(MORPHOPT_QHULL_INCLUDE libqhull_r/qhull_ra.h REQUIRED)
find_library(MORPHOPT_QHULL NAMES qhullstatic_r qhull_r REQUIRED)

# Pin releases here for both local and CI builds. Fetch sources only, then
# select the targets below. FETCHCONTENT_SOURCE_DIR_<NAME> accepts an offline checkout.
FetchContent_Declare(torchfea
    GIT_REPOSITORY https://github.com/sssnnn7119/torchfea.git
    GIT_TAG v2.0.3
    GIT_SHALLOW TRUE
    GIT_SUBMODULES ""
    SOURCE_SUBDIR src)
FetchContent_Declare(cpgeo
    GIT_REPOSITORY https://github.com/sssnnn7119/cpgeo.git
    GIT_TAG v2.1.5
    GIT_SHALLOW TRUE
    GIT_SUBMODULES ""
    SOURCE_SUBDIR src)
FetchContent_MakeAvailable(torchfea cpgeo)

# Limit dependency options to the subproject. TorchFEA also supplies LibTorch
# discovery, element registration, the CAD and sensitivity modules and ZIP I/O.
function(morphopt_add_torchfea)
    set(BUILD_TESTING OFF)
    set(TORCHFEA_BUILD_EXAMPLES OFF)
    set(TORCHFEA_BUILD_CLI OFF)
    set(TORCHFEA_BUILD_PYTHON OFF)
    set(TORCHFEA_BUILD_CAPI "${MORPHOPT_PYTHON_PACKAGE}")
    set(TORCHFEA_ENABLE_COMPAT OFF)
    if(LIBTORCH_ROOT)
        list(PREPEND CMAKE_PREFIX_PATH "${LIBTORCH_ROOT}")
    elseif(DEFINED ENV{LIBTORCH_ROOT})
        list(PREPEND CMAKE_PREFIX_PATH "$ENV{LIBTORCH_ROOT}")
    endif()
    add_subdirectory("${torchfea_SOURCE_DIR}" "${torchfea_BINARY_DIR}" EXCLUDE_FROM_ALL)
endfunction()
morphopt_add_torchfea()

# CPGEO's upstream target is shared-only. Compile its kernel once, with a
# separate export policy for the static CLI and the optional Python bindings.
file(GLOB_RECURSE cpgeo_sources CONFIGURE_DEPENDS "${cpgeo_SOURCE_DIR}/src/kernel/*.cpp")
add_library(cpgeo_kernel OBJECT ${cpgeo_sources})
target_compile_features(cpgeo_kernel PUBLIC cxx_std_20)
target_include_directories(cpgeo_kernel PUBLIC "${cpgeo_SOURCE_DIR}/include" "${cpgeo_SOURCE_DIR}/src/include")
target_link_libraries(cpgeo_kernel PUBLIC Threads::Threads)
set_target_properties(cpgeo_kernel PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES)
if(MSVC)
    target_compile_options(cpgeo_kernel PUBLIC /utf-8 /EHsc)
endif()
add_library(cpgeo_static STATIC "${cpgeo_SOURCE_DIR}/src/cpgeo.cpp")
target_link_libraries(cpgeo_static PRIVATE cpgeo_kernel)
target_include_directories(cpgeo_static PUBLIC "${cpgeo_SOURCE_DIR}/include")
target_compile_definitions(cpgeo_static PUBLIC CPGEO_STATIC)
