#include "GlyphAtlas.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>
#include <hb-ft.h>

#include <algorithm>
#include <vector>

namespace sr {

GlyphAtlas::~GlyphAtlas() {
    shutdown();
}

bool GlyphAtlas::init(SDL_Renderer* renderer, const std::string& fontsDir) {
    shutdown();
    renderer_ = renderer;
    if (FT_Init_FreeType(&ftLib_) != 0) {
        return false;
    }

    const char* files[5] = {
        "serif-regular.ttf",
        "serif-bold.ttf",
        "serif-italic.ttf",
        "sans-regular.ttf",
        "sans-bold.ttf"
    };

    for (int i = 0; i < 5; ++i) {
        std::string full = fontsDir + files[i];
        if (FT_New_Face(ftLib_, full.c_str(), 0, &faces_[i].ftFace) == 0) {
            FT_Set_Pixel_Sizes(faces_[i].ftFace, 0, 24);
            faces_[i].currentSize = 24;
            faces_[i].hbFont = hb_ft_font_create_referenced(faces_[i].ftFace);
        }
    }

    // Fallback to serif-regular or sans-regular if a secondary style failed to load
    return faces_[0].ftFace != nullptr || faces_[3].ftFace != nullptr;
}

void GlyphAtlas::shutdown() {
    for (auto& kv : cache_) {
        if (kv.second.tex) SDL_DestroyTexture(kv.second.tex);
    }
    cache_.clear();
    lru_.clear();

    for (int i = 0; i < 5; ++i) {
        if (faces_[i].hbFont) {
            hb_font_destroy(faces_[i].hbFont);
            faces_[i].hbFont = nullptr;
        }
        if (faces_[i].ftFace) {
            FT_Done_Face(faces_[i].ftFace);
            faces_[i].ftFace = nullptr;
        }
        faces_[i].currentSize = 0;
    }

    if (ftLib_) {
        FT_Done_FreeType(ftLib_);
        ftLib_ = nullptr;
    }
    renderer_ = nullptr;
}

GlyphAtlas::FaceSlot* GlyphAtlas::ensureFaceSize(FontStyle style, int pixelSize) {
    int idx = static_cast<int>(style);
    if (idx < 0 || idx >= 5 || !faces_[idx].ftFace) {
        idx = faces_[0].ftFace ? 0 : 3;
    }
    FaceSlot* slot = &faces_[idx];
    if (!slot->ftFace) return nullptr;

    pixelSize = std::clamp(pixelSize, 10, 72);
    if (slot->currentSize != pixelSize) {
        FT_Set_Pixel_Sizes(slot->ftFace, 0, static_cast<FT_UInt>(pixelSize));
        slot->currentSize = pixelSize;
        if (slot->hbFont) hb_ft_font_changed(slot->hbFont);
    }
    return slot;
}

int GlyphAtlas::lineAscent(FontStyle style, int pixelSize) {
    FaceSlot* slot = ensureFaceSize(style, pixelSize);
    if (!slot) return pixelSize;
    return static_cast<int>(slot->ftFace->size->metrics.ascender >> 6);
}

int GlyphAtlas::lineDescent(FontStyle style, int pixelSize) {
    FaceSlot* slot = ensureFaceSize(style, pixelSize);
    if (!slot) return pixelSize / 4;
    return static_cast<int>((-slot->ftFace->size->metrics.descender) >> 6);
}

void GlyphAtlas::evictIfNeeded() {
    while (cache_.size() >= kMaxCachedGlyphs && !lru_.empty()) {
        GlyphKey oldest = lru_.back();
        lru_.pop_back();
        auto it = cache_.find(oldest);
        if (it != cache_.end()) {
            if (it->second.tex) SDL_DestroyTexture(it->second.tex);
            cache_.erase(it);
        }
    }
}

const GlyphAtlas::GlyphEntry* GlyphAtlas::getOrLoadGlyph(FontStyle style, int pixelSize, uint32_t glyphId) {
    GlyphKey key { static_cast<uint8_t>(style), static_cast<uint16_t>(pixelSize), glyphId };
    auto it = cache_.find(key);
    if (it != cache_.end()) {
        lru_.splice(lru_.begin(), lru_, it->second.lruIt);
        return &it->second;
    }

    FaceSlot* slot = ensureFaceSize(style, pixelSize);
    if (!slot || !renderer_) return nullptr;

    if (FT_Load_Glyph(slot->ftFace, glyphId, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) != 0) {
        return nullptr;
    }

    evictIfNeeded();

    FT_GlyphSlot gs = slot->ftFace->glyph;
    GlyphEntry entry;
    entry.w = static_cast<int>(gs->bitmap.width);
    entry.h = static_cast<int>(gs->bitmap.rows);
    entry.bearingX = gs->bitmap_left;
    entry.bearingY = gs->bitmap_top;

    if (entry.w > 0 && entry.h > 0 && gs->bitmap.buffer) {
        std::vector<uint32_t> rgba(static_cast<size_t>(entry.w) * static_cast<size_t>(entry.h));
        for (int row = 0; row < entry.h; ++row) {
            const uint8_t* src = gs->bitmap.buffer + row * gs->bitmap.pitch;
            for (int col = 0; col < entry.w; ++col) {
                uint8_t alpha = src[col];
                rgba[static_cast<size_t>(row) * entry.w + col] =
                    (static_cast<uint32_t>(alpha) << 24) | 0x00FFFFFFU;
            }
        }
        entry.tex = SDL_CreateTexture(
            renderer_,
            SDL_PIXELFORMAT_ARGB8888,
            SDL_TEXTUREACCESS_STATIC,
            entry.w,
            entry.h
        );
        if (entry.tex) {
            SDL_UpdateTexture(entry.tex, nullptr, rgba.data(), entry.w * 4);
            SDL_SetTextureBlendMode(entry.tex, SDL_BLENDMODE_BLEND);
        }
    }

    lru_.push_front(key);
    entry.lruIt = lru_.begin();
    auto [insertedIt, _] = cache_.emplace(key, entry);
    return &insertedIt->second;
}

int GlyphAtlas::measureText(const std::string& utf8, FontStyle style, int pixelSize) {
    if (utf8.empty()) return 0;
    FaceSlot* slot = ensureFaceSize(style, pixelSize);
    if (!slot || !slot->hbFont) return 0;

    hb_buffer_t* buf = hb_buffer_create();
    hb_buffer_add_utf8(buf, utf8.c_str(), static_cast<int>(utf8.size()), 0, static_cast<int>(utf8.size()));
    hb_buffer_guess_segment_properties(buf);
    hb_shape(slot->hbFont, buf, nullptr, 0);

    unsigned int count = 0;
    hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf, &count);
    int total = 0;
    for (unsigned int i = 0; i < count; ++i) {
        total += static_cast<int>(pos[i].x_advance >> 6);
    }
    hb_buffer_destroy(buf);
    return total;
}

