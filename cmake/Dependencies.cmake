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

# Keep dependency options local. Only Python bindings need the shared C APIs.
function(morphopt_add_kernels)
    set(BUILD_TESTING OFF)
    set(TORCHFEA_BUILD_CAPI "${MORPHOPT_PYTHON_PACKAGE}")
    set(CPGEO_BUILD_CAPI "${MORPHOPT_PYTHON_PACKAGE}")
    set(TORCHFEA_BUILD_EXAMPLES OFF)
    set(TORCHFEA_BUILD_CLI OFF)
    set(TORCHFEA_BUILD_PYTHON OFF)
    set(TORCHFEA_ENABLE_COMPAT OFF)
    # Use CPGEO's standard threads by default alongside LibTorch's OpenMP runtime.
    option(CPGEO_ENABLE_OPENMP "Use OpenMP for CPGEO inside MorphOpt" OFF)

    if(LIBTORCH_ROOT)
        list(PREPEND CMAKE_PREFIX_PATH "${LIBTORCH_ROOT}")
    elseif(DEFINED ENV{LIBTORCH_ROOT})
        list(PREPEND CMAKE_PREFIX_PATH "$ENV{LIBTORCH_ROOT}")
    endif()
    add_subdirectory("${torchfea_SOURCE_DIR}" "${torchfea_BINARY_DIR}" EXCLUDE_FROM_ALL)
    add_subdirectory("${cpgeo_SOURCE_DIR}" "${cpgeo_BINARY_DIR}" EXCLUDE_FROM_ALL)
endfunction()
morphopt_add_kernels()
