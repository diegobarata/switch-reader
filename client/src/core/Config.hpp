#pragma once

#include <string>

namespace sr {

struct AppConfig {
    std::string serverUrl = "http://192.168.0.10:8080";
    std::string apiKey;

    // OLED Themes: 0=Carvão (Anti-Smear), 1=Preto Puro, 2=Noturno Âmbar, 3=Sépia
    int themeIndex = 0;

    // Typography & Layout
    int fontSize = 24;        // 16 .. 44
    float lineHeight = 1.50f; // 1.25 .. 2.00
    int marginH = 64;         // 24 .. 120
    bool twoColumns = false;  // Only applied in landscape (0°)
    int rotation = 0;         // 0, 90, 270
    bool showHudFooter = true;

    // Light Control (Hardware + Software)
    float brightness = 0.70f;     // 0.0 .. 1.0
    bool autoBrightness = false;
    float softwareDimmer = 0.0f;  // 0.0 .. 0.65
    float warmFilter = 0.0f;      // 0.0 .. 0.50

    // Power
    int autoSleepMinutes = 10;    // 5, 10, 15, 30 (0 = system default)

    bool load(const std::string& path);
    bool save(const std::string& path) const;
};

} // namespace sr