void GlyphAtlas::drawText(const std::string& utf8, FontStyle style, int pixelSize, int x, int baselineY, Color color) {
    if (utf8.empty() || !renderer_) return;
    FaceSlot* slot = ensureFaceSize(style, pixelSize);
    if (!slot || !slot->hbFont) return;

    hb_buffer_t* buf = hb_buffer_create();
    hb_buffer_add_utf8(buf, utf8.c_str(), static_cast<int>(utf8.size()), 0, static_cast<int>(utf8.size()));
    hb_buffer_guess_segment_properties(buf);
    hb_shape(slot->hbFont, buf, nullptr, 0);

    unsigned int count = 0;
    hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buf, &count);
    hb_glyph_position_t* pos = hb_buffer_get_glyph_positions(buf, &count);

    int penX = x;
    int penY = baselineY;
    for (unsigned int i = 0; i < count; ++i) {
        const GlyphEntry* g = getOrLoadGlyph(style, pixelSize, info[i].codepoint);
        if (g && g->tex) {
            SDL_SetTextureColorMod(g->tex, color.r, color.g, color.b);
            SDL_SetTextureAlphaMod(g->tex, color.a);
            SDL_Rect dst {
                penX + g->bearingX + static_cast<int>(pos[i].x_offset >> 6),
                penY - g->bearingY - static_cast<int>(pos[i].y_offset >> 6),
                g->w,
                g->h
            };
            SDL_RenderCopy(renderer_, g->tex, nullptr, &dst);
        }
        penX += static_cast<int>(pos[i].x_advance >> 6);
        penY -= static_cast<int>(pos[i].y_advance >> 6);
    }

    hb_buffer_destroy(buf);
}

void GlyphAtlas::drawTextClipped(const std::string& utf8, FontStyle style, int pixelSize, int x, int y, int maxWidth, Color color) {
    if (utf8.empty() || maxWidth <= 0) return;
    int ascent = lineAscent(style, pixelSize);
    if (measureText(utf8, style, pixelSize) <= maxWidth) {
        drawText(utf8, style, pixelSize, x, y + ascent, color);
        return;
    }

    // Truncate on UTF-8 codepoint boundary with ellipsis
    std::string trimmed = utf8;
    const std::string ellipsis = "…";
    while (!trimmed.empty()) {
        // pop one UTF-8 codepoint
        while (!trimmed.empty() && (static_cast<unsigned char>(trimmed.back()) & 0xC0) == 0x80) {
            trimmed.pop_back();
        }
        if (!trimmed.empty()) trimmed.pop_back();
        std::string cand = trimmed + ellipsis;
        if (measureText(cand, style, pixelSize) <= maxWidth) {
            drawText(cand, style, pixelSize, x, y + ascent, color);
            return;
        }
    }
}

} // namespace sr
