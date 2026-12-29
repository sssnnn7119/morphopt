#pragma once
#include <ftxui/dom/elements.hpp>
#include <ftxui/screen/string.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

namespace morphopt::tui
{
    using namespace ftxui;

    inline const auto background = Color::RGB(15, 21, 31);
    inline const auto surface = Color::RGB(22, 31, 45);
    inline const auto line = Color::RGB(57, 76, 100);
    inline const auto selection = Color::RGB(35, 65, 95);
    inline const auto white = Color::RGB(225, 234, 245);
    inline const auto muted = Color::RGB(154, 175, 199);
    inline const auto teal = Color::RGB(79, 217, 193);
    inline const auto blue = Color::RGB(117, 181, 255);
    inline const auto amber = Color::RGB(255, 193, 105);
    inline const auto red = Color::RGB(255, 127, 119);

    /// Keep filenames, user metrics and solver messages as inert terminal text.
    inline Element label(std::string s, Color ink = white)
    {
        for (auto &c : s)
        {
            if (static_cast<unsigned char>(c) < 32 || c == 127)
            {
                c = ' ';
            }
        }
        return text(std::move(s)) | color(ink);
    }

    // Paths and expressions can contain long identifiers without spaces.
    inline Element wrapped(const std::string &s, int width, Color ink)
    {
        if (string_width(s) <= width)
        {
            return label(s, ink);
        }
        Elements lines;
        std::string line;
        int cells = 0;
        for (const auto &glyph : Utf8ToGlyphs(s))
        {
            if (glyph.empty())
            {
                continue;
            }
            const int span = string_width(glyph);
            if (cells + span > width)
            {
                const auto space = line.find_last_of(' ');
                const auto end = space == std::string::npos || !space ? line.size() : space + 1;
                lines.push_back(label(line.substr(0, end), ink));
                line.erase(0, end);
                cells = string_width(line);
            }
            line += glyph;
            cells += span;
        }
        lines.push_back(label(line, ink));
        return vbox(std::move(lines));
    }

    inline Element panel(std::string name, Element content)
    {
        return window(label(" " + name + " ", blue) | bold, std::move(content)) | color(line) | bgcolor(surface);
    }

    inline Element shortcut(std::string key, std::string description)
    {
        return hbox({label(" " + key + " ", teal) | bold, label(description + " ", muted)});
    }

    inline std::string fmt(double n)
    {
        return std::isfinite(n) ? std::format("{:.6g}", n) : "—";
    }

    inline Element field(std::string value, int width, Color ink = white)
    {
        return label(std::move(value), ink) | align_right | size(WIDTH, EQUAL, width);
    }

    inline Element scrolling(Elements lines, int active, bool highlight = true)
    {
        if (lines.empty())
        {
            return label("—", muted) | center | flex;
        }
        auto &line = lines[std::clamp(active, 0, int(lines.size()) - 1)];
        line = line | focus;
        if (highlight)
        {
            line = line | bgcolor(selection);
        }
        return vbox(std::move(lines)) | vscroll_indicator | yframe | flex;
    }
}
