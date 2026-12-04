#pragma once

#include <array>
#include <utility>

#include "qdnx_wire.hpp"

namespace qdnx {

inline constexpr std::size_t SessionLimit = 32 * 1024;
inline constexpr std::size_t SaltSize = 16, NonceSize = 12;
inline constexpr std::size_t VaultLimit = SessionLimit + 8 + SaltSize + NonceSize + 4 + 16;

// Only accept Quark-domain entries from libcurl's Netscape cookie-list interface.
bool sessionCookie(std::string_view line, std::string& canonical);
void wipe(void* ptr, std::size_t size);
bool validPassword(std::string_view text);

struct Password {
    std::array<char, 65> text{};
    Password() = default;
    Password(const Password&) = delete;
    Password& operator=(const Password&) = delete;
    Password(Password&& other) noexcept : text(other.text) { other.clear(); }
    Password& operator=(Password&& other) noexcept {
        if (this != &other) { clear(); text = other.text; other.clear(); }
        return *this;
    }
    ~Password() { clear(); }
    std::string_view view() const;
    void clear() { wipe(text.data(), text.size()); }
};

struct VaultKey {
    std::array<std::uint8_t, 32> bytes{};
    std::array<std::uint8_t, SaltSize> salt{};
    bool valid = false;
    VaultKey() = default;
    VaultKey(const VaultKey&) = delete;
    VaultKey& operator=(const VaultKey&) = delete;
    VaultKey(VaultKey&& other) noexcept { *this = std::move(other); }
    VaultKey& operator=(VaultKey&& other) noexcept;
    ~VaultKey() { clear(); }
    void clear();
};

struct OpenVault {
    VaultKey key;
    std::string session;
    OpenVault() = default;
    OpenVault(const OpenVault&) = delete;
    OpenVault& operator=(const OpenVault&) = delete;
    OpenVault(OpenVault&& other) noexcept : key(std::move(other.key)), session(std::move(other.session)) {}
    ~OpenVault() { forget(session); }
};

ResultOf<VaultKey> deriveVaultKey(std::string_view password, const std::array<std::uint8_t, SaltSize>& salt);
ResultOf<std::vector<std::uint8_t>> sealVault(const VaultKey& key,
    const std::array<std::uint8_t, NonceSize>& nonce, std::string_view session);
ResultOf<OpenVault> unlockVault(std::string_view password, const std::vector<std::uint8_t>& blob);
ResultOf<OpenVault> openVaultWithKey(VaultKey key, const std::vector<std::uint8_t>& blob);

}
