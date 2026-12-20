# Resolve dependencies at installation time, before relocating the desktop directory.
cmake_minimum_required(VERSION 3.24)
if(APPLE)
    set(exclusions POST_EXCLUDE_REGEXES "^/System/Library/" "^/usr/lib/")
else()
    # The host supplies the ELF loader, glibc and the graphics driver interface.
    set(exclusions PRE_EXCLUDE_REGEXES "^ld-linux" "^lib(c|dl|m|pthread|rt|resolv|util|anl)\\.so"
        "^lib(EGL|GL|GLX|GLdispatch|OpenGL|drm)\\.so")
endif()
# CPGEO's wheel also links Gmsh. Ignore its Python-specific search paths and
# scan the copy installed next to the desktop exactly once.
file(GET_RUNTIME_DEPENDENCIES EXECUTABLES "${desktop}" RESOLVED_DEPENDENCIES_VAR dependencies
    ${exclusions} PRE_EXCLUDE_REGEXES "(^|/)libgmsh[.]")
file(GET_RUNTIME_DEPENDENCIES LIBRARIES "${destination}/${gmsh_name}"
    RESOLVED_DEPENDENCIES_VAR gmsh_dependencies ${exclusions})
set(installed)
foreach(library IN LISTS dependencies gmsh_dependencies)
    get_filename_component(name "${library}" NAME)
    if(library STREQUAL cpgeo OR name IN_LIST installed OR library STREQUAL "${destination}/${name}")
        continue()
    endif()
    list(APPEND installed "${name}")
    # Use the imported soname for the real file, including on systems that use symlinks.
    file(COPY_FILE "${library}" "${destination}/${name}" ONLY_IF_DIFFERENT)
endforeach()

get_filename_component(cpgeo_name "${cpgeo}" NAME)
if(APPLE)
    # Homebrew dependencies can contain absolute install names. Only patch the installed copies.
    set(private_libraries ${installed} "${cpgeo_name}" "${gmsh_name}")
    set(binaries ${private_libraries})
    list(TRANSFORM binaries PREPEND "${destination}/")
    list(APPEND binaries "${destination}/../morphopt-ui")
    foreach(binary IN LISTS binaries)
        execute_process(COMMAND otool -L "${binary}" OUTPUT_VARIABLE imports COMMAND_ERROR_IS_FATAL ANY)
        string(REGEX MATCHALL "\n\t[^\n]+ \\(compatibility version" paths "${imports}")
        set(changes)
        foreach(line IN LISTS paths)
            string(REGEX REPLACE "^\n\t| \\(compatibility version$" "" path "${line}")
            get_filename_component(name "${path}" NAME)
            if(binary STREQUAL "${destination}/${cpgeo_name}" AND name STREQUAL gmsh_name)
                list(APPEND changes -change "${path}" "@loader_path/${gmsh_name}")
            elseif(IS_ABSOLUTE "${path}" AND name IN_LIST private_libraries)
                list(APPEND changes -change "${path}" "@rpath/${name}")
            endif()
        endforeach()
        if(changes)
            execute_process(COMMAND install_name_tool ${changes} "${binary}" COMMAND_ERROR_IS_FATAL ANY)
            execute_process(COMMAND codesign --force --sign - "${binary}" COMMAND_ERROR_IS_FATAL ANY)
        endif()
    endforeach()
else()
    # The upstream wheel RUNPATHs bypass the executable's inherited $ORIGIN/lib
    # when resolving indirect dependencies such as the OpenMP runtime.
    file(RPATH_REMOVE FILE "${destination}/${cpgeo_name}")
    file(RPATH_REMOVE FILE "${destination}/${gmsh_name}")
endif()
