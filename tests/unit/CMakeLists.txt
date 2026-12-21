# One executable per translation unit. Its CTest name follows the corresponding kernel path.
file(GLOB_RECURSE unit_sources CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "*.cpp")
foreach(source IN LISTS unit_sources)
    string(REGEX REPLACE "[.]cpp$" "" name "${source}")
    string(REPLACE "/" "_" target "unit_${name}")
    add_executable(${target} "${source}")
    target_link_libraries(${target} PRIVATE morphopt_kernel)
    target_precompile_headers(${target} REUSE_FROM morphopt_kernel)
    add_test(NAME "unit/${name}" COMMAND ${target})
    set_tests_properties("unit/${name}" PROPERTIES LABELS unit TIMEOUT 90
        ENVIRONMENT "${test_runtime};OMP_NUM_THREADS=2;MKL_NUM_THREADS=2;MORPHOPT_PYTHON=/missing/python")
endforeach()
