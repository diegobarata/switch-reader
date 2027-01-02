#pragma once

#include "XhtmlParser.hpp"
#include "../render/GlyphAtlas.hpp"

#include <SDL2/SDL.h>
#include <cstdint>
#include <string>
#include <vector>

namespace sr {

struct LayoutParams {
    int viewportW = 1280;
    int viewportH = 720;
    int marginH = 64;
    int marginTop = 44;
    int marginBottom = 46;
    int fontSize = 24;
    float lineHeight = 1.50f;
    bool twoColumns = false;
};

struct WordBox {
    SDL_Rect rect;        // Bounding box on logical screen
    int baselineY = 0;
    std::string text;
    FontStyle style = FontStyle::SerifRegular;
    int fontSize = 24;
    uint32_t cpStart = 0;
    uint32_t cpEnd = 0;
};

struct RuleLine {
    int x1, y, x2;
};

struct LaidOutPage {
    std::vector<WordBox> words;
    std::vector<SDL_Point> lineStarts; // Column edge and baseline, in reading order
    std::vector<RuleLine> rules;
    uint32_t firstCp = 0;
    uint32_t lastCp = 0;
};

std::vector<LaidOutPage> paginateChapter(
    const ChapterContent& chapter,
    const LayoutParams& params,
    GlyphAtlas& atlas
);

int findPageForOffset(const std::vector<LaidOutPage>& pages, uint32_t cpOffset);

} // namespace sr
