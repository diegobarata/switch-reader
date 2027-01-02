#ifdef __SWITCH__

#include "IPlatform.hpp"

#include <switch.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <sys/statvfs.h>

namespace sr {

namespace {
void ensureDirRecursive(const std::string& path) {
    if (path.empty()) return;
    // Skip devoptab mount prefix such as "sdmc:/"
    size_t start = 0;
    size_t colon = path.find(":/");
    if (colon != std::string::npos) {
        start = colon + 2;
    } else if (path[0] == '/') {
        start = 1;
    }
    for (size_t pos = start; pos <= path.size(); ++pos) {
        if (pos == path.size() || path[pos] == '/') {
            if (pos > start) {
                std::string sub = path.substr(0, pos);
                mkdir(sub.c_str(), 0777);
            }
        }
    }
}
} // namespace

class SwitchPlatform final : public IPlatform {
public:
    bool init() override {
        romfsOk_ = R_SUCCEEDED(romfsInit());
        socketOk_ = R_SUCCEEDED(socketInitializeDefault());

        if (R_SUCCEEDED(lblInitialize())) {
            lblOk_ = true;
            lblGetCurrentBrightnessSetting(&initialBrightness_);
            lblIsAutoBrightnessControlEnabled(&initialAuto_);
            currentBrightness_ = initialBrightness_;
            autoBrightness_ = initialAuto_;
        }

        if (R_SUCCEEDED(psmInitialize())) {
            psmOk_ = true;
        }

        AppletType at = appletGetAppletType();
        appletMode_ = (at == AppletType_LibraryApplet || at == AppletType_SystemApplet ||
                       at == AppletType_OverlayApplet);

        ensureDirRecursive(dataDir());
        ensureDirRecursive(dataDir() + "data");
        ensureDirRecursive(dataDir() + "data/logs");
        ensureDirRecursive(booksDir());
        ensureDirRecursive(dataDir() + "cache");
        ensureDirRecursive(coversDir());

        return true;
    }

    void shutdown() override {
        setAutoSleepDisabled(false);

        if (lblOk_) {
            // Restaura o estado original do usuário ao sair do aplicativo
            lblSetCurrentBrightnessSetting(initialBrightness_);
            if (initialAuto_) {
                lblEnableAutoBrightnessControl();
            } else {
                lblDisableAutoBrightnessControl();
            }
            lblExit();
            lblOk_ = false;
        }

        if (psmOk_) {
            psmExit();
            psmOk_ = false;
        }

        if (socketOk_) {
            socketExit();
            socketOk_ = false;
        }

        if (romfsOk_) {
            romfsExit();
            romfsOk_ = false;
        }
    }

    bool shouldQuit() const override {
        return !appletMainLoop();
    }

    bool hasFocus() const override {
        return appletGetFocusState() == AppletFocusState_InFocus;
    }

    std::string dataDir() const override { return "sdmc:/switch/switch-reader/"; }
    std::string booksDir() const override { return "sdmc:/switch/switch-reader/books/"; }
    std::string coversDir() const override { return "sdmc:/switch/switch-reader/cache/covers/"; }
    std::string romfsDir() const override { return "romfs:/"; }

    float getHardwareBrightness() const override {
        if (lblOk_) {
            float val = currentBrightness_;
            if (R_SUCCEEDED(lblGetCurrentBrightnessSetting(&val))) {
                return std::clamp(val, 0.0f, 1.0f);
            }
        }
        return currentBrightness_;
    }

    bool setHardwareBrightness(float level01) override {
        level01 = std::clamp(level01, 0.0f, 1.0f);
        currentBrightness_ = level01;
        if (!lblOk_) return false;
        // Evita que o sensor de luz ambiente BH1730 sobrescreva o ajuste manual
        lblDisableAutoBrightnessControl();
        autoBrightness_ = false;
        return R_SUCCEEDED(lblSetCurrentBrightnessSetting(level01));
    }

    bool isAutoBrightnessEnabled() const override {
        if (lblOk_) {
            bool enabled = autoBrightness_;
            if (R_SUCCEEDED(lblIsAutoBrightnessControlEnabled(&enabled))) {
                return enabled;
            }
        }
        return autoBrightness_;
    }

    bool setAutoBrightness(bool enabled) override {
        autoBrightness_ = enabled;
        if (!lblOk_) return false;
        if (enabled) {
            return R_SUCCEEDED(lblEnableAutoBrightnessControl());
        }
        return R_SUCCEEDED(lblDisableAutoBrightnessControl());
    }

    int getBatteryPercent() const override {
        if (!psmOk_) return 100;
        u32 pct = 100;
        if (R_SUCCEEDED(psmGetBatteryChargePercentage(&pct))) {
            return static_cast<int>(std::min<u32>(pct, 100));
        }
        return 100;
    }

    bool isBatteryCharging() const override {
        if (!psmOk_) return false;
        PsmChargerType charger = PsmChargerType_Unconnected;
        if (R_SUCCEEDED(psmGetChargerType(&charger))) {
            return charger != PsmChargerType_Unconnected;
        }
        return false;
    }

    void setAutoSleepDisabled(bool disabled) override {
        appletSetAutoSleepDisabled(disabled);
    }

    bool isAppletMode() const override {
        return appletMode_;
    }

    uint64_t getFreeSpaceBytes() const override {
        struct statvfs st {};
        if (statvfs("sdmc:/", &st) == 0) {
            return static_cast<uint64_t>(st.f_bavail) * static_cast<uint64_t>(st.f_frsize);
        }
        return 0;
    }

    bool promptText(
        const std::string& header,
        const std::string& guide,
        const std::string& initial,
        std::string& outText,
        bool isPassword,
        int maxLen
    ) override {
        SwkbdConfig kbd;
        Result rc = swkbdCreate(&kbd, 0);
        if (R_FAILED(rc)) return false;

        swkbdConfigMakePresetDefault(&kbd);
        if (isPassword) {
            swkbdConfigSetPasswordFlag(&kbd, 1);
        }
        swkbdConfigSetStringLenMax(&kbd, static_cast<u32>(std::clamp(maxLen, 16, 500)));
        if (!header.empty()) swkbdConfigSetHeaderText(&kbd, header.c_str());
        if (!guide.empty()) swkbdConfigSetGuideText(&kbd, guide.c_str());
        if (!initial.empty()) swkbdConfigSetInitialText(&kbd, initial.c_str());

        std::string buf(static_cast<size_t>(std::clamp(maxLen, 16, 500)) + 1, '\0');
        rc = swkbdShow(&kbd, buf.data(), buf.size());
        swkbdClose(&kbd);

        if (R_FAILED(rc)) return false;
        outText = std::string(buf.c_str());
        return true;
    }

    void log(const std::string& msg) const override {
        FILE* f = std::fopen("sdmc:/switch/switch-reader/data/logs/app.log", "a");
        if (f) {
            std::fprintf(f, "%s\n", msg.c_str());
            std::fclose(f);
        }
    }

private:
    bool romfsOk_ = false;
    bool socketOk_ = false;
    bool lblOk_ = false;
    bool psmOk_ = false;
    bool appletMode_ = false;
    float initialBrightness_ = 0.5f;
    float currentBrightness_ = 0.5f;
    bool initialAuto_ = false;
    bool autoBrightness_ = false;
};

IPlatform* createPlatform() {
    return new SwitchPlatform();
}

} // namespace sr

#endif // __SWITCH__
