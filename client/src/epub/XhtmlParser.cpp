#include "XhtmlParser.hpp"

#include <pugixml.hpp>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <unordered_map>

namespace sr {

namespace {

uint32_t decodeUtf8Char(const std::string& s, size_t& i) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) { ++i; return c; }
    if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
        uint32_t cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F);
        i += 2; return cp;
    }
    if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
        uint32_t cp = ((c & 0x0F) << 12) |
                      ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
                      (static_cast<unsigned char>(s[i + 2]) & 0x3F);
        i += 3; return cp;
    }
    if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
        uint32_t cp = ((c & 0x07) << 18) |
                      ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12) |
                      ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6) |
                      (static_cast<unsigned char>(s[i + 3]) & 0x3F);
        i += 4; return cp;
    }
    ++i;
    return 0xFFFD;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

std::string replaceCommonEntities(const std::string& input) {
    static const std::unordered_map<std::string, std::string> kEntities = {
        {"nbsp", " "}, {"amp", "&"}, {"lt", "<"}, {"gt", ">"},
        {"quot", "\""}, {"apos", "'"}, {"mdash", "—"}, {"ndash", "–"},
        {"ldquo", "“"}, {"rdquo", "”"}, {"lsquo", "‘"}, {"rsquo", "’"},
        {"hellip", "…"}, {"laquo", "«"}, {"raquo", "»"}, {"copy", "©"},
        {"reg", "®"}, {"trade", "™"}, {"bull", "•"}, {"middot", "·"},
        {"aacute", "á"}, {"Aacute", "Á"}, {"agrave", "à"}, {"Agrave", "À"},
        {"acirc", "â"}, {"Acirc", "Â"}, {"atilde", "ã"}, {"Atilde", "Ã"},
        {"eacute", "é"}, {"Eacute", "É"}, {"ecirc", "ê"}, {"Ecirc", "Ê"},
        {"iacute", "í"}, {"Iacute", "Í"}, {"oacute", "ó"}, {"Oacute", "Ó"},
        {"ocirc", "ô"}, {"Ocirc", "Ô"}, {"otilde", "õ"}, {"Otilde", "Õ"},
        {"uacute", "ú"}, {"Uacute", "Ú"}, {"ccedil", "ç"}, {"Ccedil", "Ç"},
        {"uuml", "ü"}, {"Uuml", "Ü"}, {"ordm", "º"}, {"ordf", "ª"}
    };

    std::string out;
    out.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '&') {
            size_t semi = input.find(';', i + 1);
            if (semi != std::string::npos && semi - i <= 12) {
                std::string ent = input.substr(i + 1, semi - i - 1);
                if (!ent.empty() && ent[0] == '#') {
                    uint32_t cp = 0;
                    if (ent.size() > 2 && (ent[1] == 'x' || ent[1] == 'X')) {
                        cp = static_cast<uint32_t>(std::strtoul(ent.c_str() + 2, nullptr, 16));
                    } else if (ent.size() > 1) {
                        cp = static_cast<uint32_t>(std::strtoul(ent.c_str() + 1, nullptr, 10));
                    }
                    if (cp > 0 && cp <= 0x10FFFF) {
                        if (cp == 160) out.push_back(' ');
                        else appendUtf8(out, cp);
                        i = semi;
                        continue;
                    }
                }
                auto it = kEntities.find(ent);
                if (it != kEntities.end()) {
                    // Escape XML reserved chars so pugixml keeps tree valid
                    if (ent == "amp" || ent == "lt" || ent == "gt" || ent == "quot" || ent == "apos") {
                        out.push_back('&'); out += ent; out.push_back(';');
                    } else {
                        out += it->second;
                    }
                    i = semi;
                    continue;
                }
            }
        }
        out.push_back(input[i]);
    }
    return out;
}

std::string toLowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

void addWordsFromText(ContentBlock& block, const std::string& text, bool bold, bool italic, uint32_t& cpCursor) {
    size_t i = 0;
    while (i < text.size()) {
        // skip whitespace (including UTF-8 NBSP 0xC2 0xA0)
        while (i < text.size()) {
            unsigned char c = static_cast<unsigned char>(text[i]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f') {
                ++i;
            } else if (c == 0xC2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xA0) {
                i += 2;
            } else {
                break;
            }
        }
        if (i >= text.size()) break;

        size_t start = i;
        uint32_t cpCount = 0;
        while (i < text.size()) {
            unsigned char c = static_cast<unsigned char>(text[i]);
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f') break;
            if (c == 0xC2 && i + 1 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0xA0) break;
            decodeUtf8Char(text, i);
            ++cpCount;
        }
        if (i > start) {
            InlineSpan span;
            span.text = text.substr(start, i - start);
            span.bold = bold;
            span.italic = italic;
            span.cpStart = cpCursor;
            span.cpEnd = cpCursor + cpCount;
            cpCursor += cpCount + 1; // +1 logical space separator
            block.words.push_back(std::move(span));
        }
    }
}

