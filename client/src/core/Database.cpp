#include "Database.hpp"

#include <sqlite3.h>
#include <cstdio>
#include <ctime>
#include <random>

namespace sr {

namespace {
std::string colText(sqlite3_stmt* stmt, int col) {
    const unsigned char* s = sqlite3_column_text(stmt, col);
    return s ? reinterpret_cast<const char*>(s) : "";
}
} // namespace

Database::~Database() {
    close();
}

bool Database::open(const std::string& dbPath) {
    close();
#ifdef __SWITCH__
    if (sqlite3_open_v2(dbPath.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, "unix-none") != SQLITE_OK) {
        close();
        return false;
    }
    const char* pragmaMode = "PRAGMA journal_mode = MEMORY; PRAGMA synchronous = OFF; PRAGMA foreign_keys = ON;";
#else
    if (sqlite3_open(dbPath.c_str(), &db_) != SQLITE_OK) {
        close();
        return false;
    }
    const char* pragmaMode = "PRAGMA journal_mode = WAL; PRAGMA foreign_keys = ON;";
#endif

    char* pragmaErr = nullptr;
    if (sqlite3_exec(db_, pragmaMode, nullptr, nullptr, &pragmaErr) != SQLITE_OK) {
        if (pragmaErr) sqlite3_free(pragmaErr);
    }

    const char* schema = R"SQL(
        CREATE TABLE IF NOT EXISTS books (
            id                  TEXT PRIMARY KEY,
            title               TEXT NOT NULL,
            author              TEXT NOT NULL DEFAULT 'Desconhecido',
            description         TEXT NOT NULL DEFAULT '',
            tags                TEXT NOT NULL DEFAULT '',
            local_path          TEXT NOT NULL DEFAULT '',
            sha256              TEXT NOT NULL DEFAULT '',
            file_size           INTEGER NOT NULL DEFAULT 0,
            chapter_count       INTEGER NOT NULL DEFAULT 0,
            has_cover           INTEGER NOT NULL DEFAULT 0,
            is_downloaded       INTEGER NOT NULL DEFAULT 0,
            is_local_only       INTEGER NOT NULL DEFAULT 0,
            chapter_idx         INTEGER NOT NULL DEFAULT 0,
            char_offset         INTEGER NOT NULL DEFAULT 0,
            percent             REAL NOT NULL DEFAULT 0.0,
            progress_updated_at TEXT NOT NULL DEFAULT '',
            dirty_progress      INTEGER NOT NULL DEFAULT 0,
            last_opened_at      TEXT NOT NULL DEFAULT ''
        );

        CREATE TABLE IF NOT EXISTS highlights (
            uuid        TEXT PRIMARY KEY,
            book_id     TEXT NOT NULL,
            chapter_idx INTEGER NOT NULL,
            start_char  INTEGER NOT NULL,
            end_char    INTEGER NOT NULL,
            color_id    INTEGER NOT NULL DEFAULT 0,
            quote_text  TEXT NOT NULL,
            note        TEXT NOT NULL DEFAULT '',
            deleted     INTEGER NOT NULL DEFAULT 0,
            created_at  TEXT NOT NULL,
            updated_at  TEXT NOT NULL,
            sync_status INTEGER NOT NULL DEFAULT 1
        );

        CREATE INDEX IF NOT EXISTS idx_hl_book_chap ON highlights(book_id, chapter_idx);
    )SQL";

    char* err = nullptr;
    if (sqlite3_exec(db_, schema, nullptr, nullptr, &err) != SQLITE_OK) {
        if (err) sqlite3_free(err);
        close();
        return false;
    }
    return true;
}

