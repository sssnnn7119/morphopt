#include "monitor.h"

#include "utils/platform.h"

#include <ftxui/component/component.hpp>
#include <ftxui/component/loop.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <ftxui/screen/terminal.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <iostream>
#include <thread>

#ifdef _WIN32
#include <io.h>
#else
#include <csignal>
#include <unistd.h>
#endif

namespace
{
    using namespace morphopt::tui;

#ifndef _WIN32
    volatile std::sig_atomic_t hung_up = 0;
#endif

    constexpr auto help = R"(MorphOpt • Terminal
  morphopt-tui [TASK.morph | RUN | DIRECTORY] [options]
  morphopt-tui --attach RUN [--snapshot] [--page task|overview|history|optimizers|logs]

  --new                  Create a blank task
  --edit TASK.morph      Open the task editor
  --attach RUN           Read-only run monitor
  --iterations N         Step budget (default 0, run until stopped)
  --device DEVICE        Override the main device
  --solver-devices LIST  One device per worker, e.g. cpu,cpu
  --output DIR           Override the task result folder
  --lang zh|en           Interface language (default zh)
  --snapshot             Print a single 120 x 36 frame without starting a job

  Editor: M open overview    S save    A save as    Q back
  N new    W quick start    D edit    X tools    O open    C check    R run/resume    S stop now    ? help    Q quit when idle
)";

    Options parse(int argc, char **argv)
    {
        Options options;
        for (int i = 1; i < argc; ++i)
        {
            const std::string arg(argv[i]);
            const auto value = [&]() -> std::string
            {
                if (++i >= argc || !*argv[i])
                {
                    throw std::invalid_argument("Missing value for " + arg);
                }
                return argv[i];
            };
            if (arg == "--snapshot")
            {
                options.snapshot = true;
            }
            else if (arg == "--new")
            {
                options.create = true;
            }
            else if (arg == "--edit")
            {
                options.edit = true;
            }
            else if (arg == "--attach" && options.path.empty())
            {
                options.attach = true;
                options.path = value();
            }
            else if (arg == "--output")
            {
                options.output = value();
            }
            else if (arg == "--device")
            {
                options.device = value();
            }
            else if (arg == "--solver-devices")
            {
                options.workers = value();
            }
            else if (arg == "--iterations")
            {
                options.iterations = value();
                const auto &s = options.iterations;
                int n;
                const auto end = s.data() + s.size();
                const auto [p, error] = std::from_chars(s.data(), end, n);
                if (p != end || error != std::errc{} || n < 0)
                {
                    throw std::invalid_argument("Expected a nonnegative iteration count");
                }
                options.iterations = std::to_string(n);
            }
            else if (arg == "--lang")
            {
                const auto language = value();
                if (language != "en" && language != "zh")
                {
                    throw std::invalid_argument("Expected zh or en");
                }
                options.chinese = language == "zh";
            }
            else if (arg == "--page")
            {
                const auto page = value();
                const std::array names = {"task", "overview", "history", "optimizers", "logs"};
                auto it = std::find(names.begin(), names.end(), page);
                if (it == names.end())
                {
                    throw std::invalid_argument("Unknown page: " + page);
                }
                options.page = Page(it - names.begin());
            }
            else if (!arg.starts_with('-') && options.path.empty())
            {
                options.path = arg;
            }
            else
            {
                throw std::invalid_argument("Unexpected argument: " + arg);
            }
        }
        if ((options.attach && (options.create || options.edit)) ||
            (options.edit && (options.create || options.path.empty())))
        {
            throw std::invalid_argument("Use --new, --edit TASK or --attach RUN separately");
        }
        return options;
    }
}

int main(int argc, char **argv)
{
    using namespace ftxui;
    using namespace std::chrono_literals;
    try
    {
        if (argc == 2 && (std::string_view(argv[1]) == "--help" || std::string_view(argv[1]) == "-h"))
        {
            std::cout << help;
            return 0;
        }
        const auto options = parse(argc, argv);
        Monitor monitor(options);
        if (options.snapshot)
        {
            auto screen = Screen::Create(Dimension::Fixed(120), Dimension::Fixed(36));
            Render(screen, monitor.render(screen.dimx(), screen.dimy()));
            std::cout << screen.ToString() << '\n';
            return 0;
        }
#ifdef _WIN32
        const bool terminal = _isatty(0) && _isatty(1);
#else
        const bool terminal = isatty(0) && isatty(1);
#endif
        if (!terminal)
        {
            throw std::invalid_argument("Interactive terminal required. Use --snapshot for redirected output.");
        }
        {
            auto screen = ScreenInteractive::Fullscreen();
            screen.TrackMouse(false);
            auto app = Renderer(
                           [&]
                           {
                               auto size = Terminal::Size();
                               return monitor.render(size.dimx, size.dimy);
                           }) |
                       CatchEvent(
                           [&](const Event &event)
                           {
                               if (monitor.input(event))
                               {
                                   screen.Exit();
                               }
                               return true;
                           });
            Loop loop(&screen, app);
            auto next = std::chrono::steady_clock::now();
#ifndef _WIN32
            // Unwind the session so its Job also stops background workers on hangup.
            std::signal(SIGHUP, [](int) { hung_up = 1; });
#endif
            while (!loop.HasQuitted())
            {
#ifndef _WIN32
                if (hung_up)
                {
                    break;
                }
#endif
                if (monitor.stopping() || std::chrono::steady_clock::now() >= next)
                {
                    monitor.refresh();
                    screen.PostEvent(Event::Custom);
                    next = std::chrono::steady_clock::now() + 750ms;
                }
                loop.RunOnce();
                std::this_thread::sleep_for(25ms);
            }
        }
        if (!monitor.result().empty())
        {
            std::cout << "Result: " << morphopt::detail::utf8(monitor.result()) << '\n';
        }
    }
    catch (const std::exception &error)
    {
        std::cerr << "morphopt-tui: " << error.what() << '\n';
        return 1;
    }
}
