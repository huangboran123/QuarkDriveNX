#pragma once

#include <array>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <curl/curl.h>
#include <switch.h>

#include "qdnx_client.hpp"
#include "qdnx_session.hpp"

namespace qdnx {

std::string nonce();
bool secureBytes(void* out, std::size_t size);
ResultOf<Password> askPassword(const char* title);
bool hasVault();
ResultOf<std::vector<std::uint8_t>> readVaultFile();
enum class VaultWrite { Failed, Saved, SavedWithBackup };
VaultWrite writeVaultFile(const std::vector<std::uint8_t>& value);
bool deleteVaultFiles();
#if defined(QDNX_BOREALIS)
ResultOf<VaultKey> automaticKey(bool create);
#endif

class CurlHttp final : public Http {
public:
    CurlHttp() = default;
    ~CurlHttp() override;
    CurlHttp(const CurlHttp&) = delete;
    CurlHttp& operator=(const CurlHttp&) = delete;
    bool init();
    HttpResponse send(const HttpRequest& request, const std::atomic_bool& cancel,
                      BodySink* sink = nullptr) override;
    bool supportsParallelDownload() const override { return true; }
    Problem downloadParallel(const ParallelDownloadSpec& spec, Output& out, Progress& progress,
                             const std::atomic_bool& cancel, Tick* writeUs = nullptr,
                             Tick (*now)() = nullptr) override;
#if defined(QDNX_RANGE_DIAG)
    void measureRanges(RangeBatch& legs, std::size_t count, const std::atomic_bool& cancel) override;
#endif
    void clear() override;
    std::string snapshot() override;
    bool restore(std::string_view records) override;

private:
    friend struct AuthorizedMediaAccess;
    CURL* session_ = nullptr;
    CURL* media_ = nullptr;
    // Cookie-free share (DNS + TLS sessions only) for cross-origin CDN handles.
    CURLSH* cdnShare_ = nullptr;
    std::array<std::mutex, CURL_LOCK_DATA_LAST> cdnLock_{};
#if defined(QDNX_NATIVE_NET)
    // Only first-party media handles can join the in-memory session jar.
    CURLSH* cookies_ = nullptr;
    std::array<std::mutex, CURL_LOCK_DATA_LAST> cookiesLock_{};
#endif
};

class SdOutput final : public Output {
public:
    explicit SdOutput(std::string_view name);
    ~SdOutput() override;
    SdOutput(const SdOutput&) = delete;
    SdOutput& operator=(const SdOutput&) = delete;
    Problem open(std::uint64_t size) override;
    Problem write(const char* data, std::size_t bytes) override;
    bool supportsRandomWrite() const override { return true; }
    Problem writeAt(std::uint64_t offset, const char* data, std::size_t bytes) override;
    ResultOf<std::string> finish() override;

private:
    struct WriteJob {
        std::uint64_t offset = 0;
        std::vector<char> data;
    };
    Problem enqueue(std::uint64_t offset, std::vector<char>&& block);
    void writerLoop();
    void stopWriter(bool abort);

    std::string clean_, temp_;
    FsFile file_{};
    FsFileSystem* fs_ = nullptr;
    std::uint64_t expected_ = 0, seqOffset_ = 0, written_ = 0;
    bool opened_ = false;
    std::vector<char> stage_;
    std::deque<WriteJob> queue_;
    std::size_t queuedBytes_ = 0;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::thread writer_;
    Problem writeError_{};
    bool closing_ = false, aborted_ = false;
};

}
