# Inherit library locations from the test environment.
set(test_runtime)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    list(APPEND test_runtime "MKL_THREADING_LAYER=GNU")
endif()

add_subdirectory(unit)
add_subdirectory(morphopt)

if(MORPHOPT_PYTHON_PACKAGE AND MORPHOPT_TEST_PYTHON)
    set(python_test_environment
        ${test_runtime}
        "PYTHONPATH=${PROJECT_SOURCE_DIR}/python;MORPHOPT_EXECUTABLE=$<TARGET_FILE:morphopt>;OMP_NUM_THREADS=3;MKL_NUM_THREADS=3;PYTHONDONTWRITEBYTECODE=1")
    add_test(NAME python/cli COMMAND "${MORPHOPT_TEST_PYTHON}" -B "${CMAKE_CURRENT_SOURCE_DIR}/python/test_cli.py")
    set_tests_properties(python/cli PROPERTIES LABELS python TIMEOUT 180 ENVIRONMENT "${python_test_environment}")

    execute_process(
        COMMAND "${MORPHOPT_TEST_PYTHON}" -B -c
            "from importlib.util import find_spec; import sys; sys.exit(not all(find_spec(m) for m in ('pytest', 'PySide6', 'pyvistaqt', 'OCP')))"
        RESULT_VARIABLE desktop_test_deps)
    if(desktop_test_deps EQUAL 0)
        add_test(NAME python/ui COMMAND "${MORPHOPT_TEST_PYTHON}" -B -m pytest -q tests/ui)
        set_tests_properties(python/ui PROPERTIES LABELS "python;ui" TIMEOUT 420
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            ENVIRONMENT "${python_test_environment};QT_QPA_PLATFORM=offscreen;PYVISTA_OFF_SCREEN=true;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/ui-config;MPLCONFIGDIR=${CMAKE_CURRENT_BINARY_DIR}/mpl")
    endif()
endif()
