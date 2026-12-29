# Keep the monitor usable on hosts without a desktop or an installed solver.
include(FetchContent)
set(FTXUI_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(FTXUI_QUIET ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF)
FetchContent_Declare(ftxui
    URL "${PROJECT_SOURCE_DIR}/thirdparty/ftxui-6.1.9.tar.gz"
    URL_HASH SHA256=45819c1e54914783d4a1ca5633885035d74146778a1f74e1213cdb7b76340e71
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(ftxui)

add_executable(morphopt-tui main.cpp monitor.cpp run.cpp task.cpp views.cpp job.cpp editor.cpp quickstart.cpp tools.cpp)
target_link_libraries(morphopt-tui PRIVATE morphopt_model ftxui::component)
set_target_properties(morphopt-tui PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
if(APPLE)
    target_link_libraries(morphopt-tui PRIVATE "-framework CoreFoundation")
elseif(WIN32)
    target_link_libraries(morphopt-tui PRIVATE advapi32)
endif()
if(MSVC)
    target_sources(morphopt-tui PRIVATE "${PROJECT_SOURCE_DIR}/src/utf8.manifest")
endif()
install(TARGETS morphopt-tui RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT morphopt)
