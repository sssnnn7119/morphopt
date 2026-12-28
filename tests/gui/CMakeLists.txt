set(desktop_runtime "PATH=path_list_prepend:$<TARGET_FILE_DIR:CPGEO::capi>" "PATH=path_list_prepend:${gmsh_dir}")
if(WIN32 AND IS_DIRECTORY "${cpgeo_dll_dir}")
    list(APPEND desktop_runtime "PATH=path_list_prepend:${cpgeo_dll_dir}")
endif()

# Use the same static plugins and graphics factories as the installed desktop.
function(desktop_program name source)
    set(target "test_ui_${name}")
    qt_add_executable(${target} "${source}")
    target_link_libraries(${target} PRIVATE morphopt_desktop)
    if(TARGET Qt6::QOffscreenIntegrationPlugin)
        qt_import_plugins(${target} INCLUDE Qt6::QOffscreenIntegrationPlugin)
    endif()
    vtk_module_autoinit(TARGETS ${target} MODULES ${VTK_LIBRARIES})
endfunction()

function(desktop_test name source)
    desktop_program(${name} ${source})
    add_test(NAME "desktop/${name}" COMMAND test_ui_${name} ${ARGN})
    set(environment "QT_QPA_PLATFORM=offscreen;MORPHOPT_UI_EXECUTABLE=$<TARGET_FILE:morphopt-ui>;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/${name}-config;OMP_NUM_THREADS=2;${test_runtime}")
    if(TARGET morphopt)
        list(APPEND environment "MORPHOPT_EXECUTABLE=$<TARGET_FILE:morphopt>")
    else()
        list(APPEND environment "MORPHOPT_EXECUTABLE=missing-morphopt" "MORPHOPT_PYTHON=missing-python")
    endif()
    set_tests_properties("desktop/${name}" PROPERTIES LABELS desktop TIMEOUT 120
        ENVIRONMENT "${environment}" ENVIRONMENT_MODIFICATION "${desktop_runtime}")
endfunction()

desktop_test(definition application/definition.cpp "${PROJECT_SOURCE_DIR}/example")
desktop_test(loaders application/loaders.cpp "${PROJECT_SOURCE_DIR}/example")
desktop_test(results postprocess/results.cpp)
desktop_test(fea postprocess/fea.cpp)
desktop_test(exports postprocess/exports.cpp)
desktop_test(viewport visualization/viewport.cpp "${PROJECT_SOURCE_DIR}/example/03_bending_actuator.morph")
desktop_test(camera_gestures visualization/camera_gestures.cpp)
desktop_test(cad visualization/cad.cpp)
desktop_test(assets application/assets.cpp)
desktop_test(workbench application/workbench.cpp "${PROJECT_SOURCE_DIR}/example/03_bending_actuator_python.morph")
if(MORPHOPT_STATIC_UI AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_tests_properties(desktop/workbench PROPERTIES
        FAIL_REGULAR_EXPRESSION "unsupported in the posix collation implementation")
endif()

if(MORPHOPT_TEST_PYTHON)
    add_test(NAME desktop/step_export COMMAND "${MORPHOPT_TEST_PYTHON}" -B
        "${PROJECT_SOURCE_DIR}/tests/morphopt/step.py" "$<TARGET_FILE:morphopt-ui>" --worker)
    set_tests_properties(desktop/step_export PROPERTIES LABELS desktop TIMEOUT 120
        ENVIRONMENT "MORPHOPT_EXECUTABLE=missing-morphopt;MORPHOPT_PYTHON=missing-python;OMP_NUM_THREADS=2;${test_runtime}"
        ENVIRONMENT_MODIFICATION "${desktop_runtime}")
endif()

if(TARGET morphopt AND MORPHOPT_TEST_PYTHON)
    desktop_program(archive postprocess/archive.cpp)
    add_test(NAME desktop/archive COMMAND "${MORPHOPT_TEST_PYTHON}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/postprocess/archive.py" $<TARGET_FILE:test_ui_archive>)
    set_tests_properties(desktop/archive PROPERTIES LABELS desktop TIMEOUT 160
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;MORPHOPT_UI_EXECUTABLE=$<TARGET_FILE:morphopt-ui>;MORPHOPT_EXECUTABLE=$<TARGET_FILE:morphopt>;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/archive-config;OMP_NUM_THREADS=2;MKL_NUM_THREADS=2;${test_runtime}")

    desktop_program(shell application/shell.cpp)
    add_test(NAME desktop/launch COMMAND "${MORPHOPT_TEST_PYTHON}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/application/launch.py"
        $<TARGET_FILE:morphopt-ui> $<TARGET_FILE:morphopt> "${PROJECT_SOURCE_DIR}/example" $<TARGET_FILE:test_ui_shell>)
    set_tests_properties(desktop/launch PROPERTIES LABELS desktop TIMEOUT 240
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;MORPHOPT_UI_EXECUTABLE=$<TARGET_FILE:morphopt-ui>;PYTHONPATH=${PROJECT_SOURCE_DIR}/python;MORPHOPT_PYTHON=${MORPHOPT_TEST_PYTHON};XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/launch-config;OMP_NUM_THREADS=3;${test_runtime}")
endif()
