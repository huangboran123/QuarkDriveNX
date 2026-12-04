#include "qdnx_session.hpp"

#include <algorithm>
#include <cstring>

#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/pkcs5.h>

namespace qdnx {
namespace {

// Header (authenticated): magic/KDF version, 16-byte salt, 12-byte GCM nonce, LE length.
constexpr char Magic[] = "QDNXVLT1";
constexpr std::size_t SaltAt = 8, NonceAt = SaltAt + SaltSize;
constexpr std::size_t LengthAt = NonceAt + NonceSize, Header = LengthAt + 4, TagSize = 16;
constexpr unsigned Rounds = 350'000;

struct Gcm {
    mbedtls_gcm_context ctx{};
    Gcm() { mbedtls_gcm_init(&ctx); }
    ~Gcm() { mbedtls_gcm_free(&ctx); }
    bool init(const VaultKey& key) {
        return mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key.bytes.data(), 256) == 0;
    }
};

}

ResultOf<VaultKey> deriveVaultKey(std::string_view password, const std::array<std::uint8_t, SaltSize>& salt) {
    if (!validPassword(password)) return {{}, {Error::VaultPassword}};
    VaultKey key;
    key.salt = salt;
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    const auto* hash = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    int rc = hash ? mbedtls_md_setup(&ctx, hash, 1) : -1;
    if (!rc) rc = mbedtls_pkcs5_pbkdf2_hmac(&ctx, reinterpret_cast<const unsigned char*>(password.data()),
                    password.size(), salt.data(), salt.size(), Rounds, key.bytes.size(), key.bytes.data());
    mbedtls_md_free(&ctx);
    if (rc) return {{}, {Error::Vault}};
    key.valid = true;
    return {std::move(key), {}};
}

ResultOf<std::vector<std::uint8_t>> sealVault(const VaultKey& key,
    const std::array<std::uint8_t, NonceSize>& nonce, std::string_view session) {
    if (!key.valid || session.empty() || session.size() > SessionLimit) return {{}, {Error::VaultSession}};
    std::vector<std::uint8_t> blob(Header + session.size() + TagSize);
    std::memcpy(blob.data(), Magic, SaltAt);
    std::copy(key.salt.begin(), key.salt.end(), blob.begin() + SaltAt);
    std::copy(nonce.begin(), nonce.end(), blob.begin() + NonceAt);
    for (unsigned i = 0; i < 4; ++i) blob[LengthAt + i] = static_cast<std::uint8_t>(session.size() >> (8 * i));
    Gcm gcm;
    if (!gcm.init(key) || mbedtls_gcm_crypt_and_tag(&gcm.ctx, MBEDTLS_GCM_ENCRYPT, session.size(),
        nonce.data(), nonce.size(), blob.data(), Header, reinterpret_cast<const unsigned char*>(session.data()),
        blob.data() + Header, TagSize, blob.data() + Header + session.size()) != 0)
        return {{}, {Error::Vault}};
    return {std::move(blob), {}};
}

ResultOf<OpenVault> unlockVault(std::string_view password, const std::vector<std::uint8_t>& blob) {
    if (blob.size() < Header + TagSize + 1 || blob.size() > VaultLimit ||
        std::memcmp(blob.data(), Magic, SaltAt) != 0) return {{}, {Error::Vault}};
    std::uint32_t size = 0;
    for (unsigned i = 0; i < 4; ++i) size |= static_cast<std::uint32_t>(blob[LengthAt + i]) << (8 * i);
    if (size == 0 || size > SessionLimit || blob.size() != Header + size + TagSize) return {{}, {Error::Vault}};
    std::array<std::uint8_t, SaltSize> salt;
    std::copy_n(blob.begin() + SaltAt, SaltSize, salt.begin());
    auto key = deriveVaultKey(password, salt);
    if (!key) return {{}, key.error};
    return openVaultWithKey(std::move(key.value), blob);
}

ResultOf<OpenVault> openVaultWithKey(VaultKey key, const std::vector<std::uint8_t>& blob) {
    if (!key.valid || blob.size() < Header + TagSize + 1 || blob.size() > VaultLimit ||
        std::memcmp(blob.data(), Magic, SaltAt) != 0 ||
        !std::equal(key.salt.begin(), key.salt.end(), blob.begin() + SaltAt)) return {{}, {Error::VaultPassword}};
    std::uint32_t size = 0;
    for (unsigned i = 0; i < 4; ++i) size |= static_cast<std::uint32_t>(blob[LengthAt + i]) << (8 * i);
    if (size == 0 || size > SessionLimit || blob.size() != Header + size + TagSize)
        return {{}, {Error::VaultPassword}};
    OpenVault output;
    output.session.resize(size);
    Gcm gcm;
    if (!gcm.init(key)) return {{}, {Error::Vault}};
    if (mbedtls_gcm_auth_decrypt(&gcm.ctx, size, blob.data() + NonceAt, NonceSize, blob.data(), Header,
        blob.data() + Header + size, TagSize, blob.data() + Header,
        reinterpret_cast<unsigned char*>(output.session.data())) != 0)
        return {{}, {Error::VaultPassword}};
    output.key = std::move(key);
    return {std::move(output), {}};
}

}
