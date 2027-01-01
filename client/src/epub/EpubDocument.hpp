#pragma once

#include "XhtmlParser.hpp"

#include <string>
#include <vector>

namespace sr {

struct TocEntry {
    int chapterIndex = 0;
    std::string title;
    std::string zipPath;
};

class EpubDocument {
public:
    EpubDocument();
    ~EpubDocument();

    EpubDocument(const EpubDocument&) = delete;
    EpubDocument& operator=(const EpubDocument&) = delete;

    bool open(const std::string& epubPath);
    void close();

    bool isOpen() const { return isOpen_; }
    const std::string& title() const { return title_; }
    const std::string& author() const { return author_; }
    int chapterCount() const { return static_cast<int>(spine_.size()); }
    const std::vector<TocEntry>& toc() const { return spine_; }

    ChapterContent loadChapter(int chapterIndex);

private:
    bool readEntry(const std::string& zipPath, std::string& out);

    struct Impl;
    Impl* impl_ = nullptr;
    bool isOpen_ = false;
    std::string title_;
    std::string author_;
    std::vector<TocEntry> spine_;
};

} // namespace sr
