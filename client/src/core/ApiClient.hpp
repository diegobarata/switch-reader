#pragma once

#include "Database.hpp"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

namespace sr {

struct ApiResult {
    enum class Kind {
        Health,
        Catalog,
        CoverDownloaded,
        BookDownloaded,
        ProgressSynced,
        HighlightsSynced
    };
    Kind kind;
    bool ok = false;
    std::string bookId;
    std::string localPath;
    uint64_t fileSize = 0;
    std::string error;
    std::vector<BookRecord> catalog;
    int remoteChapterIdx = 0;
    uint32_t remoteCharOffset = 0;
    float remotePercent = 0.0f;
    std::string remoteUpdatedAt;
    std::vector<HighlightRecord> remoteHighlights;
    std::vector<std::string> pushedHighlightUuids;
};

class ApiClient {
public:
    ApiClient();
    ~ApiClient();

    ApiClient(const ApiClient&) = delete;
    ApiClient& operator=(const ApiClient&) = delete;

    void start(const std::string& caCertPath);
    void stop();

    void configure(const std::string& serverUrl, const std::string& apiKey);

    void enqueueHealthCheck();
    void enqueueFetchCatalog();
    void enqueueDownloadCover(const std::string& bookId, const std::string& destPath);
    void enqueueDownloadBook(const std::string& bookId, const std::string& destPath);
    void enqueueSyncProgress(const BookRecord& book);
    void enqueueSyncHighlights(const std::string& bookId, const std::vector<HighlightRecord>& pending);

    void cancelActiveDownload();
    float downloadProgress() const { return downloadProgress_.load(); }
    std::string activeDownloadBookId() const;
    bool isBusy() const { return busy_.load(); }

    std::vector<ApiResult> pollResults();

    static void enforceCoverCacheLru(const std::string& coversDir, uint64_t maxBytes = 50ULL * 1024 * 1024);

private:
    void workerLoop();
    void pushResult(ApiResult res);

    std::string caCertPath_;
    mutable std::mutex cfgMutex_;
    std::string serverUrl_;
    std::string apiKey_;

    std::thread worker_;
    std::mutex queueMutex_;
    std::condition_variable cv_;
    std::queue<std::function<void()>> tasks_;
    std::atomic<bool> running_{false};
    std::atomic<bool> busy_{false};
    std::atomic<bool> cancelDownload_{false};
    std::atomic<float> downloadProgress_{0.0f};
    mutable std::mutex dlMutex_;
    std::string activeDownloadBookId_;

    std::mutex resultsMutex_;
    std::vector<ApiResult> results_;
};

} // namespace sr
