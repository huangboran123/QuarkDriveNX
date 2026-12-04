#pragma once
#include "memory_origin.hpp"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>

namespace qdnx::fixtures {
namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr char Origin[] = "https://media.quark.cn/";
constexpr char Fid[] = "test-hls-file";
constexpr HlsQuality High{HlsGrade::High, 960, 540}, Super{HlsGrade::Super, 1440, 810};

inline std::string row(const char* name, int width, int height, std::string_view extra = {},
                std::string_view address = {}) {
    const auto path = address.empty() ? std::string(Origin) + name + "/index.m3u8?private=manifest" :
        std::string(address);
    return "{\"resolution\":\"" + std::string(name) + "\",\"video_info\":{\"url\":\"" + path +
        "\",\"format\":\"m3u8\",\"codec\":\"h264\",\"finish\":true,\"width\":" + std::to_string(width) +
        ",\"height\":" + std::to_string(height) + std::string(extra) + "}}";
}

inline std::string offers(std::string first, std::string second = {}) {
    return R"({"status":200,"code":0,"data":{"fid":"test-hls-file","video_list":[)" + first +
        (second.empty() ? "" : "," + second) + "]}}";
}

struct MemoryHls final : Http {
    std::map<std::string, std::string> objects;
    std::string reply = offers(row("high", 960, 540), row("super", 1440, 810));
    bool refuseHigh = false, refuseSuper = false, badRange = false, forgedPayload = false;
    bool expireHighOnce = false, denyHighWhole = false;
    bool stallHighWhole = false;
    bool rangeForSuper = false;
    bool omitSuperLength = false, timeoutOffers = false;
    unsigned expires = 0;
    std::atomic<unsigned> parts{0}, probes{0}, variants{0}, late{0};
    std::atomic<unsigned> rangedPayloads{0};
    std::atomic_bool didCancelRead{false};

    void install(const fs::path& dir, const std::string& grade) {
        for (const auto& entry : fs::directory_iterator(dir / grade)) {
            if (!entry.is_regular_file()) continue;
            std::ifstream input(entry.path(), std::ios::binary);
            const auto name = entry.path().filename().generic_string();
            objects[std::string(Origin) + grade + "/" + name] =
                {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        }
    }

    HttpResponse send(const HttpRequest& req, const std::atomic_bool& cancel, BodySink* sink) override {
        if (cancel.load()) return {{}, {}, {Error::Cancelled}};
        HttpResponse r;
        r.headers.status = 200;
        if (req.route == Route::Drive) {
            REQUIRE(req.url == "https://drive.quark.cn/1/clouddrive/file/v2/play?pr=ucpro&fr=pc" && !sink);
            REQUIRE(req.body.find(R"("fid":"test-hls-file")") != std::string::npos);
            REQUIRE(req.body.find(R"("supports":"fmp4")") != std::string::npos);
            if (timeoutOffers) return {{}, {}, {Error::Timeout}};
            r.body = reply;
            ++variants;
            return r;
        }
        REQUIRE(req.route == Route::Media && sink && req.url.substr(0, sizeof(Origin)-1) == Origin);
        const bool high = req.url.find("/high/") != std::string::npos;
        const auto url = req.url.substr(0, req.url.find('?'));
        const auto it = objects.find(url);
        REQUIRE(it != objects.end());
        const bool manifest = req.url.find("/index.m3u8") != std::string::npos;
        if (manifest) REQUIRE(req.range.empty());
        if (!manifest && (high ? refuseHigh : refuseSuper)) { r.headers.status = 403; return r; }
        const std::string html = "<script>not-mpeg-ts</script>";
        const std::string_view body = !manifest && forgedPayload ? html : it->second;
        std::size_t total = body.size(), start = 0;
        r.headers.type = manifest ? "application/vnd.apple.mpegurl" :
            (url.find(".mp4") != std::string::npos || url.find(".m4s") != std::string::npos) ? "video/mp4" : "video/mp2t";
        if (!req.range.empty()) {
            const auto sep = req.range.find('-');
            REQUIRE(sep != std::string::npos);
            const auto first = number(std::string_view(req.range).substr(0, sep));
            const auto end = number(std::string_view(req.range).substr(sep + 1));
            REQUIRE(first && end && *first < body.size() && *first <= *end);
            const bool tinyProbe = *first == 0 && (*end == HlsProbeBytes - 1 || *end == HlsFmp4ProbeBytes - 1);
            if (tinyProbe) ++probes;
            else {
                REQUIRE(req.measure);
                ++rangedPayloads;
            }
            if (high || rangeForSuper) {
                start = static_cast<std::size_t>(*first);
                total = std::min<std::size_t>(body.size() - start, *end - *first + 1);
                r.headers.status = 206;
                r.headers.range = "bytes " + std::to_string(start + (badRange ? 1 : 0)) + "-" +
                    std::to_string(start + total - 1) +
                    "/" + std::to_string(body.size());
            }
        } else if (!manifest) {
            ++parts;
            if (high && stallHighWhole) {
                const auto end = std::chrono::steady_clock::now() + 8s;
                while (!cancel.load() && std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(10ms);
                if (cancel.load()) {
                    didCancelRead = true;
                    r.error = {Error::Cancelled};
                } else r.error = {Error::Timeout};
                return r;
            }
            if (high && denyHighWhole) { r.headers.status = 403; return r; }
            if (req.url.find("part4.ts") != std::string::npos || req.url.find("part5.ts") != std::string::npos) {
                ++late;
                if (high && expireHighOnce && !expires) { ++expires; r.headers.status = 403; return r; }
            }
        }
        if (manifest || high || !omitSuperLength || r.headers.status == 206) r.headers.length = total;
        if (!sink->prepare(r.headers)) { r.error = {Error::Network}; return r; }
        for (std::size_t i = 0; i < total; i += 4096) {
            if (!sink->write(body.data() + start + i, std::min<std::size_t>(4096, total - i))) {
                r.error = {Error::Network};
                break;
            }
        }
        return r;
    }
    void clear() override {}
};
}