void Database::close() {
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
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
    if (!db_) return false;
    const char* sql = R"SQL(
        INSERT INTO books (id, title, author, description, tags, sha256, file_size, chapter_count, has_cover, is_local_only)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, 0)
        ON CONFLICT(id) DO UPDATE SET
            title = excluded.title,
            author = excluded.author,
            description = excluded.description,
            tags = excluded.tags,
            sha256 = excluded.sha256,
            file_size = excluded.file_size,
            chapter_count = excluded.chapter_count,
            has_cover = excluded.has_cover,
            is_local_only = 0
    )SQL";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, b.id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, b.title.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, b.author.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, b.description.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, b.tags.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 6, b.sha256.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 7, static_cast<sqlite3_int64>(b.fileSize));
    sqlite3_bind_int(stmt, 8, b.chapterCount);
    sqlite3_bind_int(stmt, 9, b.hasCover ? 1 : 0);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool Database::upsertLocalOnlyBook(const BookRecord& b) {
    if (!db_) return false;
    const char* sql = R"SQL(
        INSERT INTO books (id, title, author, local_path, file_size, chapter_count, is_downloaded, is_local_only)
        VALUES (?, ?, ?, ?, ?, ?, 1, 1)
        ON CONFLICT(id) DO UPDATE SET
            local_path = excluded.local_path,
            file_size = excluded.file_size,
            chapter_count = CASE WHEN excluded.chapter_count > 0 THEN excluded.chapter_count ELSE books.chapter_count END,
            is_downloaded = 1
    )SQL";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, b.id.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, b.title.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, b.author.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 4, b.localPath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 5, static_cast<sqlite3_int64>(b.fileSize));
    sqlite3_bind_int(stmt, 6, b.chapterCount);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool Database::markBookDownloaded(const std::string& bookId, const std::string& localPath, uint64_t fileSize) {
    if (!db_) return false;
    const char* sql = "UPDATE books SET local_path = ?, file_size = ?, is_downloaded = 1 WHERE id = ?";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, localPath.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 2, static_cast<sqlite3_int64>(fileSize));
    sqlite3_bind_text(stmt, 3, bookId.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool Database::clearBookDownload(const std::string& bookId) {
    if (!db_) return false;
    const char* sql = "UPDATE books SET local_path = '', is_downloaded = 0 WHERE id = ?";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, bookId.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

static BookRecord readBookRow(sqlite3_stmt* stmt) {
    BookRecord b;
    b.id = colText(stmt, 0);
    b.title = colText(stmt, 1);
    b.author = colText(stmt, 2);
    b.description = colText(stmt, 3);
    b.tags = colText(stmt, 4);
    b.localPath = colText(stmt, 5);
    b.sha256 = colText(stmt, 6);
    b.fileSize = static_cast<uint64_t>(sqlite3_column_int64(stmt, 7));
    b.chapterCount = sqlite3_column_int(stmt, 8);
    b.hasCover = sqlite3_column_int(stmt, 9) != 0;
    b.isDownloaded = sqlite3_column_int(stmt, 10) != 0;
    b.isLocalOnly = sqlite3_column_int(stmt, 11) != 0;
    b.chapterIdx = sqlite3_column_int(stmt, 12);
    b.charOffset = static_cast<uint32_t>(sqlite3_column_int64(stmt, 13));
    b.percent = static_cast<float>(sqlite3_column_double(stmt, 14));
    b.progressUpdatedAt = colText(stmt, 15);
    b.dirtyProgress = sqlite3_column_int(stmt, 16) != 0;
    b.lastOpenedAt = colText(stmt, 17);
    return b;
}

bool Database::getBook(const std::string& bookId, BookRecord& out) const {
    if (!db_) return false;
    const char* sql =
        "SELECT id, title, author, description, tags, local_path, sha256, file_size, "
        "chapter_count, has_cover, is_downloaded, is_local_only, chapter_idx, char_offset, "
        "percent, progress_updated_at, dirty_progress, last_opened_at FROM books WHERE id = ?";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, bookId.c_str(), -1, SQLITE_TRANSIENT);
    bool found = false;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
        out = readBookRow(stmt);
        found = true;
    }
    sqlite3_finalize(stmt);
    return found;
}

std::vector<BookRecord> Database::listBooks(bool downloadedOnly) const {
    std::vector<BookRecord> result;
    if (!db_) return result;
    std::string sql =
        "SELECT id, title, author, description, tags, local_path, sha256, file_size, "
        "chapter_count, has_cover, is_downloaded, is_local_only, chapter_idx, char_offset, "
        "percent, progress_updated_at, dirty_progress, last_opened_at FROM books ";
    if (downloadedOnly) sql += "WHERE is_downloaded = 1 ";
    sql += "ORDER BY CASE WHEN last_opened_at != '' THEN 0 ELSE 1 END, last_opened_at DESC, title COLLATE NOCASE ASC";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return result;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        result.push_back(readBookRow(stmt));
    }
    sqlite3_finalize(stmt);
    return result;
}

