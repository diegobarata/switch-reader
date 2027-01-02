#include "Database.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <random>

using json = nlohmann::json;

namespace sr {

namespace {

std::string toLowerCopy(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

json bookToJson(const BookRecord& b) {
    return json{
        {"id", b.id},
        {"title", b.title},
        {"author", b.author},
        {"description", b.description},
        {"tags", b.tags},
        {"local_path", b.localPath},
        {"sha256", b.sha256},
        {"file_size", b.fileSize},
        {"chapter_count", b.chapterCount},
        {"has_cover", b.hasCover},
        {"is_downloaded", b.isDownloaded},
        {"is_local_only", b.isLocalOnly},
        {"chapter_idx", b.chapterIdx},
        {"char_offset", b.charOffset},
        {"percent", b.percent},
        {"progress_updated_at", b.progressUpdatedAt},
        {"dirty_progress", b.dirtyProgress},
        {"last_opened_at", b.lastOpenedAt},
        {"reading_time_ms", b.readingTimeMs}
    };
}

BookRecord bookFromJson(const json& j) {
    BookRecord b;
    b.id = j.value("id", "");
    b.title = j.value("title", "Sem título");
    b.author = j.value("author", "Desconhecido");
    b.description = j.value("description", "");
    b.tags = j.value("tags", "");
    b.localPath = j.value("local_path", "");
    b.sha256 = j.value("sha256", "");
    b.fileSize = j.value("file_size", static_cast<uint64_t>(0));
    b.chapterCount = j.value("chapter_count", 0);
    b.hasCover = j.value("has_cover", false);
    b.isDownloaded = j.value("is_downloaded", false);
    b.isLocalOnly = j.value("is_local_only", false);
    b.chapterIdx = j.value("chapter_idx", 0);
    b.charOffset = j.value("char_offset", static_cast<uint32_t>(0));
    b.percent = j.value("percent", 0.0f);
    b.progressUpdatedAt = j.value("progress_updated_at", "");
    b.dirtyProgress = j.value("dirty_progress", false);
    b.lastOpenedAt = j.value("last_opened_at", "");
    b.readingTimeMs = j.value("reading_time_ms", uint64_t{0});
    return b;
}

json highlightToJson(const HighlightRecord& h) {
    return json{
        {"uuid", h.uuid},
        {"book_id", h.bookId},
        {"chapter_idx", h.chapterIdx},
        {"start_char", h.startChar},
        {"end_char", h.endChar},
        {"color_id", h.colorId},
        {"quote_text", h.quoteText},
        {"note", h.note},
        {"deleted", h.deleted},
        {"created_at", h.createdAt},
        {"updated_at", h.updatedAt},
        {"sync_status", h.syncStatus}
    };
}

HighlightRecord highlightFromJson(const json& j) {
    HighlightRecord h;
    h.uuid = j.value("uuid", "");
    h.bookId = j.value("book_id", "");
    h.chapterIdx = j.value("chapter_idx", 0);
    h.startChar = j.value("start_char", static_cast<uint32_t>(0));
    h.endChar = j.value("end_char", static_cast<uint32_t>(0));
    h.colorId = j.value("color_id", 0);
    h.quoteText = j.value("quote_text", "");
    h.note = j.value("note", "");
    h.deleted = j.value("deleted", false);
    h.createdAt = j.value("created_at", "");
    h.updatedAt = j.value("updated_at", "");
    h.syncStatus = j.value("sync_status", 1);
    return h;
}

} // namespace

Database::~Database() {
    close();
}

bool Database::open(const std::string& dbPath) {
    close();
    filePath_ = dbPath;
    opened_ = true;

    std::ifstream in(filePath_);
    if (!in.is_open()) {
        // First run: create initial empty store file
        return flush();
    }

    try {
        json root;
        in >> root;
        if (root.contains("books") && root["books"].is_array()) {
            for (const auto& item : root["books"]) {
                BookRecord b = bookFromJson(item);
                if (!b.id.empty()) books_[b.id] = std::move(b);
            }
        }
        if (root.contains("highlights") && root["highlights"].is_array()) {
            for (const auto& item : root["highlights"]) {
                HighlightRecord h = highlightFromJson(item);
                if (!h.uuid.empty()) highlights_[h.uuid] = std::move(h);
            }
        }
    } catch (...) {
        // Corrupted file fallback: keep in-memory store usable
    }
    return true;
}

void Database::close() {
    if (opened_) {
        flush();
        opened_ = false;
    }
    books_.clear();
    highlights_.clear();
}

bool Database::flush() {
    if (!opened_ || filePath_.empty()) return false;

    json root;
    json booksArr = json::array();
    for (const auto& kv : books_) booksArr.push_back(bookToJson(kv.second));
    json hlArr = json::array();
    for (const auto& kv : highlights_) hlArr.push_back(highlightToJson(kv.second));
    root["version"] = 1;
    root["books"] = std::move(booksArr);
    root["highlights"] = std::move(hlArr);

    std::string serialized = root.dump(2);
    std::string tmpPath = filePath_ + ".tmp";

    {
        std::ofstream out(tmpPath, std::ios::trunc | std::ios::binary);
        if (out.is_open()) {
            out.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
            out.flush();
            if (out.good()) {
                out.close();
                // Horizon OS fsFsRenameFile requires target to be removed first
                std::remove(filePath_.c_str());
                if (std::rename(tmpPath.c_str(), filePath_.c_str()) == 0) {
                    return true;
                }
            }
        }
    }

    // Direct write fallback
    std::remove(tmpPath.c_str());
    std::ofstream direct(filePath_, std::ios::trunc | std::ios::binary);
    if (!direct.is_open()) return false;
    direct.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
    direct.flush();
    return direct.good();
}

std::string Database::utcNowIso() {
    std::time_t now = std::time(nullptr);
    std::tm utc {};
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return buf;
}

std::string Database::generateUuid() {
    static std::mt19937_64 rng([]() {
        std::random_device rd;
        return (static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(std::time(nullptr));
    }());
    std::uniform_int_distribution<uint64_t> dist;
    uint64_t a = dist(rng);
    uint64_t b = dist(rng);
    a = (a & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL;
    b = (b & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;
    char buf[40];
    std::snprintf(buf, sizeof(buf),
        "%08x-%04x-%04x-%04x-%012llx",
        static_cast<unsigned>(a >> 32),
        static_cast<unsigned>((a >> 16) & 0xFFFF),
        static_cast<unsigned>(a & 0xFFFF),
        static_cast<unsigned>((b >> 48) & 0xFFFF),
        static_cast<unsigned long long>(b & 0xFFFFFFFFFFFFULL));
    return buf;
}

bool Database::upsertRemoteBook(const BookRecord& b) {
    if (b.id.empty()) return false;
    auto it = books_.find(b.id);
    if (it == books_.end()) {
        BookRecord copy = b;
        copy.isLocalOnly = false;
        books_[b.id] = std::move(copy);
    } else {
        auto& cur = it->second;
        cur.title = b.title;
        cur.author = b.author;
        cur.description = b.description;
        cur.tags = b.tags;
        cur.sha256 = b.sha256;
        cur.fileSize = b.fileSize;
        cur.chapterCount = b.chapterCount;
        cur.hasCover = b.hasCover;
        cur.isLocalOnly = false;
    }
    return flush();
}

bool Database::upsertLocalOnlyBook(const BookRecord& b) {
    if (b.id.empty()) return false;
    auto it = books_.find(b.id);
    if (it == books_.end()) {
        BookRecord copy = b;
        copy.isDownloaded = true;
        copy.isLocalOnly = true;
        books_[b.id] = std::move(copy);
    } else {
        auto& cur = it->second;
        cur.localPath = b.localPath;
        cur.fileSize = b.fileSize;
        if (b.chapterCount > 0) cur.chapterCount = b.chapterCount;
        cur.isDownloaded = true;
    }
    return flush();
}

bool Database::markBookDownloaded(const std::string& bookId, const std::string& localPath, uint64_t fileSize) {
    auto it = books_.find(bookId);
    if (it == books_.end()) return false;
    it->second.localPath = localPath;
    it->second.fileSize = fileSize;
    it->second.isDownloaded = true;
    return flush();
}

bool Database::clearBookDownload(const std::string& bookId) {
    auto it = books_.find(bookId);
    if (it == books_.end()) return false;
    it->second.localPath.clear();
    it->second.isDownloaded = false;
    return flush();
}

bool Database::getBook(const std::string& bookId, BookRecord& out) const {
    auto it = books_.find(bookId);
    if (it == books_.end()) return false;
    out = it->second;
    return true;
}

std::vector<BookRecord> Database::listBooks(bool downloadedOnly) const {
    std::vector<BookRecord> result;
    result.reserve(books_.size());
    for (const auto& kv : books_) {
        if (downloadedOnly && !kv.second.isDownloaded) continue;
        result.push_back(kv.second);
    }
    std::sort(result.begin(), result.end(), [](const BookRecord& a, const BookRecord& b) {
        bool aOpened = !a.lastOpenedAt.empty();
        bool bOpened = !b.lastOpenedAt.empty();
        if (aOpened != bOpened) return aOpened;
        if (aOpened && a.lastOpenedAt != b.lastOpenedAt) return a.lastOpenedAt > b.lastOpenedAt;
        return toLowerCopy(a.title) < toLowerCopy(b.title);
    });
    return result;
}

bool Database::saveProgress(const BookRecord& book) {
    auto it = books_.find(book.id);
    if (it == books_.end()) return false;
    auto& current = it->second;
    current.chapterIdx = book.chapterIdx;
    current.charOffset = book.charOffset;
    current.percent = book.percent;
    current.progressUpdatedAt = book.progressUpdatedAt;
    current.dirtyProgress = book.dirtyProgress;
    current.lastOpenedAt = book.progressUpdatedAt;
    current.readingTimeMs = book.readingTimeMs;
    return flush();
}

bool Database::saveReadingTime(const std::string& bookId, uint64_t readingTimeMs) {
    auto it = books_.find(bookId);
    if (it == books_.end()) return false;
    it->second.readingTimeMs = readingTimeMs;
    return flush();
}

bool Database::applyRemoteProgress(const std::string& bookId, int chapterIdx, uint32_t charOffset, float percent, const std::string& updatedAt) {
    if (updatedAt.empty()) return false;
    auto it = books_.find(bookId);
    if (it == books_.end()) return false;
    if (!it->second.progressUpdatedAt.empty() && updatedAt <= it->second.progressUpdatedAt) return true;
    it->second.chapterIdx = chapterIdx;
    it->second.charOffset = charOffset;
    it->second.percent = percent;
    it->second.progressUpdatedAt = updatedAt;
    it->second.dirtyProgress = false;
    return flush();
}

bool Database::markProgressSynced(const std::string& bookId) {
    auto it = books_.find(bookId);
    if (it == books_.end()) return false;
    it->second.dirtyProgress = false;
    return flush();
}

bool Database::upsertHighlight(const HighlightRecord& h) {
    if (h.uuid.empty()) return false;
    return !mergeHighlight(h) || flush();
}

bool Database::applySyncedHighlights(const std::vector<HighlightRecord>& highlights) {
    bool changed = false;
    for (const auto& highlight : highlights) {
        if (!highlight.uuid.empty() && mergeHighlight(highlight)) changed = true;
    }
    return !changed || flush();
}

bool Database::mergeHighlight(const HighlightRecord& h) {
    auto it = highlights_.find(h.uuid);
    if (it != highlights_.end()) {
        const auto& previous = it->second;
        // A reply to a queued upload can arrive after a same-second deletion.
        if (h == previous || h.updatedAt < previous.updatedAt ||
            (h.updatedAt == previous.updatedAt && previous.deleted && !h.deleted)) {
            return false;
        }
    }
    highlights_[h.uuid] = h;
    return true;
}

bool Database::softDeleteHighlight(const std::string& uuid, const std::string& updatedAt) {
    auto it = highlights_.find(uuid);
    if (it == highlights_.end() || it->second.deleted) return false;
    const HighlightRecord previous = it->second;
    it->second.deleted = true;
    it->second.updatedAt = std::max(updatedAt, previous.updatedAt);
    it->second.syncStatus = 1;
    if (flush()) return true;
    it->second = previous;
    return false;
}

std::vector<HighlightRecord> Database::listHighlights(const std::string& bookId, int chapterIdx, bool includeDeleted) const {
    std::vector<HighlightRecord> out;
    for (const auto& kv : highlights_) {
        const auto& h = kv.second;
        if (h.bookId != bookId) continue;
        if (chapterIdx >= 0 && h.chapterIdx != chapterIdx) continue;
        if (!includeDeleted && h.deleted) continue;
        out.push_back(h);
    }
    std::sort(out.begin(), out.end(), [](const HighlightRecord& a, const HighlightRecord& b) {
        if (a.chapterIdx != b.chapterIdx) return a.chapterIdx < b.chapterIdx;
        return a.startChar < b.startChar;
    });
    return out;
}

std::vector<HighlightRecord> Database::listPendingHighlights(const std::string& bookId) const {
    std::vector<HighlightRecord> out;
    for (const auto& kv : highlights_) {
        const auto& h = kv.second;
        if (h.bookId == bookId && h.syncStatus == 1) out.push_back(h);
    }
    return out;
}

} // namespace sr
