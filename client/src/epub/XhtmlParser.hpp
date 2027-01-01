#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sr {

enum class BlockType : uint8_t {
    Paragraph = 0,
    Heading1,
    Heading2,
    Heading3,
    Blockquote,
    ListItem,
    HorizontalRule
};

struct InlineSpan {
    std::string text;      // Normalized UTF-8 word/token text (no surrounding whitespace)
    bool bold = false;
    bool italic = false;
    uint32_t cpStart = 0;  // Inclusive UTF-8 codepoint offset inside chapter
    uint32_t cpEnd = 0;    // Exclusive UTF-8 codepoint offset inside chapter
};

struct ContentBlock {
    BlockType type = BlockType::Paragraph;
    std::vector<InlineSpan> words;
};

struct ChapterContent {
    int chapterIndex = 0;
    std::string title;
    std::vector<ContentBlock> blocks;
    uint32_t totalCodepoints = 0;
};

ChapterContent parseXhtmlChapter(const std::string& rawHtml, int chapterIndex, const std::string& fallbackTitle);
std::string extractCodepointRange(const ChapterContent& chapter, uint32_t startCp, uint32_t endCp);
uint32_t countUtf8Codepoints(const std::string& s);

} // namespace sr