bool Database::saveProgress(const std::string& bookId, int chapterIdx, uint32_t charOffset, float percent, const std::string& updatedAt, bool dirty) {
    if (!db_) return false;
    const char* sql =
        "UPDATE books SET chapter_idx = ?, char_offset = ?, percent = ?, progress_updated_at = ?, "
        "dirty_progress = ?, last_opened_at = ? WHERE id = ?";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int(stmt, 1, chapterIdx);
    sqlite3_bind_int64(stmt, 2, static_cast<sqlite3_int64>(charOffset));
    sqlite3_bind_double(stmt, 3, static_cast<double>(percent));
    sqlite3_bind_text(stmt, 4, updatedAt.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 5, dirty ? 1 : 0);
    sqlite3_bind_text(stmt, 6, updatedAt.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 7, bookId.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool Database::applyRemoteProgress(const std::string& bookId, int chapterIdx, uint32_t charOffset, float percent, const std::string& updatedAt) {
    if (!db_ || updatedAt.empty()) return false;
    BookRecord cur;
    if (!getBook(bookId, cur)) return false;
    if (!cur.progressUpdatedAt.empty() && updatedAt <= cur.progressUpdatedAt) return true;
    const char* sql =
        "UPDATE books SET chapter_idx = ?, char_offset = ?, percent = ?, progress_updated_at = ?, dirty_progress = 0 WHERE id = ?";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int(stmt, 1, chapterIdx);
    sqlite3_bind_int64(stmt, 2, static_cast<sqlite3_int64>(charOffset));
    sqlite3_bind_double(stmt, 3, static_cast<double>(percent));
    sqlite3_bind_text(stmt, 4, updatedAt.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 5, bookId.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool Database::markProgressSynced(const std::string& bookId) {
    if (!db_) return false;
    const char* sql = "UPDATE books SET dirty_progress = 0 WHERE id = ?";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, bookId.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool Database::upsertHighlight(const HighlightRecord& h) {
    if (!db_) return false;
    const char* sql = R"SQL(
        INSERT INTO highlights (uuid, book_id, chapter_idx, start_char, end_char, color_id, quote_text, note, deleted, created_at, updated_at, sync_status)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        ON CONFLICT(uuid) DO UPDATE SET
            chapter_idx = excluded.chapter_idx,
            start_char = excluded.start_char,
            end_char = excluded.end_char,
            color_id = excluded.color_id,
            quote_text = excluded.quote_text,
            note = excluded.note,
            deleted = excluded.deleted,
            updated_at = excluded.updated_at,
            sync_status = excluded.sync_status
        WHERE excluded.updated_at >= highlights.updated_at
    )SQL";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, h.uuid.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, h.bookId.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 3, h.chapterIdx);
    sqlite3_bind_int64(stmt, 4, static_cast<sqlite3_int64>(h.startChar));
    sqlite3_bind_int64(stmt, 5, static_cast<sqlite3_int64>(h.endChar));
    sqlite3_bind_int(stmt, 6, h.colorId);
    sqlite3_bind_text(stmt, 7, h.quoteText.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 8, h.note.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 9, h.deleted ? 1 : 0);
    sqlite3_bind_text(stmt, 10, h.createdAt.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 11, h.updatedAt.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(stmt, 12, h.syncStatus);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

bool Database::softDeleteHighlight(const std::string& uuid, const std::string& updatedAt) {
    if (!db_) return false;
    const char* sql = "UPDATE highlights SET deleted = 1, updated_at = ?, sync_status = 1 WHERE uuid = ?";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, updatedAt.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, uuid.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = (sqlite3_step(stmt) == SQLITE_DONE);
    sqlite3_finalize(stmt);
    return ok;
}

static HighlightRecord readHighlightRow(sqlite3_stmt* stmt) {
    HighlightRecord h;
    h.uuid = colText(stmt, 0);
    h.bookId = colText(stmt, 1);
    h.chapterIdx = sqlite3_column_int(stmt, 2);
    h.startChar = static_cast<uint32_t>(sqlite3_column_int64(stmt, 3));
    h.endChar = static_cast<uint32_t>(sqlite3_column_int64(stmt, 4));
    h.colorId = sqlite3_column_int(stmt, 5);
    h.quoteText = colText(stmt, 6);
    h.note = colText(stmt, 7);
    h.deleted = sqlite3_column_int(stmt, 8) != 0;
    h.createdAt = colText(stmt, 9);
    h.updatedAt = colText(stmt, 10);
    h.syncStatus = sqlite3_column_int(stmt, 11);
    return h;
}

std::vector<HighlightRecord> Database::listHighlights(const std::string& bookId, int chapterIdx, bool includeDeleted) const {
    std::vector<HighlightRecord> out;
    if (!db_) return out;
    std::string sql =
        "SELECT uuid, book_id, chapter_idx, start_char, end_char, color_id, quote_text, note, "
        "deleted, created_at, updated_at, sync_status FROM highlights WHERE book_id = ? ";
    if (chapterIdx >= 0) sql += "AND chapter_idx = ? ";
    if (!includeDeleted) sql += "AND deleted = 0 ";
    sql += "ORDER BY chapter_idx ASC, start_char ASC";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_text(stmt, 1, bookId.c_str(), -1, SQLITE_TRANSIENT);
    if (chapterIdx >= 0) sqlite3_bind_int(stmt, 2, chapterIdx);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        out.push_back(readHighlightRow(stmt));
    }
    sqlite3_finalize(stmt);
    return out;
}

std::vector<HighlightRecord> Database::listPendingHighlights(const std::string& bookId) const {
    std::vector<HighlightRecord> out;
    if (!db_) return out;
    const char* sql =
        "SELECT uuid, book_id, chapter_idx, start_char, end_char, color_id, quote_text, note, "
        "deleted, created_at, updated_at, sync_status FROM highlights WHERE book_id = ? AND sync_status = 1";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return out;
    sqlite3_bind_text(stmt, 1, bookId.c_str(), -1, SQLITE_TRANSIENT);
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        out.push_back(readHighlightRow(stmt));
    }
    sqlite3_finalize(stmt);
    return out;
}

bool Database::markHighlightsSynced(const std::vector<std::string>& uuids) {
    if (!db_ || uuids.empty()) return true;
    const char* sql = "UPDATE highlights SET sync_status = 0 WHERE uuid = ?";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) return false;
    for (const auto& id : uuids) {
        sqlite3_reset(stmt);
        sqlite3_bind_text(stmt, 1, id.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_step(stmt);
    }
    sqlite3_finalize(stmt);
    return true;
}

} // namespace sr
