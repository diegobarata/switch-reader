#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace sr {

struct BookRecord {
    std::string id;
    std::string title;
    std::string author;
    std::string description;
    std::string tags;
    std::string localPath;
    std::string sha256;
    uint64_t fileSize = 0;
    int chapterCount = 0;
    bool hasCover = false;
    bool isDownloaded = false;
    bool isLocalOnly = false;
    int chapterIdx = 0;
    uint32_t charOffset = 0;
    float percent = 0.0f;
    std::string progressUpdatedAt;
    bool dirtyProgress = false;
    std::string lastOpenedAt;
    uint64_t readingTimeMs = 0;
};

struct HighlightRecord {
    std::string uuid;
    std::string bookId;
    int chapterIdx = 0;
    uint32_t startChar = 0;
    uint32_t endChar = 0;
    int colorId = 0; // 0=Amarelo, 1=Verde, 2=Azul, 3=Rosa
    std::string quoteText;
    std::string note;
    bool deleted = false;
    std::string createdAt;
    std::string updatedAt;
    int syncStatus = 1; // 0=synced, 1=pending_push

    bool operator==(const HighlightRecord&) const = default;
};

class Database {
public:
    Database() = default;
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    bool open(const std::string& dbPath);
    void close();
    bool flush();

    // Books
    bool upsertRemoteBook(const BookRecord& b);
    bool upsertLocalOnlyBook(const BookRecord& b);
    bool markBookDownloaded(const std::string& bookId, const std::string& localPath, uint64_t fileSize);
    bool clearBookDownload(const std::string& bookId);
    bool getBook(const std::string& bookId, BookRecord& out) const;
    std::vector<BookRecord> listBooks(bool downloadedOnly = false) const;

    // Progress
    bool saveProgress(const BookRecord& book);
    bool saveReadingTime(const std::string& bookId, uint64_t readingTimeMs);
    bool applyRemoteProgress(const std::string& bookId, int chapterIdx, uint32_t charOffset, float percent, const std::string& updatedAt);
    bool markProgressSynced(const std::string& bookId);

    // Highlights
    bool upsertHighlight(const HighlightRecord& h);
    bool applySyncedHighlights(const std::vector<HighlightRecord>& highlights);
    bool softDeleteHighlight(const std::string& uuid, const std::string& updatedAt);
    std::vector<HighlightRecord> listHighlights(const std::string& bookId, int chapterIdx = -1, bool includeDeleted = false) const;
    std::vector<HighlightRecord> listPendingHighlights(const std::string& bookId) const;

    static std::string utcNowIso();
    static std::string generateUuid();

private:
    bool mergeHighlight(const HighlightRecord& highlight);

    std::string filePath_;
    bool opened_ = false;
    std::unordered_map<std::string, BookRecord> books_;
    std::unordered_map<std::string, HighlightRecord> highlights_;
};

} // namespace sr
