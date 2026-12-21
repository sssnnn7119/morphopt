add_subdirectory(thirdparty EXCLUDE_FROM_ALL)
include("${CMAKE_CURRENT_LIST_DIR}/find_gmsh.cmake")

if(NOT MORPHOPT_BUILD_KERNEL)
    find_package(cpgeo CONFIG REQUIRED)
    return()
endif()

find_package(Threads REQUIRED)
find_path(MORPHOPT_QHULL_INCLUDE libqhull_r/qhull_ra.h REQUIRED)
find_library(MORPHOPT_QHULL NAMES qhullstatic_r qhull_r REQUIRED)

if(LIBTORCH_ROOT)
    list(PREPEND CMAKE_PREFIX_PATH "${LIBTORCH_ROOT}")
elseif(DEFINED ENV{LIBTORCH_ROOT})
    list(PREPEND CMAKE_PREFIX_PATH "$ENV{LIBTORCH_ROOT}")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/find_libtorch.cmake")

# Discover installed SDKs without loading either Python extension or the UI.
find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND AND NOT CMAKE_CROSSCOMPILING)
    execute_process(
        COMMAND "${Python3_EXECUTABLE}" -c
            "from importlib.util import find_spec
from pathlib import Path
for name in ('torchfea', 'cpgeo'):
    spec = find_spec(name)
    if spec and spec.origin:
        print(Path(spec.origin).resolve().parent.as_posix(), end=';')"
        OUTPUT_VARIABLE morphopt_sdk_prefixes OUTPUT_STRIP_TRAILING_WHITESPACE)
endif()
find_package(TorchFEA CONFIG REQUIRED HINTS ${morphopt_sdk_prefixes})
find_package(cpgeo CONFIG REQUIRED HINTS ${morphopt_sdk_prefixes})
