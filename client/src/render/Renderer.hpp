#pragma once

#include "GlyphAtlas.hpp"
#include "Theme.hpp"

#include <SDL2/SDL.h>
#include <string>
#include <unordered_map>

namespace sr {

class Renderer {
public:
    static constexpr int kScreenW = 1280;
    static constexpr int kScreenH = 720;

    Renderer() = default;
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    bool init(const std::string& fontsDir);
    void shutdown();

    void setRotation(int degrees); // 0, 90, 270
    int rotation() const { return rotation_; }
    int logicalWidth() const { return logicalW_; }
    int logicalHeight() const { return logicalH_; }

    void mapPhysicalToLogical(int px, int py, int& lx, int& ly) const;
    void mapNormalizedToLogical(float nx, float ny, int& lx, int& ly) const;

    void beginFrame(Color bg);
    void endFrame(float softwareDimmer, float warmFilter);

    // Primitives
    void fillRect(const SDL_Rect& r, Color c);
    void drawRect(const SDL_Rect& r, Color c);
    void drawLine(int x1, int y1, int x2, int y2, Color c);
    void drawPaperOverlay(bool isDarkTheme);

    // Covers cache (decoded via stb_image)
    SDL_Texture* loadCover(const std::string& path);
    void clearCoverCache();

    GlyphAtlas& atlas() { return atlas_; }
    SDL_Renderer* sdl() { return renderer_; }

private:
    void recreateTarget();
    void createPaperGrainTexture();

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* target_ = nullptr;
    SDL_Texture* paperTex_ = nullptr;
    GlyphAtlas atlas_;

    int rotation_ = 0;
    int logicalW_ = kScreenW;
    int logicalH_ = kScreenH;

    std::unordered_map<std::string, SDL_Texture*> coverTextures_;
};

} // namespace sr
