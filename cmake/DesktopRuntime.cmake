# Keep the desktop relocatable. It never needs to import a Python package to find its libraries.
if(WIN32)
    set(desktop_libdir "${CMAKE_INSTALL_BINDIR}")
else()
    set(desktop_libdir "${CMAKE_INSTALL_BINDIR}/lib")
    if(APPLE)
        set_target_properties(morphopt-ui PROPERTIES INSTALL_RPATH "@loader_path/lib")
    else()
        # DT_RPATH also locates the dependencies of the private libraries.
        target_link_options(morphopt-ui PRIVATE "LINKER:--disable-new-dtags")
        set_target_properties(morphopt-ui PROPERTIES INSTALL_RPATH "$ORIGIN/lib")
    endif()
endif()

# Use the wheel's standalone encoder without importing Python at runtime.
if(NOT MORPHOPT_FFMPEG_EXECUTABLE AND NOT CMAKE_CROSSCOMPILING)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        execute_process(COMMAND "${Python3_EXECUTABLE}" -c
            "from importlib.metadata import files
print(next(f.locate().resolve().as_posix() for f in files('imageio-ffmpeg') if f.name.startswith('ffmpeg-')))"
            OUTPUT_VARIABLE MORPHOPT_FFMPEG_EXECUTABLE OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    endif()
endif()
if(NOT MORPHOPT_FFMPEG_EXECUTABLE)
    unset(MORPHOPT_FFMPEG_EXECUTABLE)
    # Avoid shipping a system executable that depends on unbundled shared libraries.
    if(MORPHOPT_STATIC_UI)
        find_program(MORPHOPT_FFMPEG_EXECUTABLE ffmpeg PATHS "${MORPHOPT_UI_SDK}/bin" NO_DEFAULT_PATH NO_CACHE)
    else()
        find_program(MORPHOPT_FFMPEG_EXECUTABLE ffmpeg NO_CACHE)
    endif()
endif()
if(NOT EXISTS "${MORPHOPT_FFMPEG_EXECUTABLE}")
    message(FATAL_ERROR "Install imageio-ffmpeg or set MORPHOPT_FFMPEG_EXECUTABLE to a standalone FFmpeg with libx264")
endif()
set(ffmpeg_name "ffmpeg${CMAKE_EXECUTABLE_SUFFIX}")
add_custom_command(TARGET morphopt-ui POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${MORPHOPT_FFMPEG_EXECUTABLE}" "$<TARGET_FILE_DIR:morphopt-ui>/${ffmpeg_name}" VERBATIM)
install(PROGRAMS "${MORPHOPT_FFMPEG_EXECUTABLE}" DESTINATION "${CMAKE_INSTALL_BINDIR}"
    RENAME "${ffmpeg_name}" COMPONENT morphopt)
install(FILES "${PROJECT_SOURCE_DIR}/thirdparty/desktop/FFmpeg.txt" DESTINATION licenses COMPONENT morphopt)

install(IMPORTED_RUNTIME_ARTIFACTS CPGEO::capi Gmsh::gmsh
    RUNTIME DESTINATION "${desktop_libdir}" COMPONENT morphopt
    LIBRARY DESTINATION "${desktop_libdir}" COMPONENT morphopt)
find_path(gmsh_docs LICENSE.txt HINTS "${gmsh_dir}/../share/doc/gmsh"
    "${gmsh_dir}/share/doc/gmsh" "${GMSH_ROOT}/share/doc/gmsh" NO_DEFAULT_PATH)
if(gmsh_docs)
    install(FILES "${gmsh_docs}/LICENSE.txt" "${gmsh_docs}/CREDITS.txt"
        DESTINATION licenses/Gmsh COMPONENT morphopt OPTIONAL)
endif()

if(WIN32)
    get_target_property(cpgeo_file CPGEO::capi IMPORTED_LOCATION_RELEASE)
    get_filename_component(cpgeo_dir "${cpgeo_file}" DIRECTORY)
    get_filename_component(cpgeo_dll_dir "${cpgeo_dir}/../../cpgeo.libs" ABSOLUTE)
    # Windows SDK wheels carry renamed MSVC and OpenMP DLLs next to the package.
    if(IS_DIRECTORY "${cpgeo_dll_dir}")
        install(DIRECTORY "${cpgeo_dll_dir}/" DESTINATION "${desktop_libdir}"
            COMPONENT morphopt FILES_MATCHING PATTERN "*.dll")
    endif()
    if(MSVC)
        set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
        set(CMAKE_INSTALL_OPENMP_LIBRARIES TRUE)
        include(InstallRequiredSystemLibraries)
        install(PROGRAMS ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS} DESTINATION "${desktop_libdir}" COMPONENT morphopt)
    endif()
elseif(MORPHOPT_STATIC_UI)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_file(icu_license NAMES doc/libicu-dev/copyright licenses/icu/LICENSE PATHS /usr/share)
        if(icu_license)
            install(FILES "${icu_license}" DESTINATION licenses RENAME ICU.txt COMPONENT morphopt)
        endif()
    endif()
    # Scan the desktop without the optimization engine or its dependencies.
    install(CODE "
        set(desktop \"$<TARGET_FILE:morphopt-ui>\")
        set(cpgeo \"$<TARGET_FILE:CPGEO::capi>\")
        set(gmsh_name \"${gmsh_name}\")
        set(destination \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${desktop_libdir}\")
        include(\"${CMAKE_CURRENT_LIST_DIR}/InstallDesktopLibraries.cmake\")
    " COMPONENT morphopt)
endif()
