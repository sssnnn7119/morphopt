# Shared .morph editing rules. Neither a window system nor a solver is required.
add_library(morphopt_model STATIC run_devices.cpp document.cpp quickstart.cpp updaters.cpp import.cpp part_sets.cpp python.cpp references.cpp workspace.cpp task_io.cpp assets.cpp validation.cpp)
target_link_libraries(morphopt_model PUBLIC morphopt_records)
target_include_directories(morphopt_model PUBLIC "${PROJECT_SOURCE_DIR}/src" PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

# Embed the field catalogue once. Bytes avoid compiler string literal limits.
set(catalog "${CMAKE_CURRENT_SOURCE_DIR}/definitions.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${catalog}")
file(READ "${catalog}" hex HEX)
string(REGEX REPLACE "(..)" "0x\\1," data "${hex}")
configure_file(resources.in resources.inc @ONLY)

if(BUILD_TESTING)
    add_executable(test_task_model "${PROJECT_SOURCE_DIR}/tests/model/document.cpp")
    target_link_libraries(test_task_model PRIVATE morphopt_model)
    add_test(NAME model/document COMMAND test_task_model "${PROJECT_SOURCE_DIR}/example")
    set_tests_properties(model/document PROPERTIES LABELS model)
endif()
