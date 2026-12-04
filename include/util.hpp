#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace cloud {

inline constexpr std::uint64_t MaxFile = 4'294'967'295ULL;
inline constexpr char Directory[] = "sdmc:/switch/QuarkDriveNX";
inline constexpr char DownloadDirectory[] = "sdmc:/switch/QuarkDriveNX/downloads";
inline constexpr char DefaultPlayer[] = "sdmc:/switch/nxmp/nxmp.nro";

struct Config {
    std::string url;
    std::string host;
    std::string key;
    std::string pin;
};

struct Rune {
    int value;
    std::size_t length;
};

Rune utf8(std::string_view value);
bool localIPv4(std::string_view text);
bool validId(std::string_view id, bool job = false);
bool parseConfig(std::string_view input, Config& config);
bool validPlayLink(std::string_view link, std::string_view expectedHost);
bool validAuthLink(std::string_view link);
std::string safeFileName(std::string_view raw);
std::string sizedName(std::string_view clean, unsigned suffix);
std::string humanSize(std::uint64_t size);

}
