#pragma once

#include "../core/Config.hpp"
#include "LibraryView.hpp"

#include <SDL2/SDL.h>
#include <functional>
#include <string>
#include <vector>

namespace sr {

class Renderer;
class IPlatform;
class ApiClient;

class SettingsView {
public:
    SettingsView(IPlatform& platform, ApiClient& api, AppConfig& config);

    void setOnBack(std::function<void()> cb) { onBack_ = std::move(cb); }
    void setStatus(const std::string& msg) { statusMsg_ = msg; }

    void onButton(LogicalButton btn);
    void onTap(int lx, int ly);
    void render(Renderer& r);

private:
    struct HitBox {
        SDL_Rect rect;
        std::function<void()> action;
    };

    IPlatform& platform_;
    ApiClient& api_;
    AppConfig& config_;
    int selectedRow_ = 0;
    std::string statusMsg_;
    std::vector<HitBox> hitBoxes_;
    std::vector<std::function<void()>> rowActions_;
    std::function<void()> onBack_;
};

} // namespace sr
