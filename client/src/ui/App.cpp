#include "App.hpp"

#include "../platform/IPlatform.hpp"
#include "../render/Theme.hpp"

#include <cstdio>

namespace sr {

App::App() = default;

App::~App() {
    shutdown();
}

bool App::init() {
    platform_ = createPlatform();
    if (!platform_ || !platform_->init()) return false;

    config_.load(platform_->dataDir() + "config.json");
    if (!renderer_.init(platform_->romfsDir() + "fonts/")) return false;
    renderer_.setRotation(config_.rotation);

    bool dbOpened = db_.open(platform_->dataDir() + "data/library.json");
    if (!dbOpened) {
        platform_->log("Falha ao abrir library.json");
    }

    // Apply initial brightness preference
    if (config_.autoBrightness) {
        platform_->setAutoBrightness(true);
    } else {
        platform_->setHardwareBrightness(config_.brightness);
    }

    api_.configure(config_.serverUrl, config_.apiKey);
    api_.start(platform_->romfsDir() + "cacert.pem");

    library_ = new LibraryView(*platform_, db_, api_, config_);
    reader_ = new ReaderView(*platform_, db_, api_, config_);
    settings_ = new SettingsView(*platform_, api_, config_);

    library_->setOnOpenBook([this](const BookRecord& b) {
        if (reader_->openBook(b, renderer_)) {
            screen_ = Screen::Reader;
        } else {
            library_->setStatus("Falha ao abrir arquivo EPUB.");
        }
    });
    library_->setOnOpenSettings([this]() { screen_ = Screen::Settings; });

    reader_->setOnCloseToLibrary([this]() {
        screen_ = Screen::Library;
        library_->refresh();
    });
    settings_->setOnBack([this]() {
        screen_ = Screen::Library;
        library_->refresh();
    });

    library_->scanLocalBooks();
    library_->refresh();
    if (!dbOpened) {
        library_->setStatus("Erro ao abrir biblioteca local no SD (library.json).");
    } else if (!config_.serverUrl.empty() && !config_.apiKey.empty()) {
        api_.enqueueFetchCatalog();
    }

    // Open first available game controller (Joy-Con / Pro Controller)
    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
        if (SDL_IsGameController(i)) {
            controller_ = SDL_GameControllerOpen(i);
            break;
        }
    }

    lastActivityMs_ = SDL_GetTicks();
    return true;
}

void App::shutdown() {
    if (reader_) {
        reader_->closeBook();
        delete reader_;
        reader_ = nullptr;
    }
    delete library_;
    library_ = nullptr;
    delete settings_;
    settings_ = nullptr;

    api_.stop();
    if (controller_) {
        SDL_GameControllerClose(controller_);
        controller_ = nullptr;
    }
    renderer_.shutdown();
    db_.close();
    if (platform_) {
        config_.save(platform_->dataDir() + "config.json");
        platform_->shutdown();
        delete platform_;
        platform_ = nullptr;
    }
}

LogicalButton App::mapControllerButton(uint8_t sdlBtn) const {
    // Rotate D-pad directions to match screen orientation (0/90/270)
    auto rotateDir = [&](LogicalButton dir) -> LogicalButton {
        if (config_.rotation == 90) {
            if (dir == LogicalButton::Up) return LogicalButton::Right;
            if (dir == LogicalButton::Right) return LogicalButton::Down;
            if (dir == LogicalButton::Down) return LogicalButton::Left;
            if (dir == LogicalButton::Left) return LogicalButton::Up;
        } else if (config_.rotation == 270) {
            if (dir == LogicalButton::Up) return LogicalButton::Left;
            if (dir == LogicalButton::Left) return LogicalButton::Down;
            if (dir == LogicalButton::Down) return LogicalButton::Right;
            if (dir == LogicalButton::Right) return LogicalButton::Up;
        }
        return dir;
    };

    switch (sdlBtn) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: return rotateDir(LogicalButton::Up);
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return rotateDir(LogicalButton::Down);
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return rotateDir(LogicalButton::Left);
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return rotateDir(LogicalButton::Right);
        case SDL_CONTROLLER_BUTTON_A: return LogicalButton::Confirm;
        case SDL_CONTROLLER_BUTTON_B: return LogicalButton::Back;
        case SDL_CONTROLLER_BUTTON_X: return LogicalButton::HighlightMode;
        case SDL_CONTROLLER_BUTTON_Y: return LogicalButton::MenuHud;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return LogicalButton::PagePrev;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return LogicalButton::PageNext;
        case SDL_CONTROLLER_BUTTON_BACK: return LogicalButton::QuickDrawer; // Minus (-)
        case SDL_CONTROLLER_BUTTON_START: return LogicalButton::Exit;       // Plus (+)
        case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return LogicalButton::Rotate;
        default: return LogicalButton::MenuHud;
    }
}

