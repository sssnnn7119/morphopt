# Standalone bootstrap for CI and the wheel builder. Reuse a completed installation across tasks.
cmake_minimum_required(VERSION 3.24)
if(NOT SDK_BUILD)
    set(SDK_BUILD "${CMAKE_CURRENT_BINARY_DIR}/build/desktop-sdk")
endif()
if(NOT SDK_PREFIX)
    set(SDK_PREFIX "${SDK_BUILD}/install")
endif()
file(MAKE_DIRECTORY "${SDK_BUILD}/sources")
file(LOCK "${SDK_BUILD}/build.lock" GUARD PROCESS)
set(qt_version "6.9.3")
set(qt_url "https://download.qt.io/archive/qt/6.9/${qt_version}/submodules")
set(vtk_version "9.6.2")
set(flags -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel -DBUILD_SHARED_LIBS=OFF
    "-DCMAKE_INSTALL_PREFIX=${SDK_PREFIX}" "-DCMAKE_PREFIX_PATH=${SDK_PREFIX}"
    -DCMAKE_INSTALL_LIBDIR=lib)
if(APPLE AND CMAKE_OSX_DEPLOYMENT_TARGET)
    list(APPEND flags "-DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}")
endif()
if(NOT WIN32)
    list(APPEND flags "-DCMAKE_CXX_FLAGS=-ffunction-sections -fdata-sections")
endif()
if(NOT DEFINED ENV{CMAKE_BUILD_PARALLEL_LEVEL})
    set(ENV{CMAKE_BUILD_PARALLEL_LEVEL} 4)
endif()

function(build_sdk name url digest)
    get_filename_component(filename "${url}" NAME)
    set(archive "${SDK_BUILD}/sources/${filename}")
    string(REGEX REPLACE "\\.tar\\.(xz|gz)$" "" folder "${filename}")
    set(source "${SDK_BUILD}/sources/${folder}")
    set(binary "${SDK_BUILD}/${name}")
    message(STATUS "Preparing ${filename}")
    file(DOWNLOAD "${url}" "${archive}" EXPECTED_HASH SHA256=${digest} TLS_VERIFY ON SHOW_PROGRESS)
    if(NOT EXISTS "${source}/CMakeLists.txt")
        file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${SDK_BUILD}/sources")
    endif()
    execute_process(COMMAND "${CMAKE_COMMAND}" -S "${source}" -B "${binary}" ${flags} ${ARGN}
        COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${CMAKE_COMMAND}" --build "${binary}" COMMAND_ERROR_IS_FATAL ANY)
    execute_process(COMMAND "${CMAKE_COMMAND}" --install "${binary}" COMMAND_ERROR_IS_FATAL ANY)
endfunction()

set(qt_flags -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF -DQT_BUILD_BENCHMARKS=OFF -DQT_BUILD_DOCS=OFF)
set(platform_flags)
set(qt_icu OFF)
include("${CMAKE_CURRENT_LIST_DIR}/DesktopVTK.cmake")
set(vtk_flags)
foreach(component IN LISTS morphopt_vtk_components)
    list(APPEND vtk_flags "-DVTK_MODULE_ENABLE_VTK_${component}=YES")
endforeach()
if(WIN32)
    # Qt's offscreen plugin needs FreeType. Link both toolkits to one static
    # copy because their bundled builds define overlapping internal symbols.
    build_sdk(freetype "https://download.savannah.gnu.org/releases/freetype/freetype-2.13.3.tar.xz"
        0550350666d427c74daeb85d5ac7bb353acba5f76956395995311a9c6f063289
        -DFT_DISABLE_ZLIB=ON -DFT_DISABLE_BZIP2=ON -DFT_DISABLE_PNG=ON
        -DFT_DISABLE_HARFBUZZ=ON -DFT_DISABLE_BROTLI=ON)
    file(COPY "${SDK_BUILD}/sources/freetype-2.13.3/docs/FTL.TXT"
        DESTINATION "${SDK_PREFIX}/share/licenses/FreeType")
    list(APPEND platform_flags -DFEATURE_system_freetype=ON)
    list(APPEND vtk_flags -DVTK_MODULE_USE_EXTERNAL_VTK_freetype=ON)
elseif(UNIX AND NOT APPLE)
    # QFileSystemModel uses case-insensitive, numeric sorting in Qt file dialogs.
    set(qt_icu ON)
    list(APPEND platform_flags -DFEATURE_xcb=ON -DFEATURE_glib=OFF -DFEATURE_eglfs=OFF
        -DFEATURE_linuxfb=OFF -DFEATURE_vnc=OFF)
endif()
build_sdk(qtbase "${qt_url}/qtbase-everywhere-src-${qt_version}.tar.xz"
    c5a1a2f660356ec081febfa782998ae5ddbc5925117e64f50e4be9cd45b8dc6e
    ${qt_flags} ${platform_flags} -DQT_BUILD_TOOLS_BY_DEFAULT=OFF -DFEATURE_sql=OFF
    -DFEATURE_testlib=OFF -DFEATURE_concurrent=OFF -DFEATURE_network=OFF -DFEATURE_printsupport=OFF
    -DFEATURE_icu=${qt_icu} -DFEATURE_openssl=OFF -DINPUT_libmd4c=qt -DFEATURE_system_textmarkdownreader=OFF)
build_sdk(qtsvg "${qt_url}/qtsvg-everywhere-src-${qt_version}.tar.xz"
    db76aa3358cbbe6fce7da576ff4669cb9801920188c750d3b12783bbe97026e2 ${qt_flags})
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    build_sdk(qtwayland "${qt_url}/qtwayland-everywhere-src-${qt_version}.tar.xz"
        e413d4bc9263e80a465761debf8cb8317aa6b01e814b20046a05258e6573dadd
        ${qt_flags} -DFEATURE_wayland_client=ON -DFEATURE_wayland_egl=ON -DFEATURE_wayland_server=OFF)
endif()
build_sdk(vtk "https://www.vtk.org/files/release/9.6/VTK-${vtk_version}.tar.gz"
    aed12cec12a9609179bf66329070266627ca64244a10856a452b2a17ffb04a1d
    ${vtk_flags} -DVTK_BUILD_TESTING=OFF -DVTK_BUILD_EXAMPLES=OFF -DVTK_ENABLE_WRAPPING=OFF -DVTK_ENABLE_REMOTE_MODULES=OFF
    -DVTK_GROUP_ENABLE_Rendering=DONT_WANT -DVTK_GROUP_ENABLE_StandAlone=DONT_WANT
    -DVTK_BUILD_ALL_MODULES=OFF -DVTK_USE_MPI=OFF -DVTK_ENABLE_LOGGING=OFF -DVTK_QT_VERSION=6)
