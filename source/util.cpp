#include "util.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>

namespace cloud {
namespace {

bool digit(char ch) { return ch >= '0' && ch <= '9'; }
bool lowerHex(char ch) { return digit(ch) || (ch >= 'a' && ch <= 'f'); }
bool alpha(char ch) {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}
bool alnum(char ch) { return alpha(ch) || digit(ch); }

bool parseNumber(std::string_view value, unsigned& number, unsigned max) {
    if (value.empty() || (value.size() > 1 && value.front() == '0') || value.size() > 5) return false;
    number = 0;
    for (const char ch : value) {
        if (!digit(ch)) return false;
        number = 10*number + static_cast<unsigned>(ch - '0');
        if (number > max) return false;
    }
    return true;
}

bool authority(std::string_view text, std::string_view& addr) {
    const auto position = text.rfind(':');
    if (position == std::string_view::npos) return false;
    addr = text.substr(0, position);
    unsigned port = 0;
    return localIPv4(addr) && parseNumber(text.substr(position + 1), port, 65535) && port >= 1024;
}

bool printableASCII(std::string_view input) {
    return std::all_of(input.begin(), input.end(), [](unsigned char ch) {
        return ch >= 33 && ch <= 126 && ch != '\\' && ch != '"';
    });
}

void trimName(std::string& name) {
    const auto start = name.find_first_not_of(" .");
    if (start == std::string::npos) {
        name.clear();
        return;
    }
    name.erase(0, start);
    while (!name.empty() && (name.back() == ' ' || name.back() == '.')) name.pop_back();
}

std::string_view extension(std::string_view name) {
    const auto dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 == name.size() ||
        name.size() - dot > 12) return {};
    const auto end = name.substr(dot);
    if (!std::all_of(end.begin() + 1, end.end(), alnum)) return {};
    return end;
}

bool blockedRune(int value) {
    return value < 32 || (value >= 0x7f && value <= 0x9f) || value == 0x061c ||
           (value >= 0x200b && value <= 0x200f) || (value >= 0x2028 && value <= 0x202e) ||
           (value >= 0x2060 && value <= 0x206f) || value == 0xfeff;
}

}

Rune utf8(std::string_view data) {
    if (data.empty()) return {0, 0};
    const auto c = static_cast<unsigned char>(data[0]);
    if (c < 0x80) return {c, 1};
    int n = 0;
    int scalar = 0;
    unsigned minimum = 0;
    if (c >= 0xc2 && c <= 0xdf) { n = 2; scalar = c & 0x1f; minimum = 0x80; }
    else if (c >= 0xe0 && c <= 0xef) { n = 3; scalar = c & 0x0f; minimum = 0x800; }
    else if (c >= 0xf0 && c <= 0xf4) { n = 4; scalar = c & 0x07; minimum = 0x10000; }
    else return {0xfffd, 1};
    if (data.size() < static_cast<std::size_t>(n)) return {0xfffd, 1};
    for (int i = 1; i < n; ++i) {
        const auto b = static_cast<unsigned char>(data[i]);
        if ((b & 0xc0) != 0x80) return {0xfffd, 1};
        scalar = (scalar << 6) | (b & 63);
    }
    if (static_cast<unsigned>(scalar) < minimum || scalar > 0x10ffff ||
        (scalar >= 0xd800 && scalar <= 0xdfff)) return {0xfffd, 1};
    return {scalar, static_cast<std::size_t>(n)};
}

bool localIPv4(std::string_view text) {
    std::array<unsigned, 4> octets{};
    for (std::size_t i = 0; i < octets.size(); ++i) {
        const auto dot = text.find('.');
        if ((i == 3) != (dot == std::string_view::npos) || !parseNumber(text.substr(0, dot), octets[i], 255))
            return false;
        if (dot != std::string_view::npos) text.remove_prefix(dot + 1);
    }
    return octets[0] == 10 || octets[0] == 127 || (octets[0] == 172 && octets[1] >= 16 && octets[1] <= 31) ||
           (octets[0] == 192 && octets[1] == 168);
}

bool validId(std::string_view id, bool job) {
    if (job) return id.size() == 24 && std::all_of(id.begin(), id.end(), lowerHex);
    return !id.empty() && id.size() <= 128 && alnum(id.front()) &&
           std::all_of(id.begin(), id.end(), [](char c) { return alnum(c) || c == '-' || c == '_'; });
}

