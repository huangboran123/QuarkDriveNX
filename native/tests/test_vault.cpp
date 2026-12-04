#include <algorithm>
#include <cstdlib>
#include <iostream>

#include "qdnx_session.hpp"

#define REQUIRE(test) do { if (!(test)) { std::cerr << __LINE__ << ": " #test "\n"; std::exit(1); } } while (0)

using namespace qdnx;

int main() {
    constexpr auto password = "fixture-passphrase";
    constexpr std::string_view cookies = ".quark.cn\tTRUE\t/\tTRUE\t0\tfixture\tsynthetic-value\n";
    std::array<std::uint8_t, SaltSize> salt{};
    std::array<std::uint8_t, NonceSize> nonce{};
    salt[0] = 9;
    nonce[0] = 32;
    auto k = deriveVaultKey(password, salt);
    REQUIRE(k && k.value.valid);
    auto sealed = sealVault(k.value, nonce, cookies);
    REQUIRE(sealed && sealed.value.size() < VaultLimit);
    REQUIRE(std::search(sealed.value.begin(), sealed.value.end(), cookies.begin(), cookies.end()) == sealed.value.end());
    auto restored = unlockVault(password, sealed.value);
    REQUIRE(restored && restored.value.session == cookies && restored.value.key.valid);
    REQUIRE(unlockVault("fixture-wrong-password", sealed.value).error.kind == Error::VaultPassword);
    auto corrupt = sealed.value;
    corrupt.back() ^= 1;
    REQUIRE(unlockVault(password, corrupt).error.kind == Error::VaultPassword);
    corrupt = sealed.value;
    corrupt[9] ^= 1;
    REQUIRE(unlockVault(password, corrupt).error.kind == Error::VaultPassword);
    corrupt = sealed.value;
    corrupt.pop_back();
    REQUIRE(unlockVault(password, corrupt).error.kind == Error::Vault);
    REQUIRE(!deriveVaultKey("short", salt));
    nonce[0] ^= 1;
    auto second = sealVault(k.value, nonce, cookies);
    REQUIRE(second && second.value != sealed.value);
    auto moved = std::move(k.value);
    REQUIRE(moved.valid && !k.value.valid &&
            std::all_of(k.value.bytes.begin(), k.value.bytes.end(), [](auto byte) { return byte == 0; }));
    // Deterministic fake key; hardware randomness is supplied by the Switch code.
    const auto raw = [] {
        VaultKey key;
        key.bytes.fill(0x71);
        key.valid = true;
        return key;
    };
    auto local = raw();
    auto saved = sealVault(local, nonce, cookies);
    REQUIRE(saved && std::search(saved.value.begin(), saved.value.end(), cookies.begin(), cookies.end()) == saved.value.end());
    auto resumed = openVaultWithKey(raw(), saved.value);
    REQUIRE(resumed && resumed.value.session == cookies && resumed.value.key.valid);
    auto otherKey = raw();
    otherKey.bytes.back() ^= 1;
    REQUIRE(openVaultWithKey(std::move(otherKey), saved.value).error.kind == Error::VaultPassword);
    auto tampered = saved.value;
    tampered.back() ^= 4;
    REQUIRE(openVaultWithKey(raw(), tampered).error.kind == Error::VaultPassword);
    REQUIRE(!openVaultWithKey(raw(), sealed.value));
    std::cout << "Password and local-key vault round trips, wrong key, tamper, nonce and wipe checked\n";
}
