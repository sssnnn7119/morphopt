#pragma once

namespace morphopt::gui
{
    /// Shared camera, light and surface preferences. A flight window uses a private perspective copy.
    struct RenderSettings
    {
        bool parallel = true;
        double intensity = 1.;
        double ambient = .17;
        double diffuse = .78;
        double specular = .24;
        double power = 30.;
        bool smooth = true;
        bool lightTheme = false;

        static RenderSettings read();
        void save() const;
    };
}
