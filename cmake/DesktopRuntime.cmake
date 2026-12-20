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
    # Scan the desktop without the optimization engine or its dependencies.
    install(CODE "
        set(desktop \"$<TARGET_FILE:morphopt-ui>\")
        set(cpgeo \"$<TARGET_FILE:CPGEO::capi>\")
        set(gmsh_name \"${gmsh_name}\")
        set(destination \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${desktop_libdir}\")
        include(\"${CMAKE_CURRENT_LIST_DIR}/InstallDesktopLibraries.cmake\")
    " COMPONENT morphopt)
endif()