bool parseConfig(std::string_view input, Config& destination) {
    Config value;
    if (input.size() > 1600) return false;
    while (!input.empty()) {
        const auto end = input.find('\n');
        auto line = input.substr(0, end);
        input.remove_prefix(end == std::string_view::npos ? input.size() : end + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty() || line.front() == '#') continue;
        const auto split = line.find('=');
        if (split == std::string_view::npos) return false;
        const auto key = line.substr(0, split);
        const auto data = line.substr(split + 1);
        std::string* field = key == "url" ? &value.url : key == "key" ? &value.key :
                             key == "pin" ? &value.pin : nullptr;
        if (!field || !field->empty() || data.empty() || !printableASCII(data)) return false;
        field->assign(data);
    }
    const std::string_view url = value.url;
    std::string_view host;
    if (url.substr(0, 8) != "https://" || !authority(url.substr(8), host) ||
        value.key.size() != 64 || !std::all_of(value.key.begin(), value.key.end(), lowerHex) ||
        value.pin.compare(0, 8, "sha256//") != 0 || value.pin.size() != 52 || value.pin.back() != '=' ||
        !std::all_of(value.pin.begin() + 8, value.pin.end() - 1, [](char c) {
            return alnum(c) || c == '+' || c == '/';
        })) return false;
    value.host.assign(host);
    destination = std::move(value);
    return true;
}

bool validPlayLink(std::string_view link, std::string_view expectedHost) {
    if (link.size() > 200 || link.substr(0, 7) != "http://" || !printableASCII(link)) return false;
    link.remove_prefix(7);
    const auto pathPos = link.find('/');
    if (pathPos == std::string_view::npos) return false;
    std::string_view host;
    if (!authority(link.substr(0, pathPos), host) || host != expectedHost) return false;
    const auto route = link.substr(pathPos);
    if (route.size() < 54 || route.substr(0, 7) != "/media/" || route.substr(47, 7) != "/video." ||
        !std::all_of(route.begin() + 7, route.begin() + 47, lowerHex)) return false;
    const auto suffix = route.substr(54);
    return !suffix.empty() && suffix.size() < 8 && std::all_of(suffix.begin(), suffix.end(), alnum);
}

bool validAuthLink(std::string_view link) {
    if (link.size() > 756 || link.substr(0, 8) != "https://" || !printableASCII(link) ||
        link.find('#') != std::string_view::npos) return false;
    link.remove_prefix(8);
    const auto split = link.find('/');
    if (split == std::string_view::npos) return false;
    auto host = link.substr(0, split);
    if (host.size() > 4 && host.substr(host.size() - 4) == ":443") host.remove_suffix(4);
    if (!std::all_of(host.begin(), host.end(), [](char c) { return alnum(c) || c == '-' || c == '.'; }))
        return false;
    return host == "quark.cn" || (host.size() > 9 && host.substr(host.size() - 9) == ".quark.cn");
}

std::string safeFileName(std::string_view raw) {
    constexpr std::string_view forbidden = ":/\\<>\"|?*";
    std::string clean;
    while (!raw.empty()) {
        const Rune rune = utf8(raw);
        if (blockedRune(rune.value) || rune.value == 0xfffd ||
            (rune.value < 128 && forbidden.find(static_cast<char>(rune.value)) != std::string_view::npos))
            clean += '_';
        else
            clean.append(raw.substr(0, rune.length));
        raw.remove_prefix(rune.length);
    }
    trimName(clean);
    if (clean.empty()) clean = "网盘文件";
    const auto dot = clean.find('.');
    std::string base = clean.substr(0, dot);
    std::transform(base.begin(), base.end(), base.begin(), [](char c) {
        return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c;
    });
    if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL" ||
        (base.size() == 4 && (base.substr(0, 3) == "COM" || base.substr(0, 3) == "LPT") && digit(base[3])))
        clean.insert(0, "_");
    if (clean.size() <= 160) return clean;
    const std::string suffix(extension(clean));
    const std::size_t size = 160 - suffix.size();
    std::size_t cut = 0;
    while (cut < clean.size()) {
        const auto step = utf8(std::string_view(clean).substr(cut)).length;
        if (cut + step > size) break;
        cut += step;
    }
    clean.resize(cut);
    trimName(clean);
    if (clean.empty()) clean = "网盘文件";
    return clean + suffix;
}

std::string sizedName(std::string_view clean, unsigned suffix) {
    if (!suffix) return std::string(clean);
    const auto ext = extension(clean);
    return std::string(clean.substr(0, clean.size() - ext.size())) + " (" + std::to_string(suffix + 1) + ")" +
           std::string(ext);
}

std::string humanSize(std::uint64_t bytes) {
    if (bytes < 1024) return std::to_string(bytes) + " B";
    const char* unit = "KiB";
    double amount = static_cast<double>(bytes) / 1024.;
    if (amount >= 1024.) { amount /= 1024.; unit = "MiB"; }
    if (amount >= 1024.) { amount /= 1024.; unit = "GiB"; }
    char value[40];
    std::snprintf(value, sizeof(value), "%.1f %s", amount, unit);
    return value;
}

}
