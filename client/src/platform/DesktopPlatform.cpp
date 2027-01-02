#ifndef __SWITCH__

#include "IPlatform.hpp"

#include <SDL2/SDL.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <iostream>

namespace fs = std::filesystem;

namespace sr {

class DesktopPlatform final : public IPlatform {
public:
    bool init() override {
        std::error_code ec;
        fs::create_directories(dataDir() + "data", ec);
        fs::create_directories(booksDir(), ec);
        fs::create_directories(coversDir(), ec);
        fs::create_directories(dataDir() + "data/logs", ec);
        return true;
    }

    void shutdown() override {}
    bool shouldQuit() const override { return false; }
    bool hasFocus() const override { return SDL_GetKeyboardFocus() != nullptr; }

    std::string dataDir() const override { return "./sandbox_sd/"; }
    std::string booksDir() const override { return "./sandbox_sd/books/"; }
    std::string coversDir() const override { return "./sandbox_sd/cache/covers/"; }
    std::string romfsDir() const override { return "./romfs/"; }

    float getHardwareBrightness() const override { return brightness_; }
    bool setHardwareBrightness(float level01) override {
        brightness_ = std::clamp(level01, 0.0f, 1.0f);
        autoBrightness_ = false;
        return true;
    }

    bool isAutoBrightnessEnabled() const override { return autoBrightness_; }
    bool setAutoBrightness(bool enabled) override {
        autoBrightness_ = enabled;
        return true;
    }

    int getBatteryPercent() const override { return 88; }
    bool isBatteryCharging() const override { return false; }
    void setAutoSleepDisabled(bool) override {}
    bool isAppletMode() const override { return false; }

    uint64_t getFreeSpaceBytes() const override {
        std::error_code ec;
        auto sp = fs::space(dataDir(), ec);
        return ec ? 0 : static_cast<uint64_t>(sp.available);
    }

    bool promptText(
        const std::string& header,
        const std::string& guide,
        const std::string& initial,
        std::string& outText,
        bool,
        int
    ) override {
        // Desktop simulator accepts console input if stdin is interactive; otherwise keeps initial
        std::cout << "\n[INPUT] " << header << " (" << guide << ") [atual: " << initial << "]: " << std::flush;
        std::string line;
        if (!std::getline(std::cin, line)) return false;
        outText = line.empty() ? initial : line;
        return true;
    }

    void log(const std::string& msg) const override {
        std::fprintf(stderr, "[SR] %s\n", msg.c_str());
    }

private:
    float brightness_ = 0.75f;
    bool autoBrightness_ = false;
};

IPlatform* createPlatform() {
    return new DesktopPlatform();
}

} // namespace sr

#endif // __SWITCH__
