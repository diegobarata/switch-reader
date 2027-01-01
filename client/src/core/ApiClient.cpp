#include "ApiClient.hpp"

#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <string>
#ifdef _WIN32
#include <filesystem>
namespace fs = std::filesystem;
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

using json = nlohmann::json;

namespace sr {

namespace {

size_t writeToString(void* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::string*>(userdata);
    out->append(static_cast<const char*>(ptr), size * nmemb);
    return size * nmemb;
}

size_t writeToFile(void* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* f = static_cast<FILE*>(userdata);
    return std::fwrite(ptr, size, nmemb, f);
}

std::string normalizeBaseUrl(std::string url) {
    while (!url.empty() && url.back() == '/') url.pop_back();
    return url;
}

struct CurlHeaders {
    curl_slist* list = nullptr;
    ~CurlHeaders() {
        if (list) curl_slist_free_all(list);
    }
    void add(const std::string& h) { list = curl_slist_append(list, h.c_str()); }
};

void applyCommonOpts(CURL* curl, const std::string& caCertPath, const std::string& apiKey, CurlHeaders& headers, long timeoutSec = 20) {
    if (!caCertPath.empty()) {
        curl_easy_setopt(curl, CURLOPT_CAINFO, caCertPath.c_str());
    }
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeoutSec);
    if (!apiKey.empty()) {
        headers.add("Authorization: Bearer " + apiKey);
    }
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.list);
}

} // namespace

ApiClient::ApiClient() = default;

ApiClient::~ApiClient() {
    stop();
}

void ApiClient::start(const std::string& caCertPath) {
    if (running_.exchange(true)) return;
    caCertPath_ = caCertPath;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    worker_ = std::thread(&ApiClient::workerLoop, this);
}

void ApiClient::stop() {
    if (!running_.exchange(false)) return;
    cancelDownload_.store(true);
    cv_.notify_all();
    if (worker_.joinable()) worker_.join();
    curl_global_cleanup();
}

void ApiClient::configure(const std::string& serverUrl, const std::string& apiKey) {
    std::lock_guard<std::mutex> lock(cfgMutex_);
    serverUrl_ = normalizeBaseUrl(serverUrl);
    apiKey_ = apiKey;
}

void ApiClient::cancelActiveDownload() {
    cancelDownload_.store(true);
}

std::string ApiClient::activeDownloadBookId() const {
    std::lock_guard<std::mutex> lock(dlMutex_);
    return activeDownloadBookId_;
}

void ApiClient::pushResult(ApiResult res) {
    std::lock_guard<std::mutex> lock(resultsMutex_);
    results_.push_back(std::move(res));
}

std::vector<ApiResult> ApiClient::pollResults() {
    std::lock_guard<std::mutex> lock(resultsMutex_);
    std::vector<ApiResult> out;
    out.swap(results_);
    return out;
}

void ApiClient::workerLoop() {
    while (running_.load()) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(queueMutex_);
            cv_.wait(lock, [&]() { return !running_.load() || !tasks_.empty(); });
            if (!running_.load()) break;
            task = std::move(tasks_.front());
            tasks_.pop();
        }
        busy_.store(true);
        task();
        busy_.store(false);
    }
}

void ApiClient::enqueueHealthCheck() {
    std::lock_guard<std::mutex> lock(queueMutex_);
    tasks_.push([this]() {
        std::string url, key;
        {
            std::lock_guard<std::mutex> lk(cfgMutex_);
            url = serverUrl_ + "/api/v1/health";
            key = apiKey_;
        }
        ApiResult res;
        res.kind = ApiResult::Kind::Health;
        CURL* curl = curl_easy_init();
        if (!curl) { res.error = "curl_easy_init falhou"; pushResult(std::move(res)); return; }
        std::string body;
        CurlHeaders hdrs;
        applyCommonOpts(curl, caCertPath_, key, hdrs, 10);
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToString);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
        CURLcode rc = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_easy_cleanup(curl);
        if (rc == CURLE_OK && httpCode == 200) {
            res.ok = true;
        } else {
            res.error = (rc != CURLE_OK) ? curl_easy_strerror(rc) : ("HTTP " + std::to_string(httpCode));
        }
        pushResult(std::move(res));
    });
    cv_.notify_one();
}

