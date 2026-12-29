# Source installations are kept outside the tree and can be cached across builds.
set(MORPHOPT_UI_SDK "${CMAKE_BINARY_DIR}/desktop-sdk/install" CACHE PATH "Static Qt/VTK installation prefix")
# Editable installs can reuse a Linux SDK built before ICU was enabled.
set(qt_core_targets "${MORPHOPT_UI_SDK}/lib/cmake/Qt6Core/Qt6CoreTargets.cmake")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND EXISTS "${qt_core_targets}")
    file(STRINGS "${qt_core_targets}" sdk_icu REGEX "ICU::i18n")
endif()
if((CMAKE_SYSTEM_NAME STREQUAL "Linux" AND
    (NOT sdk_icu OR NOT EXISTS "${MORPHOPT_UI_SDK}/lib/cmake/Qt6Gui/Qt6QWaylandIntegrationPluginConfig.cmake")) OR
   NOT EXISTS "${MORPHOPT_UI_SDK}/lib/cmake/Qt6/Qt6Config.cmake" OR
   NOT EXISTS "${MORPHOPT_UI_SDK}/lib/cmake/vtk-9.6/vtk-config.cmake")
    execute_process(COMMAND "${CMAKE_COMMAND}"
        "-DSDK_PREFIX=${MORPHOPT_UI_SDK}" "-DSDK_BUILD=${CMAKE_BINARY_DIR}/desktop-sdk"
        "-DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}"
        -P "${CMAKE_CURRENT_LIST_DIR}/BuildDesktopSDK.cmake" COMMAND_ERROR_IS_FATAL ANY)
endif()
list(PREPEND CMAKE_PREFIX_PATH "${MORPHOPT_UI_SDK}")
set(Qt6_DIR "${MORPHOPT_UI_SDK}/lib/cmake/Qt6")
set(VTK_DIR "${MORPHOPT_UI_SDK}/lib/cmake/vtk-9.6")
