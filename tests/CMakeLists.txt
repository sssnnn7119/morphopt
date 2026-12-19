set(bending_task "${PROJECT_SOURCE_DIR}/example/03_bending_actuator.morph")
add_test(NAME check_bending COMMAND morphopt check "${bending_task}")

add_executable(test_task test_task.cpp)
target_link_libraries(test_task PRIVATE morphopt_kernel)
add_test(NAME task_components COMMAND test_task "${bending_task}")
add_test(NAME invalid_tasks COMMAND "${Python_EXECUTABLE}" -B
         "${CMAKE_CURRENT_SOURCE_DIR}/invalid_tasks.py" "$<TARGET_FILE:morphopt>" "${bending_task}")

execute_process(COMMAND "${Python_EXECUTABLE}" -B -c "import importlib.util as u; assert u.find_spec('torchfea')"
                RESULT_VARIABLE missing_torchfea ERROR_QUIET)
if(NOT missing_torchfea)
    add_executable(test_objective test_objective.cpp)
    target_link_libraries(test_objective PRIVATE morphopt_kernel)
    add_test(NAME objective_gradient COMMAND test_objective "${bending_task}" "${CMAKE_CURRENT_SOURCE_DIR}/pressure_case.py")
    set_tests_properties(objective_gradient PROPERTIES ENVIRONMENT "OMP_NUM_THREADS=1;PYTHONDONTWRITEBYTECODE=1")
    add_executable(test_shape test_shape.cpp)
    target_link_libraries(test_shape PRIVATE morphopt_kernel)
    add_test(NAME shape_gradient COMMAND test_shape "${bending_task}")
    set_tests_properties(shape_gradient PROPERTIES ENVIRONMENT "OMP_NUM_THREADS=4;PYTHONDONTWRITEBYTECODE=1")
    add_test(NAME bending_restart COMMAND "${Python_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/bending_run.py" "$<TARGET_FILE:morphopt>" "${bending_task}")
    set_tests_properties(bending_restart PROPERTIES TIMEOUT 240 ENVIRONMENT "OMP_NUM_THREADS=4;PYTHONDONTWRITEBYTECODE=1")
endif()