void ApiClient::enqueueFetchCatalog() {
    std::lock_guard<std::mutex> lock(queueMutex_);
    tasks_.push([this]() {
        std::string url, key;
        {
            std::lock_guard<std::mutex> lk(cfgMutex_);
            url = serverUrl_ + "/api/v1/books?limit=500";
            key = apiKey_;
        }
        ApiResult res;
        res.kind = ApiResult::Kind::Catalog;
        CURL* curl = curl_easy_init();
        if (!curl) { res.error = "curl_easy_init falhou"; pushResult(std::move(res)); return; }
        std::string body;
        CurlHeaders hdrs;
        applyCommonOpts(curl, caCertPath_, key, hdrs, 20);
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToString);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
        CURLcode rc = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_easy_cleanup(curl);

        if (rc != CURLE_OK) {
            res.error = curl_easy_strerror(rc);
        } else if (httpCode != 200) {
            res.error = "Erro HTTP " + std::to_string(httpCode);
        } else {
            try {
                auto j = json::parse(body);
                for (const auto& item : j.value("items", json::array())) {
                    BookRecord b;
                    b.id = item.value("id", "");
                    b.title = item.value("title", "Sem título");
                    b.author = item.value("author", "Desconhecido");
                    b.description = item.value("description", "");
                    b.tags = item.value("tags", "");
                    b.sha256 = item.value("sha256", "");
                    b.fileSize = item.value("file_size", static_cast<uint64_t>(0));
                    b.chapterCount = item.value("chapter_count", 0);
                    b.hasCover = item.value("has_cover", false);
                    if (item.contains("progress") && item["progress"].is_object()) {
                        const auto& p = item["progress"];
                        b.chapterIdx = p.value("chapter_idx", 0);
                        b.charOffset = p.value("char_offset", static_cast<uint32_t>(0));
                        b.percent = p.value("percent", 0.0f);
                        b.progressUpdatedAt = p.value("updated_at", "");
                    }
                    if (!b.id.empty()) res.catalog.push_back(std::move(b));
                }
                res.ok = true;
            } catch (const std::exception& exc) {
                res.error = std::string("JSON inválido: ") + exc.what();
            }
        }
        pushResult(std::move(res));
    });
    cv_.notify_one();
}

void ApiClient::enqueueDownloadCover(const std::string& bookId, const std::string& destPath) {
    std::lock_guard<std::mutex> lock(queueMutex_);
    tasks_.push([this, bookId, destPath]() {
        std::string url, key;
        {
            std::lock_guard<std::mutex> lk(cfgMutex_);
            url = serverUrl_ + "/api/v1/books/" + bookId + "/cover";
            key = apiKey_;
        }
        ApiResult res;
        res.kind = ApiResult::Kind::CoverDownloaded;
        res.bookId = bookId;
        res.localPath = destPath;
        std::string partPath = destPath + ".part";
        FILE* f = std::fopen(partPath.c_str(), "wb");
        if (!f) { res.error = "Falha ao abrir arquivo de capa"; pushResult(std::move(res)); return; }

        CURL* curl = curl_easy_init();
        if (!curl) { std::fclose(f); pushResult(std::move(res)); return; }
        CurlHeaders hdrs;
        applyCommonOpts(curl, caCertPath_, key, hdrs, 15);
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToFile);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, f);
        CURLcode rc = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_easy_cleanup(curl);
        std::fclose(f);

        if (rc == CURLE_OK && httpCode == 200) {
            std::remove(destPath.c_str());
            res.ok = (std::rename(partPath.c_str(), destPath.c_str()) == 0);
        } else {
            std::remove(partPath.c_str());
        }
        pushResult(std::move(res));
    });
    cv_.notify_one();
}