LogicalButton App::mapKey(SDL_Keycode key) const {
    switch (key) {
        case SDLK_UP: case SDLK_w: return LogicalButton::Up;
        case SDLK_DOWN: case SDLK_s: return LogicalButton::Down;
        case SDLK_LEFT: case SDLK_a: return LogicalButton::Left;
        case SDLK_RIGHT: case SDLK_d: return LogicalButton::Right;
        case SDLK_RETURN: case SDLK_SPACE: return LogicalButton::Confirm;
        case SDLK_ESCAPE: case SDLK_BACKSPACE: return LogicalButton::Back;
        case SDLK_PAGEUP: case SDLK_q: return LogicalButton::PagePrev;
        case SDLK_PAGEDOWN: case SDLK_e: return LogicalButton::PageNext;
        case SDLK_h: return LogicalButton::HighlightMode;
        case SDLK_m: case SDLK_y: return LogicalButton::MenuHud;
        case SDLK_t: return LogicalButton::QuickDrawer;
        case SDLK_r: return LogicalButton::Rotate;
        default: return LogicalButton::MenuHud;
    }
}

void App::dispatchButton(LogicalButton btn) {
    if (screen_ == Screen::Library) {
        if (btn == LogicalButton::Exit) {
            running_ = false;
            return;
        }
        if (btn == LogicalButton::Rotate) {
            int next = (config_.rotation == 0) ? 90 : (config_.rotation == 90 ? 270 : 0);
            config_.rotation = next;
            renderer_.setRotation(next);
            return;
        }
        library_->onButton(btn);
    } else if (screen_ == Screen::Reader) {
        reader_->onButton(btn, renderer_);
    } else if (screen_ == Screen::Settings) {
        settings_->onButton(btn);
    }
}

void App::handleApiResults() {
    auto results = api_.pollResults();
    for (const auto& res : results) {
        switch (res.kind) {
            case ApiResult::Kind::Health:
                settings_->setStatus(res.ok ? "Conectado ao servidor!" : ("Falha: " + res.error));
                break;
            case ApiResult::Kind::Catalog:
                if (res.ok) {
                    for (const auto& b : res.catalog) {
                        db_.upsertRemoteBook(b);
                        if (!b.progressUpdatedAt.empty()) {
                            db_.applyRemoteProgress(b.id, b.chapterIdx, b.charOffset, b.percent, b.progressUpdatedAt);
                        }
                        if (b.hasCover) {
                            std::string cp = platform_->coversDir() + b.id + ".jpg";
                            FILE* check = std::fopen(cp.c_str(), "rb");
                            if (!check) api_.enqueueDownloadCover(b.id, cp);
                            else std::fclose(check);
                        }
                    }
                    library_->refresh();
                    library_->setStatus("Catálogo atualizado: " + std::to_string(res.catalog.size()) + " livro(s).");
                } else {
                    library_->setStatus("Erro ao sincronizar: " + res.error);
                }
                break;
            case ApiResult::Kind::CoverDownloaded:
                if (res.ok) {
                    ApiClient::enforceCoverCacheLru(platform_->coversDir());
                }
                break;
            case ApiResult::Kind::BookDownloaded:
                if (res.ok) {
                    db_.markBookDownloaded(res.bookId, res.localPath, res.fileSize);
                    library_->refresh();
                    library_->setStatus("Livro pronto para leitura offline!");
                } else {
                    library_->setStatus("Falha no download: " + res.error);
                }
                break;
            case ApiResult::Kind::ProgressSynced:
                if (res.ok) {
                    db_.markProgressSynced(res.bookId);
                    if (!res.remoteUpdatedAt.empty()) {
                        db_.applyRemoteProgress(res.bookId, res.remoteChapterIdx, res.remoteCharOffset, res.remotePercent, res.remoteUpdatedAt);
                    }
                }
                break;
            case ApiResult::Kind::HighlightsSynced:
                if (res.ok) {
                    db_.markHighlightsSynced(res.pushedHighlightUuids);
                    for (const auto& h : res.remoteHighlights) {
                        db_.upsertHighlight(h);
                    }
                }
                break;
        }
    }
}

void App::updateAutoSleep(uint32_t nowMs) {
    bool shouldDisable = false;
    if (screen_ == Screen::Reader && config_.autoSleepMinutes > 0) {
        uint32_t idleMs = nowMs - lastActivityMs_;
        uint32_t limitMs = static_cast<uint32_t>(config_.autoSleepMinutes) * 60U * 1000U;
        shouldDisable = (idleMs < limitMs);
    }
    if (shouldDisable != sleepDisabledState_) {
        sleepDisabledState_ = shouldDisable;
        platform_->setAutoSleepDisabled(shouldDisable);
    }
}

