#include "client.hpp"

#include <switch.h>
#include <curl/curl.h>
#include <jansson.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <utility>

namespace cloud {
namespace {
constexpr const char* ConfigFile = "sdmc:/switch/QuarkDriveNX/client.ini";
constexpr const char* CaFile = "sdmc:/switch/QuarkDriveNX/bridge-ca.pem";
constexpr std::size_t MaxJson = 64 * 1024;

struct JsonRelease { void operator()(json_t* obj) const { json_decref(obj); } };
struct CurlRelease { void operator()(CURL* obj) const { curl_easy_cleanup(obj); } };
struct HttpsHeaders { void operator()(curl_slist* h) const { curl_slist_free_all(h); } };
using Json = std::unique_ptr<json_t, JsonRelease>;

Answer failure(std::string message) {
    Answer value;
    value.message = std::move(message);
    return value;
}

bool fileExists(const char* path) {
    struct stat info{};
    return !stat(path, &info) && S_ISREG(info.st_mode);
}

std::string_view field(json_t* object, const char* key) {
    auto* value = json_object_get(object, key);
    return json_is_string(value) ? std::string_view(json_string_value(value), json_string_length(value))
                                 : std::string_view();
}

bool boolean(json_t* object, const char* key) {
    return json_is_true(json_object_get(object, key));
}

std::int64_t number(json_t* object, const char* key) {
    auto* data = json_object_get(object, key);
    return json_is_integer(data) ? json_integer_value(data) : -1;
}

struct Sink {
    std::string json;
    FILE* file = nullptr;
    std::uint64_t limit = MaxJson;
    std::uint64_t count = 0;
    Progress* progress = nullptr;
};

size_t append(char* data, size_t size, size_t count, void* object) {
    auto& sink = *static_cast<Sink*>(object);
    if (size && count > SIZE_MAX / size) return 0;
    const auto length = size * count;
    if (sink.progress->cancel.load() || length > sink.limit - sink.count) return 0;
    if (sink.file) {
        if (std::fwrite(data, 1, length, sink.file) != length) return 0;
        sink.progress->received.store(sink.count + length);
    } else {
        sink.json.append(data, length);
    }
    sink.count += length;
    return length;
}

int onProgress(void* data, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return static_cast<Progress*>(data)->cancel.load() ? 1 : 0;
}

struct Response {
    long http = 0;
    CURLcode result = CURLE_FAILED_INIT;
};

Response request(const Config& cfg, std::string_view endpoint, std::string_view method,
                 const std::string& body, Sink& sink, long timeout) {
    if (sink.progress->cancel.load()) return {0, CURLE_ABORTED_BY_CALLBACK};
    std::unique_ptr<CURL, CurlRelease> curl(curl_easy_init());
    if (!curl) return {};
    const std::string url = cfg.url + std::string(endpoint);
    const std::string auth = "Authorization: Bearer " + cfg.key;
    curl_slist* list = curl_slist_append(nullptr, auth.c_str());
    if (!list) return {};
    if (method == "POST") {
        curl_slist* extra = curl_slist_append(list, "Content-Type: application/json");
        if (!extra) { curl_slist_free_all(list); return {}; }
        list = extra;
    }
    std::unique_ptr<curl_slist, HttpsHeaders> headers(list);
    CURL* c = curl.get();
    // Do not follow redirects, use an ambient proxy, or weaken the paired TLS identity.
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, list);
    curl_easy_setopt(c, CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTPS));
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_PROXY, "");
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 6L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, timeout);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(c, CURLOPT_CAINFO, CaFile);
    if (curl_easy_setopt(c, CURLOPT_PINNEDPUBLICKEY, cfg.pin.c_str()) != CURLE_OK)
        return {0, CURLE_SSL_PINNEDPUBKEYNOTMATCH};
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, append);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, onProgress);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, sink.progress);
    if (method == "POST") {
        curl_easy_setopt(c, CURLOPT_POST, 1L);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, body.c_str());
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    } else if (method == "DELETE") {
        curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, "DELETE");
    }
    Response reply;
    reply.result = curl_easy_perform(c);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &reply.http);
    return reply;
}

std::string describe(Response res) {
    if (res.result == CURLE_ABORTED_BY_CALLBACK) return "已取消。";
    if (res.result == CURLE_SSL_CACERT_BADFILE || res.result == CURLE_SSL_PINNEDPUBKEYNOTMATCH ||
        res.result == CURLE_PEER_FAILED_VERIFICATION || res.result == CURLE_SSL_CONNECT_ERROR)
        return "无法验证电脑证书，请核对配对文件和 Switch 的时间。";
    if (res.result == CURLE_OPERATION_TIMEDOUT) return "连接超时，请检查 Wi-Fi 和桥接程序。";
    if (res.result == CURLE_WRITE_ERROR) return "数据写入失败，或接收大小超出预期。";
    return "连接电脑失败，请检查内网地址、桥接程序和防火墙。";
}