void flushBlock(ChapterContent& ch, ContentBlock& cur) {
    if (cur.type == BlockType::HorizontalRule || !cur.words.empty()) {
        ch.blocks.push_back(std::move(cur));
    }
    cur = ContentBlock{};
}

void walkNode(const pugi::xml_node& node, ChapterContent& ch, ContentBlock& cur, bool bold, bool italic, uint32_t& cpCursor) {
    if (node.type() == pugi::node_pcdata || node.type() == pugi::node_cdata) {
        addWordsFromText(cur, node.value(), bold, italic, cpCursor);
        return;
    }
    if (node.type() != pugi::node_element && node.type() != pugi::node_document) return;

    std::string tag = toLowerAscii(node.name());
    if (tag == "head" || tag == "script" || tag == "style" || tag == "title" || tag == "noscript" || tag == "svg") {
        return;
    }

    if (tag == "hr") {
        flushBlock(ch, cur);
        ContentBlock hr;
        hr.type = BlockType::HorizontalRule;
        ch.blocks.push_back(hr);
        return;
    }

    if (tag == "br") {
        flushBlock(ch, cur);
        return;
    }

    bool nextBold = bold || (tag == "b" || tag == "strong");
    bool nextItalic = italic || (tag == "i" || tag == "em");

    bool isBlock = (tag == "p" || tag == "div" || tag == "section" || tag == "article" ||
                    tag == "h1" || tag == "h2" || tag == "h3" || tag == "h4" || tag == "h5" || tag == "h6" ||
                    tag == "blockquote" || tag == "li");

    if (isBlock) {
        flushBlock(ch, cur);
        if (tag == "h1") { cur.type = BlockType::Heading1; nextBold = true; }
        else if (tag == "h2") { cur.type = BlockType::Heading2; nextBold = true; }
        else if (tag == "h3" || tag == "h4" || tag == "h5" || tag == "h6") { cur.type = BlockType::Heading3; nextBold = true; }
        else if (tag == "blockquote") { cur.type = BlockType::Blockquote; nextItalic = true; }
        else if (tag == "li") { cur.type = BlockType::ListItem; }
        else { cur.type = BlockType::Paragraph; }
    }

    for (const auto& child : node.children()) {
        walkNode(child, ch, cur, nextBold, nextItalic, cpCursor);
    }

    if (isBlock) {
        flushBlock(ch, cur);
    }
}

std::string stripTagsFallback(const std::string& html) {
    std::string out;
    out.reserve(html.size());
    bool inTag = false;
    for (char c : html) {
        if (c == '<') { inTag = true; out.push_back(' '); }
        else if (c == '>') { inTag = false; }
        else if (!inTag) { out.push_back(c); }
    }
    return out;
}

} // namespace

uint32_t countUtf8Codepoints(const std::string& s) {
    uint32_t count = 0;
    size_t i = 0;
    while (i < s.size()) {
        decodeUtf8Char(s, i);
        ++count;
    }
    return count;
}

ChapterContent parseXhtmlChapter(const std::string& rawHtml, int chapterIndex, const std::string& fallbackTitle) {
    ChapterContent ch;
    ch.chapterIndex = chapterIndex;
    ch.title = fallbackTitle;

    std::string prepared = replaceCommonEntities(rawHtml);
    pugi::xml_document doc;
    pugi::xml_parse_result res = doc.load_buffer(prepared.data(), prepared.size(), pugi::parse_default | pugi::parse_fragment);

    uint32_t cpCursor = 0;
    ContentBlock cur;

    if (res) {
        pugi::xml_node body = doc.child("html").child("body");
        if (!body) body = doc.child("body");
        if (body) {
            walkNode(body, ch, cur, false, false, cpCursor);
        } else {
            walkNode(doc, ch, cur, false, false, cpCursor);
        }
        flushBlock(ch, cur);
    }

    // Fallback for badly malformed HTML5 files
    if (ch.blocks.empty()) {
        std::string plain = stripTagsFallback(prepared);
        ContentBlock para;
        para.type = BlockType::Paragraph;
        addWordsFromText(para, plain, false, false, cpCursor);
        flushBlock(ch, para);
    }

    ch.totalCodepoints = cpCursor;
    return ch;
}

std::string extractCodepointRange(const ChapterContent& chapter, uint32_t startCp, uint32_t endCp) {
    if (endCp < startCp) std::swap(startCp, endCp);
    std::string out;
    for (const auto& block : chapter.blocks) {
        for (const auto& w : block.words) {
            if (w.cpEnd <= startCp) continue;
            if (w.cpStart >= endCp) break;
            if (!out.empty()) out.push_back(' ');
            out += w.text;
        }
    }
    return out;
}

} // namespace sr