void App::run() {
    while (running_ && !platform_->shouldQuit()) {
        SDL_Event ev;
        // Adaptive wait for OLED battery savings: idle wakes every 80ms (faster when downloading)
        int waitMs = api_.isBusy() ? 32 : 80;
        if (SDL_WaitEventTimeout(&ev, waitMs)) {
            do {
                switch (ev.type) {
                    case SDL_QUIT:
                        running_ = false;
                        break;
                    case SDL_CONTROLLERDEVICEADDED:
                        if (!controller_ && SDL_IsGameController(ev.cdevice.which)) {
                            controller_ = SDL_GameControllerOpen(ev.cdevice.which);
                        }
                        break;
                    case SDL_CONTROLLERBUTTONDOWN:
                        lastActivityMs_ = SDL_GetTicks();
                        dispatchButton(mapControllerButton(ev.cbutton.button));
                        break;
                    case SDL_KEYDOWN:
                        lastActivityMs_ = SDL_GetTicks();
                        if (ev.key.keysym.sym == SDLK_F11) break;
                        dispatchButton(mapKey(ev.key.keysym.sym));
                        break;
                    case SDL_FINGERDOWN: {
                        lastActivityMs_ = SDL_GetTicks();
                        int lx = 0, ly = 0;
                        renderer_.mapPhysicalToLogical(
                            static_cast<int>(ev.tfinger.x * Renderer::kScreenW),
                            static_cast<int>(ev.tfinger.y * Renderer::kScreenH),
                            lx, ly
                        );
                        if (screen_ == Screen::Reader) reader_->onTouchDown(lx, ly);
                        else if (screen_ == Screen::Library) library_->onTap(lx, ly);
                        else if (screen_ == Screen::Settings) settings_->onTap(lx, ly);
                        break;
                    }
                    case SDL_FINGERMOTION: {
                        lastActivityMs_ = SDL_GetTicks();
                        int lx = 0, ly = 0;
                        renderer_.mapPhysicalToLogical(
                            static_cast<int>(ev.tfinger.x * Renderer::kScreenW),
                            static_cast<int>(ev.tfinger.y * Renderer::kScreenH),
                            lx, ly
                        );
                        if (screen_ == Screen::Reader) reader_->onTouchMove(lx, ly, renderer_);
                        break;
                    }
                    case SDL_FINGERUP: {
                        lastActivityMs_ = SDL_GetTicks();
                        int lx = 0, ly = 0;
                        renderer_.mapPhysicalToLogical(
                            static_cast<int>(ev.tfinger.x * Renderer::kScreenW),
                            static_cast<int>(ev.tfinger.y * Renderer::kScreenH),
                            lx, ly
                        );
                        if (screen_ == Screen::Reader) reader_->onTouchUp(lx, ly, renderer_);
                        break;
                    }
#ifndef __SWITCH__
                    case SDL_MOUSEBUTTONDOWN: {
                        lastActivityMs_ = SDL_GetTicks();
                        int lx = 0, ly = 0;
                        renderer_.mapPhysicalToLogical(ev.button.x, ev.button.y, lx, ly);
                        if (screen_ == Screen::Reader) reader_->onTouchDown(lx, ly);
                        else if (screen_ == Screen::Library) library_->onTap(lx, ly);
                        else if (screen_ == Screen::Settings) settings_->onTap(lx, ly);
                        break;
                    }
                    case SDL_MOUSEMOTION: {
                        if (ev.motion.state & SDL_BUTTON_LMASK) {
                            int lx = 0, ly = 0;
                            renderer_.mapPhysicalToLogical(ev.motion.x, ev.motion.y, lx, ly);
                            if (screen_ == Screen::Reader) reader_->onTouchMove(lx, ly, renderer_);
                        }
                        break;
                    }
                    case SDL_MOUSEBUTTONUP: {
                        int lx = 0, ly = 0;
                        renderer_.mapPhysicalToLogical(ev.button.x, ev.button.y, lx, ly);
                        if (screen_ == Screen::Reader) reader_->onTouchUp(lx, ly, renderer_);
                        break;
                    }
#endif
                    default:
                        break;
                }
            } while (SDL_PollEvent(&ev));
        }

        uint32_t now = SDL_GetTicks();
        handleApiResults();
        updateAutoSleep(now);
        if (screen_ == Screen::Reader) reader_->onTick(now, renderer_);

        const OledTheme& th = getTheme(config_.themeIndex);
        renderer_.beginFrame(th.bg);
        if (screen_ == Screen::Library) library_->render(renderer_);
        else if (screen_ == Screen::Reader) reader_->render(renderer_);
        else if (screen_ == Screen::Settings) settings_->render(renderer_);
        renderer_.endFrame(config_.softwareDimmer, config_.warmFilter);
    }
}

} // namespace sr
