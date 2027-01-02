#include "LayoutEngine.hpp"

#include <algorithm>

namespace sr {

std::vector<LaidOutPage> paginateChapter(
    const ChapterContent& chapter,
    const LayoutParams& params,
    GlyphAtlas& atlas
) {
    std::vector<LaidOutPage> pages;
    LaidOutPage current;

    const bool useTwoCols = params.twoColumns && params.viewportW >= 1000;
    const int colGap = useTwoCols ? 56 : 0;
    const int availW = std::max(200, params.viewportW - params.marginH * 2);
    const int colW = useTwoCols ? (availW - colGap) / 2 : availW;
    const int topY = params.marginTop;
    const int bottomY = params.viewportH - params.marginBottom;

    int colIdx = 0;
    int colX = params.marginH;
    int y = topY;

    auto advanceColumn = [&]() {
        if (useTwoCols && colIdx == 0) {
            colIdx = 1;
            colX = params.marginH + colW + colGap;
            y = topY;
        } else {
            if (!current.words.empty() || !current.rules.empty()) {
                pages.push_back(std::move(current));
                current = LaidOutPage{};
            }
            colIdx = 0;
            colX = params.marginH;
            y = topY;
        }
    };

    for (const auto& block : chapter.blocks) {
        if (block.type == BlockType::HorizontalRule) {
            if (y + 24 > bottomY) advanceColumn();
            int pad = colW / 5;
            current.rules.push_back({colX + pad, y + 12, colX + colW - pad});
            y += 28;
            continue;
        }

        int blockFontSize = params.fontSize;
        int spaceAfter = static_cast<int>(params.fontSize * 0.55f);
        int indentX = 0;
        if (block.type == BlockType::Heading1) {
            blockFontSize = std::min(52, static_cast<int>(params.fontSize * 1.45f));
            spaceAfter = static_cast<int>(params.fontSize * 0.85f);
            if (y > topY + 4) y += static_cast<int>(params.fontSize * 0.45f);
        } else if (block.type == BlockType::Heading2) {
            blockFontSize = std::min(46, static_cast<int>(params.fontSize * 1.25f));
            spaceAfter = static_cast<int>(params.fontSize * 0.70f);
            if (y > topY + 4) y += static_cast<int>(params.fontSize * 0.35f);
        } else if (block.type == BlockType::Heading3) {
            blockFontSize = std::min(42, static_cast<int>(params.fontSize * 1.12f));
            spaceAfter = static_cast<int>(params.fontSize * 0.60f);
        } else if (block.type == BlockType::Blockquote) {
            indentX = 28;
            spaceAfter = static_cast<int>(params.fontSize * 0.60f);
        } else if (block.type == BlockType::ListItem) {
            indentX = 24;
            spaceAfter = static_cast<int>(params.fontSize * 0.30f);
        }

        const int lineStep = std::max(blockFontSize + 4, static_cast<int>(blockFontSize * params.lineHeight));
        const int maxLineW = std::max(120, colW - indentX);
        const int spaceW = std::max(4, atlas.measureText(" ", FontStyle::SerifRegular, blockFontSize));
        const int ascent = atlas.lineAscent(FontStyle::SerifRegular, blockFontSize);

        int lineX = 0;
        std::vector<WordBox> lineBuf;

        auto flushLine = [&]() {
            if (lineBuf.empty()) return;
            if (y + lineStep > bottomY && (y > topY)) {
                advanceColumn();
            }
            current.lineStarts.push_back({colX, y + ascent});
            for (auto& wb : lineBuf) {
                wb.rect.x += colX + indentX;
                wb.rect.y = y;
                wb.rect.h = lineStep;
                wb.baselineY = y + ascent;
                if (current.words.empty()) current.firstCp = wb.cpStart;
                current.lastCp = wb.cpEnd;
                current.words.push_back(std::move(wb));
            }
            lineBuf.clear();
            lineX = 0;
            y += lineStep;
        };

        for (size_t wi = 0; wi < block.words.size(); ++wi) {
            const auto& span = block.words[wi];
            FontStyle fs = FontStyle::SerifRegular;
            if (span.bold) fs = FontStyle::SerifBold;
            else if (span.italic) fs = FontStyle::SerifItalic;

            std::string display = (block.type == BlockType::ListItem && wi == 0) ? ("• " + span.text) : span.text;
            int w = atlas.measureText(display, fs, blockFontSize);
            if (!lineBuf.empty() && lineX + spaceW + w > maxLineW) {
                flushLine();
            }
            int wordX = lineBuf.empty() ? 0 : (lineX + spaceW);
            WordBox wb;
            wb.rect = {wordX, 0, w, lineStep};
            wb.text = std::move(display);
            wb.style = fs;
            wb.fontSize = blockFontSize;
            wb.cpStart = span.cpStart;
            wb.cpEnd = span.cpEnd;
            lineBuf.push_back(std::move(wb));
            lineX = wordX + w;
        }
        flushLine();
        y += spaceAfter;
    }

    if (!current.words.empty() || !current.rules.empty() || pages.empty()) {
        pages.push_back(std::move(current));
    }

    return pages;
}

int findPageForOffset(const std::vector<LaidOutPage>& pages, uint32_t cpOffset) {
    if (pages.empty()) return 0;
    for (size_t i = 0; i < pages.size(); ++i) {
        if (pages[i].words.empty()) continue;
        if (cpOffset <= pages[i].lastCp) {
            return static_cast<int>(i);
        }
    }
    return static_cast<int>(pages.size() - 1);
}

} // namespace sr
