set(bending_task "${PROJECT_SOURCE_DIR}/example/03_bending_actuator.morph")
set(python_task "${PROJECT_SOURCE_DIR}/example/03_bending_actuator_python.morph")
foreach(name task IN ZIP_LISTS example_names example_tasks)
    add_test(NAME check_${name} COMMAND morphopt check "${PROJECT_SOURCE_DIR}/example/${task}.morph")
    add_test(NAME check_${name}_cpp COMMAND ${name}_cpp check)
    set_tests_properties(check_${name} check_${name}_cpp PROPERTIES
        ENVIRONMENT "OMP_NUM_THREADS=4;MORPHOPT_PYTHON=/missing/python")
endforeach()
foreach(name task shape assets)
    add_executable(test_${name} test_${name}.cpp)
    target_link_libraries(test_${name} PRIVATE morphopt_kernel)
endforeach()
add_test(NAME task_components COMMAND test_task "${bending_task}")
add_test(NAME archive_assets COMMAND test_assets "${bending_task}")
add_test(NAME shape_gradient COMMAND test_shape "${bending_task}")
set_tests_properties(task_components archive_assets shape_gradient PROPERTIES
    ENVIRONMENT "OMP_NUM_THREADS=4;MORPHOPT_PYTHON=/missing/python")

# Opt in to the external interpreter and archive reader tests.
if(MORPHOPT_TEST_PYTHON)
    add_test(NAME analysis_fields COMMAND "${MORPHOPT_TEST_PYTHON}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/analysis.py" "$<TARGET_FILE:morphopt>")
    set_tests_properties(analysis_fields PROPERTIES TIMEOUT 120
        ENVIRONMENT "OMP_NUM_THREADS=2;MKL_NUM_THREADS=2;MORPHOPT_PYTHON=/missing/python;PYTHONPATH=${PROJECT_SOURCE_DIR}/python;${test_runtime}")
    add_test(NAME step_export COMMAND "${MORPHOPT_TEST_PYTHON}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/step.py" "$<TARGET_FILE:morphopt>")
    set_tests_properties(step_export PROPERTIES TIMEOUT 120
        ENVIRONMENT "OMP_NUM_THREADS=2;MORPHOPT_PYTHON=/missing/python;MORPHOPT_UI_EXECUTABLE=missing-desktop;${test_runtime}")
    add_test(NAME density_snapshot COMMAND "${MORPHOPT_TEST_PYTHON}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/density_snapshot.py" "$<TARGET_FILE:unit_postprocess_snapshots>")
    add_executable(test_objective test_objective.cpp)
    target_link_libraries(test_objective PRIVATE morphopt_kernel)
    foreach(name task IN ZIP_LISTS example_names example_tasks)
        add_test(NAME check_${name}_python COMMAND morphopt check "${PROJECT_SOURCE_DIR}/example/${task}_python.morph")
        set_tests_properties(check_${name}_python PROPERTIES
            ENVIRONMENT "MORPHOPT_PYTHON=${MORPHOPT_TEST_PYTHON};OMP_NUM_THREADS=4")
    endforeach()
    add_test(NAME invalid_tasks COMMAND "${MORPHOPT_TEST_PYTHON}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/invalid_tasks.py" "$<TARGET_FILE:morphopt>" "${python_task}")
    add_test(NAME objective_gradient COMMAND "${MORPHOPT_TEST_PYTHON}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/pressure_case.py" "$<TARGET_FILE:test_objective>" "${bending_task}")
    add_test(NAME bsp_resume COMMAND "${MORPHOPT_TEST_PYTHON}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/bsp_run.py" "$<TARGET_FILE:morphopt>" "${bending_task}")
    set_tests_properties(bsp_resume PROPERTIES TIMEOUT 120 ENVIRONMENT "OMP_NUM_THREADS=3;MORPHOPT_PYTHON=/missing/python")
    add_test(NAME bending_native COMMAND "${MORPHOPT_TEST_PYTHON}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/bending_run.py" "$<TARGET_FILE:morphopt>" "${bending_task}")
    set(MORPHOPT_TEST_CUDA_DEVICE "" CACHE STRING "CUDA device for the two-worker bending regression")
    if(MORPHOPT_TEST_CUDA_DEVICE)
        add_test(NAME bending_cuda_parallel COMMAND "${MORPHOPT_TEST_PYTHON}" -B
                 "${CMAKE_CURRENT_SOURCE_DIR}/bending_run.py" "$<TARGET_FILE:morphopt>" "${bending_task}"
                 "${MORPHOPT_TEST_CUDA_DEVICE}")
        set_tests_properties(bending_cuda_parallel PROPERTIES TIMEOUT 180
            ENVIRONMENT "OMP_NUM_THREADS=4;MKL_NUM_THREADS=4;${test_runtime}")
    endif()
    add_test(NAME bending_cpp_resume COMMAND "${MORPHOPT_TEST_PYTHON}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/compiled_resume.py" "$<TARGET_FILE:bending_cpp>")
    set_tests_properties(bending_cpp_resume PROPERTIES TIMEOUT 360 PROCESSORS 2
        ENVIRONMENT "OMP_NUM_THREADS=4;MKL_NUM_THREADS=4;MORPHOPT_PYTHON=/missing/python")
    add_test(NAME bending_resume COMMAND "${MORPHOPT_TEST_PYTHON}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/bending_run.py" "$<TARGET_FILE:morphopt>" "${python_task}")
    set_tests_properties(invalid_tasks objective_gradient bending_native bending_resume PROPERTIES
        TIMEOUT 240 ENVIRONMENT "MORPHOPT_PYTHON=${MORPHOPT_TEST_PYTHON};OMP_NUM_THREADS=4;PYTHONDONTWRITEBYTECODE=1;${test_runtime}")
endif()

get_property(integration_tests DIRECTORY PROPERTY TESTS)
set_tests_properties(${integration_tests} PROPERTIES LABELS morphopt)

# Run the bundled examples by default, or point at a separate research dataset.
set(MORPHOPT_TASK_DIR "${PROJECT_SOURCE_DIR}/example" CACHE PATH "Directory containing the five RAL optimization tasks")
if(MORPHOPT_TASK_DIR AND MORPHOPT_TEST_PYTHON)
    foreach(name IN LISTS example_tasks)
        add_test(NAME "ral/${name}" COMMAND "${MORPHOPT_TEST_PYTHON}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/ral_run.py" "$<TARGET_FILE:morphopt>"
            "${MORPHOPT_TASK_DIR}/${name}.morph" "${CMAKE_CURRENT_BINARY_DIR}/outputs")
        set_tests_properties("ral/${name}" PROPERTIES LABELS "morphopt;ral" TIMEOUT 1200 PROCESSORS 2
            ENVIRONMENT "OMP_NUM_THREADS=4;MKL_NUM_THREADS=4;${test_runtime}")
    endforeach()
endif()
