# An explicit SDK or cross-compilation toolchain controls target library
# discovery.
if(CMAKE_CROSSCOMPILING
   OR Torch_DIR
   OR DEFINED ENV{Torch_DIR})
    find_package(Torch CONFIG REQUIRED)
    return()
endif()
if(CMAKE_PREFIX_PATH OR DEFINED ENV{CMAKE_PREFIX_PATH})
    find_package(Torch CONFIG QUIET)
    if(Torch_FOUND)
        return()
    endif()
endif()

# A PyTorch installation also ships the LibTorch headers and libraries.
if(Python3_EXECUTABLE MATCHES "\\$\\{")
    message(
        FATAL_ERROR
            "Python3_EXECUTABLE contains an unresolved variable: ${Python3_EXECUTABLE}\n"
            "In VS Code, run the Python selection pre-configure task. "
            "On the command line, pass -DPython3_EXECUTABLE=/absolute/path/to/python.")
endif()
find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    execute_process(
        COMMAND
            "${Python3_EXECUTABLE}" -c
            "import pathlib, torch; print(pathlib.Path(torch.__file__).resolve().parent.as_posix()); print(int(torch.compiled_with_cxx11_abi())); print(int(torch.version.debug)); print(torch.__version__.split('+')[0])"
        RESULT_VARIABLE torch_python_status
        OUTPUT_VARIABLE torch_python_info
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_VARIABLE torch_python_error)
    if(torch_python_status EQUAL 0)
        string(REPLACE "\n" ";" torch_python_info "${torch_python_info}")
        list(GET torch_python_info 0 torch_package)
        message(STATUS "Using PyTorch from ${torch_package} (Python: ${Python3_EXECUTABLE})")
        list(GET torch_python_info 2 torch_debug)
        if(CMAKE_SYSTEM_NAME STREQUAL "Windows" AND NOT torch_debug)
            if(CMAKE_BUILD_TYPE STREQUAL "Debug")
                message(
                    FATAL_ERROR
                        "The selected Windows PyTorch is a Release build and cannot be linked with Debug MSVC.\n"
                        "In VS Code, run CMake: Select Variant and choose RelWithDebInfo or Release, "
                        "then run CMake: Delete Cache and Reconfigure.\n"
                        "For a true Debug build, provide a matching Debug LibTorch SDK with Torch_DIR.")
            endif()
            if(CMAKE_CONFIGURATION_TYPES)
                list(REMOVE_ITEM CMAKE_CONFIGURATION_TYPES Debug)
                set(CMAKE_CONFIGURATION_TYPES
                    "${CMAKE_CONFIGURATION_TYPES}"
                    CACHE STRING "Configurations compatible with the selected Release PyTorch" FORCE)
            endif()
        endif()
        if((CMAKE_SYSTEM_NAME STREQUAL "Linux" AND EXISTS "${torch_package}/lib/libtorch_cuda.so")
           OR (CMAKE_SYSTEM_NAME STREQUAL "Windows" AND EXISTS "${torch_package}/lib/torch_cuda.dll"))
            # This kernel compiles C++ only. Link the wheel's prebuilt CUDA backend
            # without enabling the CUDA compiler required by its TorchConfig.cmake.
            list(GET torch_python_info 3 Torch_VERSION)
            set(TORCH_INSTALL_PREFIX "${torch_package}")
            add_library(torch SHARED IMPORTED)
            set_target_properties(
                torch PROPERTIES INTERFACE_INCLUDE_DIRECTORIES
                                 "${torch_package}/include;${torch_package}/include/torch/csrc/api/include")
            if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
                if(NOT MSVC)
                    message(FATAL_ERROR "Windows PyTorch requires an MSVC-compatible compiler (MSVC or clang-cl).")
                endif()
                set_target_properties(torch PROPERTIES IMPORTED_LOCATION "${torch_package}/lib/torch.dll"
                                                       IMPORTED_IMPLIB "${torch_package}/lib/torch.lib")
                foreach(torch_library IN ITEMS torch torch_cpu c10 torch_cuda c10_cuda)
                    if(NOT EXISTS "${torch_package}/lib/${torch_library}.lib"
                       OR NOT EXISTS "${torch_package}/lib/${torch_library}.dll")
                        message(
                            FATAL_ERROR
                                "The selected PyTorch is missing ${torch_library}.lib or ${torch_library}.dll in ${torch_package}/lib"
                        )
                    endif()
                    if(NOT torch_library STREQUAL "torch")
                        target_link_libraries(torch INTERFACE "${torch_package}/lib/${torch_library}.lib")
                    endif()
                endforeach()
                # Match PyTorch's CUDA registration anchor; /OPT:REF must not discard
                # this DLL.
                # https://github.com/pytorch/pytorch/blob/v2.9.1/caffe2/CMakeLists.txt#L1194-L1197
                target_link_options(torch INTERFACE "LINKER:/INCLUDE:?warp_size@cuda@at@@YAHXZ")
            else()
                list(GET torch_python_info 1 torch_cxx11_abi)
                set_target_properties(
                    torch PROPERTIES IMPORTED_LOCATION "${torch_package}/lib/libtorch.so"
                                     INTERFACE_COMPILE_DEFINITIONS "_GLIBCXX_USE_CXX11_ABI=${torch_cxx11_abi}")
                # Keep the CUDA operator registrations even for CPU-only entry points.
                target_link_libraries(
                    torch
                    INTERFACE "-Wl,--push-state,--no-as-needed" "${torch_package}/lib/libtorch_cuda.so"
                              "${torch_package}/lib/libtorch_cpu.so" "-Wl,--pop-state" "${torch_package}/lib/libc10.so")
            endif()
            message(STATUS "Linking prebuilt PyTorch CUDA libraries; no CUDA compiler is needed")
            return()
        endif()
        set(Torch_DIR "${torch_package}/share/cmake/Torch")
    else()
        message(STATUS "PyTorch import failed with ${Python3_EXECUTABLE}:\n${torch_python_error}")
    endif()
endif()
find_package(Torch CONFIG REQUIRED)
