#pragma once

#include "../core/ApiClient.hpp"
#include "../core/Config.hpp"
#include "../core/Database.hpp"
#include "../render/Renderer.hpp"
#include "LibraryView.hpp"
#include "ReaderView.hpp"
#include "SettingsView.hpp"

#include <SDL2/SDL.h>
#include <cstdint>

namespace sr {

class IPlatform;

class App {
public:
    App();
    ~App();

    bool init();
    void run();
    void shutdown();

private:
    enum class Screen { Library, Reader, Settings };

    LogicalButton mapControllerButton(uint8_t sdlBtn) const;
    LogicalButton mapKey(SDL_Keycode key) const;
    void dispatchButton(LogicalButton btn);
    void handleApiResults();
    void updateAutoSleep(uint32_t nowMs);

    IPlatform* platform_ = nullptr;
    AppConfig config_;
    Database db_;
    ApiClient api_;
    Renderer renderer_;
    SDL_GameController* controller_ = nullptr;

    LibraryView* library_ = nullptr;
    ReaderView* reader_ = nullptr;
    SettingsView* settings_ = nullptr;

    Screen screen_ = Screen::Library;
    bool running_ = true;
    uint32_t lastActivityMs_ = 0;
    bool sleepDisabledState_ = false;
};

} // namespace sr
