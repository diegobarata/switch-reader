#pragma once

#include <string>

namespace sr {

// Paper Mode presets: automatic calibration of theme, brightness, blue-light, dimmer, contrast & matte grain.
// Adjusting any setting manually switches paperMode back to 0 (Manual) without locking the user out.
enum class PaperMode : int {
    Manual     = 0,
    PaperDay   = 1,
    PaperNight = 2
};

struct AppConfig {
    std::string serverUrl = "http://192.168.1.8:8080";
    std::string apiKey;

    // 0..5 (see Theme.hpp)
    int themeIndex = 0;

    // v2.0 Paper Simulation Mode
    int paperMode = 0;          // 0=Manual, 1=Papel Dia, 2=Papel Noite
    float contrast = 1.00f;     // 0.75 .. 1.15 (optical ink contrast)
    bool paperTexture = false;  // Matte paper fiber micro-grain + page edge shading

    // Typography & Layout
    int fontSize = 24;          // 16 .. 44
    float lineHeight = 1.50f;   // 1.25 .. 2.00
    int marginH = 64;           // 24 .. 120
    bool twoColumns = false;    // Only applied in landscape (0°)
    int rotation = 0;           // 0, 90, 270
    bool showHudFooter = true;
    bool showLineNumbers = false;

    // Light Control (Hardware + Software)
    float brightness = 0.70f;     // 0.0 .. 1.0
    bool autoBrightness = false;
    float softwareDimmer = 0.0f;  // 0.0 .. 0.65
    float warmFilter = 0.0f;      // 0.0 .. 0.55 (blue-light filter)

    // Power
    int autoSleepMinutes = 10;    // 5, 10, 15, 30 (0 = system default)

    void applyPaperPreset(PaperMode mode);

    bool load(const std::string& path);
    bool save(const std::string& path) const;
};

} // namespace sr
