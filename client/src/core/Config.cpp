#include "Config.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <fstream>

using json = nlohmann::json;

namespace sr {

bool AppConfig::load(const std::string& path) {
    std::ifstream in(path);
    if (!in.is_open()) return false;

    try {
        json j;
        in >> j;
        if (j.contains("server_url") && j["server_url"].is_string()) serverUrl = j["server_url"].get<std::string>();
        if (j.contains("api_key") && j["api_key"].is_string()) apiKey = j["api_key"].get<std::string>();
        if (j.contains("theme_index")) themeIndex = std::clamp(j["theme_index"].get<int>(), 0, 3);
        if (j.contains("font_size")) fontSize = std::clamp(j["font_size"].get<int>(), 16, 44);
        if (j.contains("line_height")) lineHeight = std::clamp(j["line_height"].get<float>(), 1.25f, 2.0f);
        if (j.contains("margin_h")) marginH = std::clamp(j["margin_h"].get<int>(), 24, 120);
        if (j.contains("two_columns")) twoColumns = j["two_columns"].get<bool>();
        if (j.contains("rotation")) {
            int r = j["rotation"].get<int>();
            rotation = (r == 90 || r == 270) ? r : 0;
        }
        if (j.contains("show_hud_footer")) showHudFooter = j["show_hud_footer"].get<bool>();
        if (j.contains("brightness")) brightness = std::clamp(j["brightness"].get<float>(), 0.0f, 1.0f);
        if (j.contains("auto_brightness")) autoBrightness = j["auto_brightness"].get<bool>();
        if (j.contains("software_dimmer")) softwareDimmer = std::clamp(j["software_dimmer"].get<float>(), 0.0f, 0.65f);
        if (j.contains("warm_filter")) warmFilter = std::clamp(j["warm_filter"].get<float>(), 0.0f, 0.50f);
        if (j.contains("auto_sleep_minutes")) autoSleepMinutes = std::clamp(j["auto_sleep_minutes"].get<int>(), 0, 60);
        return true;
    } catch (...) {
        return false;
    }
}

bool AppConfig::save(const std::string& path) const {
    json j = {
        {"server_url", serverUrl},
        {"api_key", apiKey},
        {"theme_index", themeIndex},
        {"font_size", fontSize},
        {"line_height", lineHeight},
        {"margin_h", marginH},
        {"two_columns", twoColumns},
        {"rotation", rotation},
        {"show_hud_footer", showHudFooter},
        {"brightness", brightness},
        {"auto_brightness", autoBrightness},
        {"software_dimmer", softwareDimmer},
        {"warm_filter", warmFilter},
        {"auto_sleep_minutes", autoSleepMinutes}
    };

    std::ofstream out(path, std::ios::trunc);
    if (!out.is_open()) return false;
    out << j.dump(2);
    return out.good();
}

} // namespace sr
