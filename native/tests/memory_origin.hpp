#pragma once

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

#include "qdnx_media.hpp"

#define REQUIRE(test) do { if (!(test)) { std::cerr << __LINE__ << ": " #test "\n"; std::exit(1); } } while (0)

class MemoryOrigin final : public qdnx::Http {
public:
    enum class Reply { Range, Whole, BadRange, Changed, Denied };
    std::vector<std::uint8_t> file;
    Reply mode = Reply::Range;
    bool denyLink = false;
    std::atomic<unsigned> links{0}, reads{0};
    std::atomic<std::size_t> received{0};
    std::chrono::microseconds linkDelay{}, firstByteDelay{}, chunkDelay{}, interruption{};
    std::uint64_t interruptAt = 0;

    qdnx::HttpResponse send(const qdnx::HttpRequest& request, const std::atomic_bool& cancel,
                            qdnx::BodySink* sink) override {
        using namespace qdnx;
        using namespace std::chrono;
        if (cancel.load()) return {{}, {}, {Error::Cancelled}};
        HttpResponse r;
        r.headers.status = 200;
        if (request.route == Route::Drive) {
            REQUIRE(!sink && request.body == R"({"fids":["test-file"]})");
            ++links;
            if (denyLink) { r.headers.status = 403; return r; }
            if (!wait(linkDelay, cancel)) return {{}, {}, {Error::Cancelled}};
            r.body = R"({"status":200,"code":0,"data":[{"fid":"test-file","size":)" +
                std::to_string(file.size()) + R"(,"download_url":"https://test.quark.cn/mock"}]})";
            return r;
        }
        REQUIRE(request.route == Route::Media && sink && request.url == "https://test.quark.cn/mock");
        REQUIRE(!request.range.empty());
        ++reads;
        if (mode == Reply::Denied) { r.headers.status = 403; return r; }
        const auto dash = request.range.find('-');
        REQUIRE(dash != std::string::npos);
        const auto begin = number(std::string_view(request.range).substr(0, dash));
        const auto end = number(std::string_view(request.range).substr(dash + 1));
        REQUIRE(begin && end && *begin <= *end && *end < file.size());
        const auto started = clockUs();
        auto delay = firstByteDelay;
        if (interruptAt && *begin <= interruptAt && interruptAt <= *end) delay += interruption;
        if (!wait(delay, cancel)) return {{}, {}, {Error::Cancelled}};
        r.timing.measured = request.measure;
        r.timing.firstByte = clockUs() - started;
        r.headers.etag = mode == Reply::Changed ? "\"other-version\"" : "\"fixture\"";
        const auto length = static_cast<std::size_t>(*end - *begin + 1);
        const auto start = mode == Reply::Whole ? 0 : static_cast<std::size_t>(*begin);
        const auto transfer = mode == Reply::Whole ? file.size() : length;
        r.headers.length = transfer;
        r.headers.type = "application/octet-stream";
        if (mode != Reply::Whole) {
            r.headers.status = 206;
            r.headers.range = "bytes " + std::to_string(mode == Reply::BadRange ? *begin + 1 : *begin) +
                "-" + std::to_string(*end) + "/" + std::to_string(file.size());
        }
        for (std::size_t i = 0; i < transfer && !cancel.load(); ) {
            const auto part = std::min<std::size_t>(transfer - i, 32768);
            if (!wait(chunkDelay, cancel)) break;
            if ((i == 0 && !sink->prepare(r.headers)) ||
                !sink->write(reinterpret_cast<const char*>(file.data() + start + i), part)) break;
            received += part;
            r.timing.received += part;
            i += part;
        }
        r.timing.elapsed = clockUs() - started;
        return r;
    }
    void clear() override {}

private:
    static bool wait(std::chrono::microseconds time, const std::atomic_bool& cancel) {
        using namespace std::chrono;
        const auto until = steady_clock::now() + time;
        while (!cancel.load() && steady_clock::now() < until)
            std::this_thread::sleep_until(std::min(until, steady_clock::now() + milliseconds(10)));
        return !cancel.load();
    }
};

inline std::string requestId() { return "desktop-test-request"; }