void ApiClient::enqueueDownloadBook(const std::string& bookId, const std::string& destPath) {
    std::lock_guard<std::mutex> lock(queueMutex_);
    tasks_.push([this, bookId, destPath]() {
        cancelDownload_.store(false);
        downloadProgress_.store(0.0f);
        {
            std::lock_guard<std::mutex> lk(dlMutex_);
            activeDownloadBookId_ = bookId;
        }

        std::string url, key;
        {
            std::lock_guard<std::mutex> lk(cfgMutex_);
            url = serverUrl_ + "/api/v1/books/" + bookId + "/download";
            key = apiKey_;
        }

        ApiResult res;
        res.kind = ApiResult::Kind::BookDownloaded;
        res.bookId = bookId;
        res.localPath = destPath;
        std::string partPath = destPath + ".part";
        FILE* f = std::fopen(partPath.c_str(), "wb");
        if (!f) {
            res.error = "Falha ao criar arquivo no SD";
            {
                std::lock_guard<std::mutex> lk(dlMutex_);
                activeDownloadBookId_.clear();
            }
            pushResult(std::move(res));
            return;
        }

        CURL* curl = curl_easy_init();
        if (!curl) {
            std::fclose(f);
            res.error = "curl_easy_init falhou";
            std::remove(partPath.c_str());
            {
                std::lock_guard<std::mutex> lk(dlMutex_);
                activeDownloadBookId_.clear();
            }
            pushResult(std::move(res));
            return;
        }

        auto xferCb = [](void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) -> int {
            auto* self = static_cast<ApiClient*>(clientp);
            if (self->cancelDownload_.load()) return 1;
            if (dltotal > 0) {
                self->downloadProgress_.store(std::clamp(static_cast<float>(dlnow) / static_cast<float>(dltotal), 0.0f, 1.0f));
            }
            return 0;
        };

        CurlHeaders hdrs;
        applyCommonOpts(curl, caCertPath_, key, hdrs, 180);
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToFile);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, f);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, +xferCb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, this);

        CURLcode rc = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_easy_cleanup(curl);
        std::fclose(f);

        if (rc == CURLE_OK && httpCode == 200) {
            std::remove(destPath.c_str());
            if (std::rename(partPath.c_str(), destPath.c_str()) == 0) {
                res.ok = true;
#ifdef _WIN32
                std::error_code ec;
                res.fileSize = fs::file_size(destPath, ec);
#else
                struct stat st {};
                res.fileSize = (stat(destPath.c_str(), &st) == 0) ? static_cast<uint64_t>(st.st_size) : 0;
#endif
                downloadProgress_.store(1.0f);
            } else {
                res.error = "Erro ao salvar arquivo final";
            }
        } else {
            std::remove(partPath.c_str());
            res.error = (rc != CURLE_OK) ? curl_easy_strerror(rc) : ("Erro HTTP " + std::to_string(httpCode));
        }
        {
            std::lock_guard<std::mutex> lk(dlMutex_);
            activeDownloadBookId_.clear();
        }
        pushResult(std::move(res));
    });
    cv_.notify_one();
}

void ApiClient::enqueueSyncProgress(const BookRecord& book) {
    std::lock_guard<std::mutex> lock(queueMutex_);
    tasks_.push([this, book]() {
        std::string url, key;
        {
            std::lock_guard<std::mutex> lk(cfgMutex_);
            url = serverUrl_ + "/api/v1/books/" + book.id + "/progress";
            key = apiKey_;
        }
        ApiResult res;
        res.kind = ApiResult::Kind::ProgressSynced;
        res.bookId = book.id;

        json payload = {
            {"chapter_idx", book.chapterIdx},
            {"char_offset", book.charOffset},
            {"percent", book.percent},
            {"updated_at", book.progressUpdatedAt}
        };
        std::string reqBody = payload.dump();
        std::string respBody;

        CURL* curl = curl_easy_init();
        if (!curl) return;
        CurlHeaders hdrs;
        hdrs.add("Content-Type: application/json");
        applyCommonOpts(curl, caCertPath_, key, hdrs, 15);
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT");
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, reqBody.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(reqBody.size()));
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToString);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &respBody);
        CURLcode rc = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_easy_cleanup(curl);

        if (rc == CURLE_OK && httpCode == 200) {
            try {
                auto j = json::parse(respBody);
                res.ok = true;
                res.remoteChapterIdx = j.value("chapter_idx", 0);
                res.remoteCharOffset = j.value("char_offset", static_cast<uint32_t>(0));
                res.remotePercent = j.value("percent", 0.0f);
                res.remoteUpdatedAt = j.value("updated_at", "");
            } catch (...) {}
        }
        pushResult(std::move(res));
    });
    cv_.notify_one();
}

