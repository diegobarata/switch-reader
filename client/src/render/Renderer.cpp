#include "Renderer.hpp"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <algorithm>

namespace sr {

Renderer::~Renderer() {
    shutdown();
}

bool Renderer::init(const std::string& fontsDir) {
    SDL_SetHint(SDL_HINT_GAMECONTROLLER_USE_BUTTON_LABELS, "1");
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_TIMER) < 0) {
        return false;
    }

#ifdef __SWITCH__
    Uint32 winFlags = SDL_WINDOW_FULLSCREEN_DESKTOP;
#else
    Uint32 winFlags = SDL_WINDOW_SHOWN;
#endif

    window_ = SDL_CreateWindow(
        "Switch Reader",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        kScreenW,
        kScreenH,
        winFlags
    );
    if (!window_) return false;

    renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_) {
        renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!renderer_) return false;

    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);

    if (!atlas_.init(renderer_, fontsDir)) {
        return false;
    }

    recreateTarget();
    return target_ != nullptr;
}

void Renderer::shutdown() {
    clearCoverCache();
    atlas_.shutdown();
    if (target_) {
        SDL_DestroyTexture(target_);
        target_ = nullptr;
    }
    if (renderer_) {
        SDL_DestroyRenderer(renderer_);
        renderer_ = nullptr;
    }
    if (window_) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
    SDL_Quit();
}

void Renderer::setRotation(int degrees) {
    int norm = (degrees == 90 || degrees == 270) ? degrees : 0;
    if (norm == rotation_) return;
    rotation_ = norm;
    recreateTarget();
}

void Renderer::recreateTarget() {
    if (target_) {
        SDL_DestroyTexture(target_);
        target_ = nullptr;
    }
    if (rotation_ == 90 || rotation_ == 270) {
        logicalW_ = kScreenH; // 720
        logicalH_ = kScreenW; // 1280
    } else {
        logicalW_ = kScreenW; // 1280
        logicalH_ = kScreenH; // 720
    }
    if (renderer_) {
        target_ = SDL_CreateTexture(
            renderer_,
            SDL_PIXELFORMAT_RGBA8888,
            SDL_TEXTUREACCESS_TARGET,
            logicalW_,
            logicalH_
        );
    }
}

void Renderer::mapPhysicalToLogical(int px, int py, int& lx, int& ly) const {
    if (rotation_ == 90) {
        // Logical canvas rotated +90° clockwise on screen
        lx = py;
        ly = (kScreenW - 1) - px;
    } else if (rotation_ == 270) {
        // Logical canvas rotated 270° (-90°) on screen
        lx = (kScreenH - 1) - py;
        ly = px;
    } else {
        lx = px;
        ly = py;
    }
    lx = std::clamp(lx, 0, logicalW_ - 1);
    ly = std::clamp(ly, 0, logicalH_ - 1);
}

void Renderer::beginFrame(Color bg) {
    SDL_SetRenderTarget(renderer_, target_);
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer_, bg.r, bg.g, bg.b, bg.a);
    SDL_RenderClear(renderer_);
}

void Renderer::endFrame(float softwareDimmer, float warmFilter) {
    // Software Dimmer & Warm Night Filter applied on top of logical frame
    if (warmFilter > 0.005f) {
        uint8_t a = static_cast<uint8_t>(std::clamp(warmFilter, 0.0f, 0.55f) * 255.0f);
        SDL_SetRenderDrawColor(renderer_, 255, 138, 36, a);
        SDL_Rect full {0, 0, logicalW_, logicalH_};
        SDL_RenderFillRect(renderer_, &full);
    }
    if (softwareDimmer > 0.005f) {
        uint8_t a = static_cast<uint8_t>(std::clamp(softwareDimmer, 0.0f, 0.70f) * 255.0f);
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, a);
        SDL_Rect full {0, 0, logicalW_, logicalH_};
        SDL_RenderFillRect(renderer_, &full);
    }

    SDL_SetRenderTarget(renderer_, nullptr);
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);

    if (rotation_ == 0) {
        SDL_RenderCopy(renderer_, target_, nullptr, nullptr);
    } else {
        SDL_Rect dst {
            (kScreenW - logicalW_) / 2,
            (kScreenH - logicalH_) / 2,
            logicalW_,
            logicalH_
        };
        SDL_RenderCopyEx(renderer_, target_, nullptr, &dst, static_cast<double>(rotation_), nullptr, SDL_FLIP_NONE);
    }
    SDL_RenderPresent(renderer_);
}

void Renderer::fillRect(const SDL_Rect& r, Color c) {
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    SDL_RenderFillRect(renderer_, &r);
}

void Renderer::drawRect(const SDL_Rect& r, Color c) {
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    SDL_RenderDrawRect(renderer_, &r);
}

void Renderer::drawLine(int x1, int y1, int x2, int y2, Color c) {
    SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a);
    SDL_RenderDrawLine(renderer_, x1, y1, x2, y2);
}

SDL_Texture* Renderer::loadCover(const std::string& path) {
    if (path.empty()) return nullptr;
    auto it = coverTextures_.find(path);
    if (it != coverTextures_.end()) return it->second;

    int w = 0, h = 0, ch = 0;
    unsigned char* pixels = stbi_load(path.c_str(), &w, &h, &ch, 4);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        return nullptr;
    }

    SDL_Texture* tex = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (tex) {
        SDL_UpdateTexture(tex, nullptr, pixels, w * 4);
        coverTextures_[path] = tex;
    }
    stbi_image_free(pixels);
    return tex;
}

void Renderer::clearCoverCache() {
    for (auto& kv : coverTextures_) {
        if (kv.second) SDL_DestroyTexture(kv.second);
    }
    coverTextures_.clear();
}

} // namespace sr
