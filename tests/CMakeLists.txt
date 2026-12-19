set(bending_task "${PROJECT_SOURCE_DIR}/example/03_bending_actuator.morph")
set(python_task "${PROJECT_SOURCE_DIR}/example/03_bending_actuator_python.morph")
add_test(NAME check_bending COMMAND morphopt check "${bending_task}")
foreach(name task shape)
    add_executable(test_${name} test_${name}.cpp)
    target_link_libraries(test_${name} PRIVATE morphopt_kernel)
endforeach()
add_dependencies(test_task bending_cpp)
add_test(NAME check_bending_cpp COMMAND bending_cpp check)
add_test(NAME task_components COMMAND test_task "${bending_task}")
add_test(NAME shape_gradient COMMAND test_shape "${bending_task}")
set_tests_properties(check_bending check_bending_cpp task_components shape_gradient PROPERTIES
    ENVIRONMENT "OMP_NUM_THREADS=4;MORPHOPT_PYTHON=/missing/python")

# Opt in to the external interpreter and archive reader tests.
set(MORPHOPT_TEST_PYTHON "" CACHE FILEPATH "Python with TorchFEA, CPGEO, NumPy and PyVista")
if(MORPHOPT_TEST_PYTHON)
    add_executable(test_objective test_objective.cpp)
    target_link_libraries(test_objective PRIVATE morphopt_kernel)
    add_test(NAME check_python COMMAND morphopt check "${python_task}")
    add_test(NAME invalid_tasks COMMAND "${MORPHOPT_TEST_PYTHON}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/invalid_tasks.py" "$<TARGET_FILE:morphopt>" "${python_task}")
    add_test(NAME objective_gradient COMMAND "${MORPHOPT_TEST_PYTHON}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/pressure_case.py" "$<TARGET_FILE:test_objective>" "${bending_task}" "${python_task}")
    add_test(NAME bending_native COMMAND "${MORPHOPT_TEST_PYTHON}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/bending_run.py" "$<TARGET_FILE:morphopt>" "${bending_task}")
    add_test(NAME bending_resume COMMAND "${MORPHOPT_TEST_PYTHON}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/bending_run.py" "$<TARGET_FILE:morphopt>" "${python_task}")
    set_tests_properties(check_python invalid_tasks objective_gradient bending_native bending_resume PROPERTIES
        TIMEOUT 240 ENVIRONMENT "MORPHOPT_PYTHON=${MORPHOPT_TEST_PYTHON};OMP_NUM_THREADS=4;PYTHONDONTWRITEBYTECODE=1;PYPARDISO_MKL_RT=${MORPHOPT_MKL};MKL_THREADING_LAYER=GNU")
endif()