void ApiClient::enqueueSyncHighlights(const std::string& bookId, const std::vector<HighlightRecord>& pending) {
    std::lock_guard<std::mutex> lock(queueMutex_);
    tasks_.push([this, bookId, pending]() {
        std::string url, key;
        {
            std::lock_guard<std::mutex> lk(cfgMutex_);
            url = serverUrl_ + "/api/v1/books/" + bookId + "/highlights/sync";
            key = apiKey_;
        }
        ApiResult res;
        res.kind = ApiResult::Kind::HighlightsSynced;
        res.bookId = bookId;

        json arr = json::array();
        for (const auto& h : pending) {
            arr.push_back({
                {"uuid", h.uuid},
                {"chapter_idx", h.chapterIdx},
                {"start_char", h.startChar},
                {"end_char", h.endChar},
                {"color_id", h.colorId},
                {"quote_text", h.quoteText},
                {"note", h.note},
                {"deleted", h.deleted},
                {"created_at", h.createdAt},
                {"updated_at", h.updatedAt}
            });
        }
        std::string reqBody = json{{"items", arr}}.dump();
        std::string respBody;

        CURL* curl = curl_easy_init();
        if (!curl) return;
        CurlHeaders hdrs;
        hdrs.add("Content-Type: application/json");
        applyCommonOpts(curl, caCertPath_, key, hdrs, 20);
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, reqBody.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(reqBody.size()));
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeToString);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &respBody);
        CURLcode rc = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        curl_easy_cleanup(curl);

        if (rc == CURLE_OK && httpCode == 200) {
            try {
                auto j = json::parse(respBody);
                for (const auto& item : j.value("items", json::array())) {
                    HighlightRecord h;
                    h.uuid = item.value("uuid", "");
                    h.bookId = bookId;
                    h.chapterIdx = item.value("chapter_idx", 0);
                    h.startChar = item.value("start_char", static_cast<uint32_t>(0));
                    h.endChar = item.value("end_char", static_cast<uint32_t>(0));
                    h.colorId = item.value("color_id", 0);
                    h.quoteText = item.value("quote_text", "");
                    h.note = item.value("note", "");
                    h.deleted = item.value("deleted", 0) != 0;
                    h.createdAt = item.value("created_at", "");
                    h.updatedAt = item.value("updated_at", "");
                    h.syncStatus = 0;
                    if (!h.uuid.empty()) res.remoteHighlights.push_back(std::move(h));
                }
                res.ok = true;
            } catch (...) {}
        }
        pushResult(std::move(res));
    });
    cv_.notify_one();
}

void ApiClient::enforceCoverCacheLru(const std::string& coversDir, uint64_t maxBytes) {
#ifdef _WIN32
    struct Entry {
        fs::path path;
        uint64_t size;
        fs::file_time_type mtime;
    };
    std::vector<Entry> entries;
    uint64_t total = 0;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(coversDir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        uint64_t sz = e.file_size(ec);
        auto mt = e.last_write_time(ec);
        total += sz;
        entries.push_back({e.path(), sz, mt});
    }
    if (total <= maxBytes) return;
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        return a.mtime < b.mtime;
    });
    for (const auto& ent : entries) {
        if (total <= maxBytes) break;
        fs::remove(ent.path, ec);
        if (!ec) total -= ent.size;
    }
#else
    struct Entry {
        std::string path;
        uint64_t size;
        std::time_t mtime;
    };
    DIR* dir = opendir(coversDir.c_str());
    if (!dir) return;
    std::string base = coversDir;
    if (!base.empty() && base.back() != '/') base.push_back('/');

    std::vector<Entry> entries;
    uint64_t total = 0;
    struct dirent* ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        std::string full = base + name;
        struct stat st {};
        if (stat(full.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        uint64_t sz = static_cast<uint64_t>(st.st_size);
        total += sz;
        entries.push_back({std::move(full), sz, st.st_mtime});
    }
    closedir(dir);

    if (total <= maxBytes) return;
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        return a.mtime < b.mtime;
    });
    for (const auto& e : entries) {
        if (total <= maxBytes) break;
        if (std::remove(e.path.c_str()) == 0) total -= e.size;
    }
#endif
}

} // namespace sr
