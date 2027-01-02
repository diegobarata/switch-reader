#pragma once

#include <cstdint>
#include <string>

namespace sr {

class IPlatform {
public:
    virtual ~IPlatform() = default;

    virtual bool init() = 0;
    virtual void shutdown() = 0;
    virtual bool shouldQuit() const = 0;
    virtual bool hasFocus() const = 0;

    // Directories always end with '/'
    virtual std::string dataDir() const = 0;
    virtual std::string booksDir() const = 0;
    virtual std::string coversDir() const = 0;
    virtual std::string romfsDir() const = 0;

    // Hardware brightness control (0.0 .. 1.0)
    virtual float getHardwareBrightness() const = 0;
    virtual bool setHardwareBrightness(float level01) = 0;
    virtual bool isAutoBrightnessEnabled() const = 0;
    virtual bool setAutoBrightness(bool enabled) = 0;

    // Power / system info
    virtual int getBatteryPercent() const = 0;
    virtual bool isBatteryCharging() const = 0;
    virtual void setAutoSleepDisabled(bool disabled) = 0;
    virtual bool isAppletMode() const = 0;
    virtual uint64_t getFreeSpaceBytes() const = 0;

    // Native text prompt (swkbd on Switch, simulated fallback on desktop)
    // Returns true if user confirmed input, false if canceled.
    virtual bool promptText(
        const std::string& header,
        const std::string& guide,
        const std::string& initial,
        std::string& outText,
        bool isPassword = false,
        int maxLen = 256
    ) = 0;

    // Log helper
    virtual void log(const std::string& msg) const = 0;
};

IPlatform* createPlatform();

} // namespace sr
