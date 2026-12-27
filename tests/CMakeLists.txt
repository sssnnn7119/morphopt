add_subdirectory(unit)
add_subdirectory(morphopt)

if(MORPHOPT_TEST_PYTHON)
    set(python_test_environment
        ${test_runtime}
        "PYTHONPATH=${PROJECT_SOURCE_DIR}/python;MORPHOPT_EXECUTABLE=$<TARGET_FILE:morphopt>;OMP_NUM_THREADS=3;MKL_NUM_THREADS=3;PYTHONDONTWRITEBYTECODE=1")
    add_test(NAME python/cli COMMAND "${MORPHOPT_TEST_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/python/test_cli.py")
    set_tests_properties(python/cli PROPERTIES LABELS python TIMEOUT 180 ENVIRONMENT "${python_test_environment}")

    add_test(NAME python/ui COMMAND "${MORPHOPT_TEST_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/python/test_ui.py")
    set_tests_properties(python/ui PROPERTIES LABELS python TIMEOUT 60 ENVIRONMENT "${python_test_environment}")
    if(MORPHOPT_BUILD_TUI)
        add_test(NAME terminal/monitor COMMAND "${MORPHOPT_TEST_PYTHON}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/tui/terminal.py" $<TARGET_FILE:morphopt-tui>
            "${PROJECT_SOURCE_DIR}/example/03_bending_actuator.morph")
        set_tests_properties(terminal/monitor PROPERTIES LABELS terminal TIMEOUT 240 ENVIRONMENT "${python_test_environment}")
    endif()
endif()
