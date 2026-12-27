#include "job.h"

#include "utils/platform.h"

#include <array>
#include <cstdlib>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace morphopt::tui
{
    namespace fs = std::filesystem;

    namespace
    {
        fs::path engine()
        {
            if (const auto path = std::getenv("MORPHOPT_EXECUTABLE"); path && *path)
            {
                return fs::absolute(path);
            }
            const auto self = detail::executable();
            return self.parent_path() / fs::path("morphopt").replace_extension(self.extension());
        }

#ifdef _WIN32
        // Preserve literal quotes and trailing slashes under CommandLineToArgvW.
        std::wstring quote(const std::wstring &value)
        {
            std::wstring result = L"\"";
            size_t slashes = 0;
            for (wchar_t c : value)
            {
                if (c == L'\\')
                {
                    ++slashes;
                    continue;
                }
                result.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
                result += c;
                slashes = 0;
            }
            return result.append(2 * slashes, L'\\') + L'"';
        }
#endif
    }

    Job::Job(const std::vector<std::string> &p_arguments, fs::path program)
    {
        if (program.empty())
        {
            program = engine();
        }
        if (!fs::is_regular_file(program))
        {
            throw std::runtime_error("Set MORPHOPT_EXECUTABLE to the engine. Missing: " + detail::utf8(program));
        }

        // An anonymous file allows the solver to continue writing after the terminal closes.
#ifdef _WIN32
        auto command = quote(program.wstring());
        for (const auto &arg : p_arguments)
        {
            command += L' ' + quote(fs::path(arg).wstring());
        }

        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        wchar_t name[MAX_PATH];
        if (!GetTempFileNameW(fs::temp_directory_path().c_str(), L"mop", 0, name))
        {
            throw std::system_error(GetLastError(), std::system_category());
        }
        constexpr DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
        HANDLE writer = CreateFileW(name, GENERIC_WRITE, share, &sa, OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (writer == INVALID_HANDLE_VALUE)
        {
            DeleteFileW(name);
            throw std::runtime_error("Cannot capture engine output");
        }
        m_reader = CreateFileW(name, GENERIC_READ, share, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        STARTUPINFOW start{};
        start.cb = sizeof(start);
        start.dwFlags = STARTF_USESTDHANDLES;
        start.hStdInput = CreateFileW(L"NUL", GENERIC_READ, share, &sa, OPEN_EXISTING, 0, nullptr);
        start.hStdOutput = start.hStdError = writer;
        PROCESS_INFORMATION child{};
        const bool ok = m_reader != INVALID_HANDLE_VALUE && start.hStdInput != INVALID_HANDLE_VALUE &&
                        CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                       nullptr, nullptr, &start, &child);
        const auto error = GetLastError();
        CloseHandle(writer);
        CloseHandle(start.hStdInput);
        if (!ok)
        {
            CloseHandle(m_reader);
            throw std::system_error(error, std::system_category(), "Starting MorphOpt");
        }
        CloseHandle(child.hThread);
        m_process = child.hProcess;
#else
        std::vector<char *> args{const_cast<char *>(program.c_str())};
        for (const auto &arg : p_arguments)
        {
            args.push_back(const_cast<char *>(arg.c_str()));
        }
        args.push_back(nullptr);

        auto path = (fs::temp_directory_path() / "morphopt-XXXXXX").string();
        const int writer = mkstemp(path.data());
        if (writer == -1)
        {
            throw std::system_error(errno, std::generic_category());
        }
        m_reader = open(path.c_str(), O_RDONLY | O_CLOEXEC);
        unlink(path.c_str());
        if (m_reader != -1)
        {
            m_pid = fork();
        }
        if (m_pid == 0)
        {
            // FTXUI has input threads. Only async-signal-safe calls are legal before exec.
            const int input = open("/dev/null", O_RDONLY);
            if (setsid() < 0 || dup2(input, STDIN_FILENO) < 0 || dup2(writer, STDOUT_FILENO) < 0 ||
                dup2(writer, STDERR_FILENO) < 0)
            {
                _exit(126);
            }
            close(input);
            close(writer);
            execv(args.front(), args.data());
            _exit(127);
        }
        const int error = errno;
        close(writer);
        if (m_pid < 0)
        {
            close(m_reader);
            throw std::system_error(error, std::generic_category(), "Starting MorphOpt");
        }
#endif
    }

    Job::~Job()
    {
#ifdef _WIN32
        CloseHandle(m_reader);
        CloseHandle(m_process);
#else
        close(m_reader);
#endif
    }

    std::optional<int> Job::poll(std::string &p_output)
    {
        std::optional<int> result;
#ifdef _WIN32
        DWORD code;
        if (WaitForSingleObject(m_process, 0) == WAIT_OBJECT_0 && GetExitCodeProcess(m_process, &code))
        {
            result = int(code);
        }
#else
        int status;
        if (waitpid(m_pid, &status, WNOHANG) == m_pid)
        {
            result = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
        }
#endif
        std::array<char, 8192> bytes;
#ifdef _WIN32
        DWORD n;
        while (ReadFile(m_reader, bytes.data(), DWORD(bytes.size()), &n, nullptr) && n)
#else
        while (true)
#endif
        {
#ifndef _WIN32
            const auto n = read(m_reader, bytes.data(), bytes.size());
            if (n <= 0)
            {
                break;
            }
#endif
            p_output.append(bytes.data(), n);
        }
        return result;
    }
}
