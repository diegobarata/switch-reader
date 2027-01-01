#pragma once

#include "Theme.hpp"

#include <SDL2/SDL.h>
#include <cstdint>
#include <list>
#include <string>
#include <unordered_map>

struct FT_LibraryRec_;
struct FT_FaceRec_;
struct hb_font_t;

namespace sr {

enum class FontStyle : uint8_t {
    SerifRegular = 0,
    SerifBold    = 1,
    SerifItalic  = 2,
    SansRegular  = 3,
    SansBold     = 4
};

class GlyphAtlas {
public:
    GlyphAtlas() = default;
    ~GlyphAtlas();

    GlyphAtlas(const GlyphAtlas&) = delete;
    GlyphAtlas& operator=(const GlyphAtlas&) = delete;

    bool init(SDL_Renderer* renderer, const std::string& fontsDir);
    void shutdown();

    int measureText(const std::string& utf8, FontStyle style, int pixelSize);
    void drawText(const std::string& utf8, FontStyle style, int pixelSize, int x, int baselineY, Color color);
    void drawTextClipped(const std::string& utf8, FontStyle style, int pixelSize, int x, int y, int maxWidth, Color color);
    int lineAscent(FontStyle style, int pixelSize);
    int lineDescent(FontStyle style, int pixelSize);

private:
    struct FaceSlot {
        FT_FaceRec_* ftFace = nullptr;
        hb_font_t* hbFont = nullptr;
        int currentSize = 0;
    };

    struct GlyphKey {
        uint8_t style;
        uint16_t size;
        uint32_t glyphId;
        bool operator==(const GlyphKey& o) const {
            return style == o.style && size == o.size && glyphId == o.glyphId;
        }
    };

    struct GlyphKeyHash {
        size_t operator()(const GlyphKey& k) const noexcept {
            return (static_cast<size_t>(k.style) << 48) ^
                   (static_cast<size_t>(k.size) << 32) ^
                   static_cast<size_t>(k.glyphId);
        }
    };

    struct GlyphEntry {
        SDL_Texture* tex = nullptr;
        int w = 0;
        int h = 0;
        int bearingX = 0;
        int bearingY = 0;
        std::list<GlyphKey>::iterator lruIt;
    };

    FaceSlot* ensureFaceSize(FontStyle style, int pixelSize);
    const GlyphEntry* getOrLoadGlyph(FontStyle style, int pixelSize, uint32_t glyphId);
    void evictIfNeeded();

    static constexpr size_t kMaxCachedGlyphs = 1800;

    SDL_Renderer* renderer_ = nullptr;
    FT_LibraryRec_* ftLib_ = nullptr;
    FaceSlot faces_[5] {};
    std::unordered_map<GlyphKey, GlyphEntry, GlyphKeyHash> cache_;
    std::list<GlyphKey> lru_;
};

} // namespace sr