Json endpoint(const Config& cfg, const std::string& path, const char* method, const std::string& body,
              Progress& progress, std::string& message, long timeout = 84) {
    Sink sink;
    sink.progress = &progress;
    const auto res = request(cfg, path, method, body, sink, timeout);
    if (res.result != CURLE_OK) {
        message = describe(res);
        return {};
    }
    Json value(json_loadb(sink.json.data(), sink.json.size(), JSON_REJECT_DUPLICATES, nullptr));
    if (!value || !json_is_object(value.get())) {
        message = "电脑桥接返回了不受支持的数据。";
        return {};
    }
    if (res.http != 200 && res.http != 202) {
        const auto text = field(value.get(), "message");
        message = !text.empty() && text.size() <= 480 ? std::string(text) : "电脑拒绝了本次操作。";
        return {};
    }
    return value;
}

Answer copyToSd(const Config& cfg, const std::string& id, std::string_view name,
                std::uint64_t size, Progress& progress) {
    auto* fs = fsdevGetDeviceFileSystem("sdmc");
    s64 available = 0;
    if (!fs || R_FAILED(fsFsGetFreeSpace(fs, "/switch", &available)) ||
        available < 0 || static_cast<std::uint64_t>(available) < size + 2 * 1024 * 1024)
        return failure("SD 卡空间不足，或无法读取剩余空间。");
    if (mkdir(DownloadDirectory, 0755) && errno != EEXIST)
        return failure("无法创建 SD 卡下载目录。");
    struct stat dir{};
    if (stat(DownloadDirectory, &dir) || !S_ISDIR(dir.st_mode))
        return failure("下载路径不是目录。");
    const std::string base = std::string(DownloadDirectory) + '/';
    const std::string temp = base + ".qdnx-" + id + ".part";
    const int fd = open(temp.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0) return failure("无法创建独立的临时下载文件。");
    FILE* stream = fdopen(fd, "wb");
    if (!stream) {
        close(fd);
        std::remove(temp.c_str());
        return failure("无法写入 SD 卡。");
    }
    progress.total.store(size);
    progress.received.store(0);
    progress.phase.store(WorkPhase::Copying);
    Sink sink;
    sink.file = stream;
    sink.limit = size;
    sink.progress = &progress;
    const auto res = request(cfg, "/v1/jobs/" + id + "/file", "GET", {}, sink, 1200);
    const bool closed = std::fclose(stream) == 0;
    if (progress.cancel.load() || !closed || res.result != CURLE_OK || res.http != 200 || sink.count != size) {
        std::remove(temp.c_str());
        if (progress.cancel.load()) return failure("已取消，未保留半截文件。");
        if (!closed) return failure("SD 卡写入失败。");
        if (res.result != CURLE_OK) return failure(describe(res));
        return failure("传输未完成或大小不符，没有发布到下载目录。");
    }
    progress.phase.store(WorkPhase::Finalizing);
    const std::string clean = safeFileName(name);
    for (unsigned index = 0; index < 1000; ++index) {
        const std::string final = sizedName(clean, index);
        const std::string path = base + final;
        struct stat prior{};
        if (!stat(path.c_str(), &prior)) continue;
        if (errno != ENOENT) break;
        // native filesystem rename fails when the destination exists; never replace a user file
        if (R_SUCCEEDED(fsFsRenameFile(fs, temp.c_str() + 5, path.c_str() + 5))) {
            Answer answer;
            answer.ok = true;
            answer.saved = final;
            return answer;
        }
        if (stat(path.c_str(), &prior)) break;
    }
    std::remove(temp.c_str());
    return failure("无法保存下载文件；没有覆盖现有文件。");
}

}

bool loadConfig(Config& config) {
    FILE* file = std::fopen(ConfigFile, "rb");
    if (!file) return false;
    char buffer[1601];
    const auto len = std::fread(buffer, 1, sizeof buffer, file);
    const bool ok = !std::ferror(file);
    std::fclose(file);
    return ok && fileExists(CaFile) && parseConfig(std::string_view(buffer, len), config);
}

