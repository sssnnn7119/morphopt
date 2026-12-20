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
    set_tests_properties("desktop/${name}" PROPERTIES LABELS desktop TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;MORPHOPT_EXECUTABLE=$<TARGET_FILE:morphopt>;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/${name}-config;OMP_NUM_THREADS=2;MKL_THREADING_LAYER=GNU")
endfunction()

desktop_test(definition model/definition.cpp "${PROJECT_SOURCE_DIR}/example")
desktop_test(loaders model/loaders.cpp "${PROJECT_SOURCE_DIR}/example")
desktop_test(results postprocess/results.cpp)
desktop_test(viewport visualization/viewport.cpp "${PROJECT_SOURCE_DIR}/example/03_bending_actuator.morph")
desktop_test(cad visualization/cad.cpp)
desktop_test(assets application/assets.cpp)
desktop_test(workbench application/workbench.cpp "${PROJECT_SOURCE_DIR}/example/03_bending_actuator_python.morph")

if(MORPHOPT_TEST_PYTHON)
    desktop_program(archive postprocess/archive.cpp)
    add_test(NAME desktop/archive COMMAND "${MORPHOPT_TEST_PYTHON}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/postprocess/archive.py" $<TARGET_FILE:test_ui_archive>)
    set_tests_properties(desktop/archive PROPERTIES LABELS desktop TIMEOUT 160
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;MORPHOPT_EXECUTABLE=$<TARGET_FILE:morphopt>;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/archive-config;OMP_NUM_THREADS=2;MKL_NUM_THREADS=2;MKL_THREADING_LAYER=GNU")

    desktop_program(shell application/shell.cpp)
    add_test(NAME desktop/launch COMMAND "${MORPHOPT_TEST_PYTHON}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/application/launch.py"
        $<TARGET_FILE:morphopt-ui> $<TARGET_FILE:morphopt> "${PROJECT_SOURCE_DIR}/example" $<TARGET_FILE:test_ui_shell>)
    set_tests_properties(desktop/launch PROPERTIES LABELS desktop TIMEOUT 240
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;PYTHONPATH=${PROJECT_SOURCE_DIR}/python;MORPHOPT_PYTHON=${MORPHOPT_TEST_PYTHON};XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/launch-config;OMP_NUM_THREADS=3;MKL_THREADING_LAYER=GNU")
endif()
