#include "hls_memory_origin.hpp"
#include "qdnx_native_http.hpp"

using namespace qdnx;
using namespace qdnx::fixtures;

int main() {
    MemoryHls server;
    const std::string vod = "#EXTM3U\n#EXT-X-TARGETDURATION:6\n#EXTINF:6.0,\npart0.ts\n#EXT-X-ENDLIST\n";
    std::string stream(188 * 64, '\0');
    for (std::size_t i = 0; i < stream.size(); i += 188) stream[i] = 0x47;
    for (const auto* tier : {"high", "super"}) {
        server.objects[std::string(Origin) + tier + "/index.m3u8"] = vod;
        server.objects[std::string(Origin) + tier + "/part0.ts"] = stream;
    }

    Client client(server, requestId);
    std::atomic_bool cancel{false};
    HlsLookupIssue issue;
    auto both = client.discoverHls(Fid, cancel, &issue);
    REQUIRE(both && both.value.count == 2 && !issue.problem);
    REQUIRE(both.value.at(1) == High && both.value.at(2) == Super);
    auto high = client.openHls(Fid, High, 1., cancel);
    auto super = client.openHls(Fid, Super, 3., cancel);
    REQUIRE(high && super);
    auto ranged = client.openHlsSegment(*high.value, 0, cancel);
    auto sequential = client.openHlsSegment(*super.value, 0, cancel);
    REQUIRE(ranged && ranged.value.access == HlsSegmentAccess::Ranged && ranged.value.file.size() == stream.size());
    REQUIRE(sequential && sequential.value.access == HlsSegmentAccess::Sequential &&
            sequential.value.file.size() == stream.size() && server.parts == 0);
    HttpHeaders headers;
    headers.status = 200;
    headers.type = "video/mp2t";
    headers.length = stream.size();
    REQUIRE(nativehttp::continuation(headers, stream.size(), 0, {}));
    REQUIRE(nativehttp::continuation(headers, stream.size(), 128, {}).error.kind == Error::NoRange);

    server.omitSuperLength = true;
    auto chunked = client.openHlsSegment(*super.value, 0, cancel);
    REQUIRE(chunked && chunked.value.access == HlsSegmentAccess::ReadWhole);
    const auto checked = client.readHlsSegment(*super.value, 0, cancel);
    REQUIRE(checked && checked.value.size() == stream.size() && hlsTransportStream(checked.value));
    REQUIRE(!hlsFullLength(1000., super.value->durationUs));

    server.badRange = true;
    auto one = client.discoverHls(Fid, cancel, &issue);
    REQUIRE(one && one.value.count == 1 && one.value.at(1) == Super && !issue.problem);
    REQUIRE(!client.openHlsSegment(*high.value, 0, cancel));
    server.badRange = false;
    server.refuseHigh = server.refuseSuper = true;
    auto blocked = client.discoverHls(Fid, cancel, &issue);
    REQUIRE(blocked && !blocked.value.count && issue.step == HlsLookupStep::Segment &&
            issue.problem.kind == Error::Restricted);
    REQUIRE(hlsLookupText(issue).find("服务器未授权") != std::string::npos);
    server.refuseHigh = server.refuseSuper = false;

    server.timeoutOffers = true;
    auto timeout = client.discoverHls(Fid, cancel, &issue);
    REQUIRE(!timeout && issue.step == HlsLookupStep::Offers && issue.problem.kind == Error::Timeout);
    REQUIRE(hlsLookupText(issue).find("超时") != std::string::npos);
    server.timeoutOffers = false;
    both = client.discoverHls(Fid, cancel, &issue);
    REQUIRE(both && both.value.count == 2 && !issue.problem);

    server.reply = offers(row("high", 960, 540, R"(,"is_trial":true)"));
    auto noTier = client.discoverHls(Fid, cancel, &issue);
    REQUIRE(noTier && !noTier.value.count && !issue.problem);
    REQUIRE(hlsLookupText(issue) == "未找到可用的云端转码");
    return 0;
}
