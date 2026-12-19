#include <Python.h>
#include <dlfcn.h>

#include <filesystem>
#include <iostream>

/// Keep the kernel's ATen symbols local, as when PyTorch is imported in Python.
///
/// @param[in] p_argc Argument count.
/// @param[in] p_argv Command line passed to the kernel.
/// @return Exit status from the kernel, or one for a loading error.
int main(int p_argc, char **p_argv)
{
    // Extension modules import the interpreter symbols from the executable.
    (void)Py_GetVersion();
    auto path = std::filesystem::canonical("/proc/self/exe").parent_path() / "libmorphopt.so";
    auto library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!library)
    {
        std::cerr << dlerror() << '\n';
        return 1;
    }
    auto run = reinterpret_cast<int (*)(int, char **)>(dlsym(library, "morphopt_main"));
    if (!run)
    {
        std::cerr << dlerror() << '\n';
        return 1;
    }
    return run(p_argc, p_argv);
}
