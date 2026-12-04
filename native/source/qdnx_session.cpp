#include "qdnx_session.hpp"

#include <algorithm>

namespace qdnx {

void wipe(void* ptr, std::size_t size) {
    auto* bytes = static_cast<volatile unsigned char*>(ptr);
    for (std::size_t i = 0; i < size; ++i) bytes[i] = 0;
}

std::string_view Password::view() const {
    return {text.data(), static_cast<std::size_t>(std::find(text.begin(), text.end(), '\0') - text.begin())};
}

bool validPassword(std::string_view text) {
    return text.size() >= 10 && text.size() <= 64 && text.find_first_not_of(' ') != std::string_view::npos &&
        std::all_of(text.begin(), text.end(), [](unsigned char c) { return c >= 0x20 && c <= 0x7e; });
}

bool sessionCookie(std::string_view line, std::string& canonical) {
    forget(canonical);
    if (line.empty() || line.size() > 4096 || !std::all_of(line.begin(), line.end(), [](unsigned char c) {
        return c == '\t' || (c >= 0x20 && c <= 0x7e);
    })) return false;
    std::array<std::string_view, 7> parts;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const auto tab = line.find('\t');
        if ((tab == std::string_view::npos) != (i == parts.size() - 1)) return false;
        parts[i] = line.substr(0, tab);
        if (tab != std::string_view::npos) line.remove_prefix(tab + 1);
    }
    auto host = parts[0];
    constexpr std::string_view httpOnly = "#HttpOnly_";
    const bool hidden = host.substr(0, httpOnly.size()) == httpOnly;
    if (hidden) host.remove_prefix(httpOnly.size());
    const bool leadingDot = !host.empty() && host.front() == '.';
    if (leadingDot) host.remove_prefix(1);
    auto url = "https://" + std::string(host);
    const auto hostIsValid = hostOf(url) == host && mediaCookies(url);
    const auto boolean = [](std::string_view s) { return s == "TRUE" || s == "FALSE"; };
    if (!hostIsValid || !boolean(parts[1]) || !boolean(parts[3]) ||
        parts[2].empty() || parts[2].front() != '/' || !number(parts[4]) || parts[5].empty() ||
        parts[5].find_first_of("()<>@,;:\\\"/[]?={} \t") != std::string_view::npos ||
        parts[6].find_first_of("\t;") != std::string_view::npos)
        return false;
    canonical.assign(parts[0]);
    for (std::size_t i = 1; i < parts.size(); ++i) {
        canonical += '\t';
        if (i == 3) canonical += "TRUE";
        else canonical.append(parts[i]);
    }
    return true;
}

VaultKey& VaultKey::operator=(VaultKey&& other) noexcept {
    if (this != &other) {
        clear();
        bytes = other.bytes;
        salt = other.salt;
        valid = other.valid;
        other.clear();
    }
    return *this;
}

void VaultKey::clear() {
    wipe(bytes.data(), bytes.size());
    salt.fill(0);
    valid = false;
}

}
