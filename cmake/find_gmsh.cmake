# CPGEO, the BSP exporter and the CAD workers use the same Gmsh C API.
if(WIN32)
    set(gmsh_name gmsh-4.15.dll)
elseif(APPLE)
    set(gmsh_name libgmsh.4.15.dylib)
else()
    set(gmsh_name libgmsh.so.4.15)
endif()

# The wheel installs its SDK outside site-packages, including in isolated Python builds.
if(NOT GMSH_ROOT)
    set(GMSH_ROOT "$ENV{GMSH_ROOT}")
endif()
if(NOT GMSH_ROOT AND NOT MORPHOPT_GMSH_LIBRARY AND NOT CMAKE_CROSSCOMPILING)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        execute_process(COMMAND "${Python3_EXECUTABLE}" -c
            "from importlib.metadata import files
from pathlib import Path
print(next(Path(f.locate()).resolve().parents[1].as_posix() for f in files('gmsh') if f.name == 'gmshc.h'))"
            OUTPUT_VARIABLE GMSH_ROOT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    endif()
endif()

find_file(MORPHOPT_GMSH_LIBRARY NAMES "${gmsh_name}" HINTS "${GMSH_ROOT}"
    PATH_SUFFIXES lib lib64 bin Library/bin NO_CACHE REQUIRED)
get_filename_component(gmsh_dir "${MORPHOPT_GMSH_LIBRARY}" DIRECTORY)
find_path(gmsh_include gmshc.h HINTS "${gmsh_dir}/.." "${GMSH_ROOT}" PATH_SUFFIXES include NO_CACHE REQUIRED)
file(STRINGS "${gmsh_include}/gmshc.h" gmsh_version REGEX "^#define GMSH_API_VERSION \"4[.]15[.]")
if(NOT gmsh_version)
    message(FATAL_ERROR "Expected the Gmsh 4.15 SDK at GMSH_ROOT")
endif()

if(UNIX)
    # Keep the Python environment's other libraries out of executable search paths.
    set(gmsh_runtime "${PROJECT_BINARY_DIR}/lib/${gmsh_name}")
    configure_file("${MORPHOPT_GMSH_LIBRARY}" "${gmsh_runtime}" COPYONLY)
else()
    set(gmsh_runtime "${MORPHOPT_GMSH_LIBRARY}")
endif()
add_library(Gmsh::gmsh SHARED IMPORTED)
set_target_properties(Gmsh::gmsh PROPERTIES IMPORTED_LOCATION "${gmsh_runtime}"
    INTERFACE_INCLUDE_DIRECTORIES "${gmsh_include}")
if(WIN32)
    find_file(gmsh_implib NAMES gmsh.dll.lib gmsh.lib libgmsh.dll.a
        HINTS "${gmsh_dir}" "${GMSH_ROOT}/lib" NO_CACHE REQUIRED)
    set_target_properties(Gmsh::gmsh PROPERTIES IMPORTED_IMPLIB "${gmsh_implib}"
        INTERFACE_COMPILE_DEFINITIONS GMSH_DLL)
endif()
