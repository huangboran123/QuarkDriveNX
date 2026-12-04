#include "qdnx_switch.hpp"

#include <cerrno>
#include <cstdio>
#include <sys/stat.h>

#include "util.hpp"

namespace qdnx {
namespace {

#if defined(QDNX_BOREALIS)
constexpr char Directory[] = "sdmc:/switch/QuarkDriveNX-Borealis";
constexpr char Live[] = "sdmc:/switch/QuarkDriveNX-Borealis/resume.qdv";
constexpr char Backup[] = "sdmc:/switch/QuarkDriveNX-Borealis/resume.qdv.bak";
constexpr char Temp[] = "sdmc:/switch/QuarkDriveNX-Borealis/resume.qdv.new";
constexpr char KeyPath[] = "sdmc:/switch/QuarkDriveNX-Borealis/resume.key";
constexpr char KeyTemp[] = "sdmc:/switch/QuarkDriveNX-Borealis/resume.key.new";
#else
constexpr const char* Directory = cloud::Directory;
constexpr char Live[] = "sdmc:/switch/QuarkDriveNX/session.qdv";
constexpr char Backup[] = "sdmc:/switch/QuarkDriveNX/session.qdv.bak";
constexpr char Temp[] = "sdmc:/switch/QuarkDriveNX/session.qdv.new";
#endif

bool exists(const char* path) {
    struct stat info{};
    return stat(path, &info) == 0 && S_ISREG(info.st_mode);
}

bool mkdirSafe(const char* path) {
    if (mkdir(path, 0700) == 0) return true;
    struct stat info{};
    return errno == EEXIST && stat(path, &info) == 0 && S_ISDIR(info.st_mode);
}

bool removeOwn(const char* path) {
    return std::remove(path) == 0 || errno == ENOENT;
}

bool moveOwn(FsFileSystem* fs, const char* from, const char* to) {
    return R_SUCCEEDED(fsFsRenameFile(fs, from + 5, to + 5)); // Strip just "sdmc:".
}

bool writeTemporary(FsFileSystem* fs, const char* path, const void* data, std::size_t size) {
    if (!fs || R_FAILED(fsFsCreateFile(fs, path + 5, size, 0))) return false;
    FsFile temp{};
    if (R_FAILED(fsFsOpenFile(fs, path + 5, FsOpenMode_Write, &temp))) return false;
    const bool saved = R_SUCCEEDED(fsFileWrite(&temp, 0, data, size, FsWriteOption_Flush));
    fsFileClose(&temp);
    return saved;
}

}

bool secureBytes(void* out, std::size_t size) {
    if (R_FAILED(csrngInitialize())) return false;
    const auto result = csrngGetRandomBytes(out, size);
    csrngExit();
    return R_SUCCEEDED(result);
}

ResultOf<Password> askPassword(const char* title) {
    SwkbdConfig keyboard{};
    if (R_FAILED(swkbdCreate(&keyboard, 0))) return {{}, {Error::Startup}};
    swkbdConfigMakePresetPassword(&keyboard);
    swkbdConfigSetHeaderText(&keyboard, title);
    swkbdConfigSetGuideText(&keyboard, "10–64 位英数字或符号，不要使用夸克密码");
    swkbdConfigSetStringLenMin(&keyboard, 10);
    swkbdConfigSetStringLenMax(&keyboard, 64);
    Password password;
    const auto result = swkbdShow(&keyboard, password.text.data(), password.text.size());
    swkbdClose(&keyboard);
    if (R_FAILED(result)) return {{}, {Error::Cancelled}};
    if (!validPassword(password.view())) return {{}, {Error::VaultPassword}};
    return {std::move(password), {}};
}

bool hasVault() {
#if defined(QDNX_BOREALIS)
    if (!exists(KeyPath)) return false;
#endif
    return exists(Live) || exists(Backup);
}

#if defined(QDNX_BOREALIS)
ResultOf<VaultKey> automaticKey(bool create) {
    VaultKey key;
    if (auto* file = std::fopen(KeyPath, "rb")) {
        const auto count = std::fread(key.bytes.data(), 1, key.bytes.size(), file);
        const auto extra = std::fgetc(file);
        const bool failed = std::ferror(file);
        std::fclose(file);
        if (failed) return {{}, {Error::Vault}};
        if (count != key.bytes.size() || extra != EOF) return {{}, {Error::Expired}};
    } else {
        if (errno != ENOENT) return {{}, {Error::Vault}};
        if (!create) return {{}, {Error::Expired}};
        if (!secureBytes(key.bytes.data(), key.bytes.size()) || !mkdirSafe("sdmc:/switch") ||
            !mkdirSafe(Directory) || !removeOwn(KeyTemp)) return {{}, {Error::Vault}};
        auto* fs = fsdevGetDeviceFileSystem("sdmc");
        if (!writeTemporary(fs, KeyTemp, key.bytes.data(), key.bytes.size()) || !moveOwn(fs, KeyTemp, KeyPath)) {
            removeOwn(KeyTemp);
            return {{}, {Error::Vault}};
        }
    }
    // Zero salt denotes the independent local-key format, not a password-derived key.
    key.valid = true;
    return {std::move(key), {}};
}
#endif

ResultOf<std::vector<std::uint8_t>> readVaultFile() {
    auto* file = std::fopen(Live, "rb");
    if (!file && errno == ENOENT) file = std::fopen(Backup, "rb");
    if (!file) return {{}, {Error::Vault}};
    std::vector<std::uint8_t> bytes(VaultLimit + 1);
    const auto length = std::fread(bytes.data(), 1, bytes.size(), file);
    const bool failed = std::ferror(file) != 0;
    std::fclose(file);
    if (failed) return {{}, {Error::Vault}};
    if (length == 0 || length > VaultLimit) {
#if defined(QDNX_BOREALIS)
        return {{}, {Error::Expired}};
#else
        return {{}, {Error::Vault}};
#endif
    }
    bytes.resize(length);
    return {std::move(bytes), {}};
}

VaultWrite writeVaultFile(const std::vector<std::uint8_t>& value) {
    if (value.empty() || value.size() > VaultLimit || !mkdirSafe("sdmc:/switch") ||
        !mkdirSafe(Directory) || !removeOwn(Temp)) return VaultWrite::Failed;
    auto* fs = fsdevGetDeviceFileSystem("sdmc");
    if (!writeTemporary(fs, Temp, value.data(), value.size())) { removeOwn(Temp); return VaultWrite::Failed; }
    const bool hadLive = exists(Live);
    if (hadLive && (!removeOwn(Backup) || !moveOwn(fs, Live, Backup))) {
        removeOwn(Temp);
        return VaultWrite::Failed;
    }
    if (!moveOwn(fs, Temp, Live)) {
        if (hadLive) moveOwn(fs, Backup, Live);
        removeOwn(Temp);
        return VaultWrite::Failed;
    }
    return removeOwn(Backup) ? VaultWrite::Saved : VaultWrite::SavedWithBackup;
}

bool deleteVaultFiles() {
#if defined(QDNX_BOREALIS)
    // Removing the key invalidates any leftover ciphertext even if one SD operation fails.
    const bool key = removeOwn(KeyPath);
    const bool keyTemp = removeOwn(KeyTemp);
#endif
    const bool live = removeOwn(Live);
    const bool backup = removeOwn(Backup);
    const bool temp = removeOwn(Temp);
#if defined(QDNX_BOREALIS)
    return key && keyTemp && live && backup && temp;
#else
    return live && backup && temp;
#endif
}

}
