#include "Renderer.hpp"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <algorithm>
#include <vector>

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
    Uint32 winFlags = SDL_WINDOW_FULLSCREEN;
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

    createPaperGrainTexture();
    recreateTarget();
    return target_ != nullptr;
}

void Renderer::shutdown() {
    clearCoverCache();
    atlas_.shutdown();
    if (paperTex_) {
        SDL_DestroyTexture(paperTex_);
        paperTex_ = nullptr;
    }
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

void Renderer::mapNormalizedToLogical(float nx, float ny, int& lx, int& ly) const {
    nx = std::clamp(nx, 0.0f, 1.0f);
    ny = std::clamp(ny, 0.0f, 1.0f);
    float fx = 0.0f;
    float fy = 0.0f;
    if (rotation_ == 90) {
        fx = ny * static_cast<float>(logicalW_);
        fy = (1.0f - nx) * static_cast<float>(logicalH_);
    } else if (rotation_ == 270) {
        fx = (1.0f - ny) * static_cast<float>(logicalW_);
        fy = nx * static_cast<float>(logicalH_);
    } else {
        fx = nx * static_cast<float>(logicalW_);
        fy = ny * static_cast<float>(logicalH_);
    }
    lx = std::clamp(static_cast<int>(fx), 0, logicalW_ - 1);
    ly = std::clamp(static_cast<int>(fy), 0, logicalH_ - 1);
}

void Renderer::mapPhysicalToLogical(int px, int py, int& lx, int& ly) const {
    int physW = kScreenW;
    int physH = kScreenH;
    if (window_) {
        SDL_GetWindowSize(window_, &physW, &physH);
    }
    float nx = (physW > 0) ? (static_cast<float>(px) / static_cast<float>(physW)) : 0.0f;
    float ny = (physH > 0) ? (static_cast<float>(py) / static_cast<float>(physH)) : 0.0f;
    mapNormalizedToLogical(nx, ny, lx, ly);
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
    SDL_RenderSetViewport(renderer_, nullptr);
    SDL_RenderSetClipRect(renderer_, nullptr);
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);

    int physW = kScreenW;
    int physH = kScreenH;
    SDL_GetRendererOutputSize(renderer_, &physW, &physH);

    if (rotation_ == 0) {
        SDL_Rect dst {0, 0, physW, physH};
        SDL_RenderCopy(renderer_, target_, nullptr, &dst);
    } else {
        // Fit rotated portrait texture (9:16) edge-to-edge across the entire physical 16:9 output
        SDL_Rect dst {
            (physW - physH) / 2,
            (physH - physW) / 2,
            physH,
            physW
        };
        SDL_Point center { dst.w / 2, dst.h / 2 };
        SDL_RenderCopyEx(renderer_, target_, nullptr, &dst, static_cast<double>(rotation_), &center, SDL_FLIP_NONE);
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

void Renderer::createPaperGrainTexture() {
    if (!renderer_) return;
    constexpr int kTile = 256;
    std::vector<uint32_t> pixels(static_cast<size_t>(kTile * kTile), 0);
    uint32_t state = 0x9E3779B9U;
    auto nextRand = [&state]() -> uint32_t {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    };

    for (int y = 0; y < kTile; ++y) {
        uint32_t rowFiber = (nextRand() & 0x7U);
        for (int x = 0; x < kTile; ++x) {
            uint32_t r = nextRand();
            // Subtle organic matte fiber grain (alpha 0..15)
            uint8_t grain = static_cast<uint8_t>((r & 0x0BU) + (rowFiber >> 1));
            bool lightSpeck = ((r >> 8) & 0x3U) == 0;
            uint8_t rgb = lightSpeck ? 245 : 28;
            // ABGR8888 layout (little-endian: R, G, B, A bytes -> uint32 0xAABBGGRR)
            pixels[static_cast<size_t>(y * kTile + x)] =
                (static_cast<uint32_t>(grain) << 24) |
                (static_cast<uint32_t>(rgb) << 16) |
                (static_cast<uint32_t>(rgb) << 8) |
                static_cast<uint32_t>(rgb);
        }
    }

    paperTex_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, kTile, kTile);
    if (paperTex_) {
        SDL_UpdateTexture(paperTex_, nullptr, pixels.data(), kTile * 4);
        SDL_SetTextureBlendMode(paperTex_, SDL_BLENDMODE_BLEND);
    }
}

void Renderer::drawPaperOverlay(bool isDarkTheme) {
    if (!renderer_) return;
    if (paperTex_) {
        SDL_SetTextureAlphaMod(paperTex_, isDarkTheme ? 150 : 195);
        constexpr int kTile = 256;
        for (int y = 0; y < logicalH_; y += kTile) {
            for (int x = 0; x < logicalW_; x += kTile) {
                int w = std::min(kTile, logicalW_ - x);
                int h = std::min(kTile, logicalH_ - y);
                SDL_Rect src {0, 0, w, h};
                SDL_Rect dst {x, y, w, h};
                SDL_RenderCopy(renderer_, paperTex_, &src, &dst);
            }
        }
    }

    // Soft book-sheet edge shading (subtle page curvature feel)
    const int steps = 10;
    for (int i = 0; i < steps; ++i) {
        uint8_t alpha = static_cast<uint8_t>((steps - i) * (isDarkTheme ? 3 : 2));
        Color edgeCol = isDarkTheme ? Color{0, 0, 0, alpha} : Color{92, 76, 52, alpha};
        drawRect({i, i, logicalW_ - i * 2, logicalH_ - i * 2}, edgeCol);
    }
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