Answer readPage(const Config& config, const std::string& parent, int page, bool refresh, Progress& progress) {
    if (!validId(parent) || page < 0 || page > 9999) return failure("目录请求无效。");
    Answer out;
    auto result = endpoint(config, "/v1/list?parent=" + parent + "&page=" + std::to_string(page) +
                           "&refresh=" + (refresh ? "1" : "0"), "GET", {}, progress, out.message);
    if (!result) return out;
    json_t* rows = json_object_get(result.get(), "items");
    const auto total = number(result.get(), "total");
    if (!json_is_array(rows) || json_array_size(rows) > 14 || total < 0 || total > 12000 ||
        number(result.get(), "page") != page) return failure("目录分页数据无效。");
    out.page.page = page;
    out.page.total = static_cast<int>(total);
    out.page.more = boolean(result.get(), "more");
    out.page.playback = boolean(result.get(), "playback");
    for (std::size_t i = 0; i < json_array_size(rows); ++i) {
        json_t* row = json_array_get(rows, i);
        const auto id = field(row, "fid");
        const auto name = field(row, "name");
        if (!validId(id) || id == "0" || name.empty() || name.size() > 768 ||
            !json_is_boolean(json_object_get(row, "folder"))) return failure("目录中有无法读取的条目。");
        const auto size = number(row, "size");
        out.page.rows.push_back({std::string(id), std::string(name), boolean(row, "folder"),
                                 boolean(row, "playable"), size >= 0, size >= 0 ? std::uint64_t(size) : 0});
    }
    out.ok = true;
    return out;
}

void forgetJob(const Config& cfg, const std::string& job) {
    if (!validId(job, true)) return;
    Progress dummy;
    Sink sink;
    sink.progress = &dummy;
    (void)request(cfg, "/v1/jobs/" + job, "DELETE", {}, sink, 3);
}

Answer transfer(const Config& cfg, const std::string& parent, const Entry& entry, bool play, Progress& progress) {
    if (!validId(entry.fid) || !validId(parent) || entry.folder) return failure("请选择要传输的文件。");
    if (!entry.sized || entry.size > MaxFile) return failure("文件须有明确大小且小于 4 GiB。");
    progress.phase.store(WorkPhase::Preparing);
    const std::string body = "{\"parent\":\"" + parent + "\",\"fid\":\"" + entry.fid +
                             "\",\"mode\":\"" + (play ? "play" : "download") + "\"}";
    std::string error;
    auto accepted = endpoint(cfg, "/v1/jobs", "POST", body, progress, error);
    if (!accepted) return failure(error);
    std::string id(field(accepted.get(), "id"));
    if (!validId(id, true)) return failure("电脑未返回有效的任务编号。");
    const auto path = "/v1/jobs/" + id;
    auto cleanup = [&](std::string message) {
        forgetJob(cfg, id);
        return failure(std::move(message));
    };
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(17);
    while (!progress.cancel.load() && std::chrono::steady_clock::now() < deadline) {
        auto result = endpoint(cfg, path, "GET", {}, progress, error, 12);
        if (!result) return cleanup(error);
        const auto phase = field(result.get(), "phase");
        if (phase == "ready") {
            const auto size = number(result.get(), "size");
            const auto name = field(result.get(), "name");
            if (size < 0 || static_cast<std::uint64_t>(size) != entry.size || name.empty() || name.size() > 768)
                return cleanup("电脑准备的文件与目录记录不符。");
            if (play) {
                const auto url = field(result.get(), "media_url");
                if (!validPlayLink(url, cfg.host)) return cleanup("未取得受控的局域网播放地址。");
                Answer ready;
                ready.ok = true;
                ready.url = url;
                ready.job = id;
                return ready;
            }
            auto copied = copyToSd(cfg, id, name, static_cast<std::uint64_t>(size), progress);
            forgetJob(cfg, id);
            return copied;
        }
        if (phase == "failed") {
            const auto text = field(result.get(), "message");
            return cleanup(text.empty() || text.size() > 480 ? "电脑准备文件失败。" : std::string(text));
        }
        if (phase != "preparing") return cleanup("电脑端任务已取消或失效。");
        for (int n = 0; n < 10 && !progress.cancel.load(); ++n)
            std::this_thread::sleep_for(std::chrono::milliseconds(85));
    }
    return cleanup(progress.cancel.load() ? "已取消。" : "电脑准备文件超时。");
}

Answer getQr(const Config& cfg, Progress& progress) {
    Answer answer;
    auto doc = endpoint(cfg, "/v1/qr", "GET", {}, progress, answer.message, 12);
    if (!doc) return answer;
    const auto url = field(doc.get(), "url");
    const auto expires = number(doc.get(), "expires");
    if (url.empty() || expires <= 0) return failure("电脑还没有共享授权链接，请用 share-qr 后重试。");
    if (expires > 180 || !validAuthLink(url)) return failure("二维码链接未通过官方地址检查。");
    answer.ok = true;
    answer.url = url;
    answer.expires = static_cast<int>(expires);
    return answer;
}

bool playerInstalled() { return fileExists(DefaultPlayer); }

}
