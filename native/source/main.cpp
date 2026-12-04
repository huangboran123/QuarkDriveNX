#include "qdnx_switch.hpp"
#include "qdnx_font_probe.hpp"
#include "qdnx_history.hpp"
#include "qdnx_view.hpp"
#include "qdnx_input.hpp"
#include "qdnx_wili_osd.hpp"
#if defined(QDNX_SPEED_DIAG)
#include "qdnx_native_io.hpp"
#endif
#ifdef QDNX_USB_LIVE
#include "qdnx_usb_live.hpp"
#endif
#if defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT)
#include "qdnx_sync_lab.hpp"
#endif
#if defined(QDNX_BOREALIS)
#include <sys/iosupport.h>

#include "qdnx_borealis.hpp"
#include "qdnx_startup.hpp"
#endif

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sys/stat.h>
#include <utility>

#define JSON_NOEXCEPTION
#include "nlohmann/json.hpp"

namespace {

using namespace qdnx;

constexpr char SettingsConfigDir[] = "sdmc:/config/quarkdrivenx";
constexpr char SettingsPath[] = "sdmc:/config/quarkdrivenx/settings.json";
constexpr char SettingsTempPath[] = "sdmc:/config/quarkdrivenx/settings.json.tmp";
constexpr char HistoryPath[] = "sdmc:/config/quarkdrivenx/history.json";

bool ensureSettingsDir() {
    auto ensure = [](const char* path) {
        if (mkdir(path, 0755) == 0) return true;
        struct stat st{};
        return errno == EEXIST && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
    };
    return ensure("sdmc:/config") && ensure(SettingsConfigDir);
}

#if defined(QDNX_WILI_SETTINGS)
const char* themeChoiceKey(ThemeChoice c) {
    switch (c) {
        case ThemeChoice::Light: return "light";
        case ThemeChoice::Dark: return "dark";
        case ThemeChoice::System: return "system";
    }
    return "system";
}
#endif

const char* sortFieldKey(SortField f) {
    switch (f) {
    case SortField::UpdatedAt: return "updated_at";
    case SortField::Name: return "file_name";
    case SortField::Size: return "size";
    case SortField::Type: return "category";
    }
    return "updated_at";
}

void loadSettings(View& view) {
    std::ifstream in(SettingsPath, std::ios::binary);
    if (!in) return;
    std::string raw(16384, '\0');
    in.read(raw.data(), static_cast<std::streamsize>(raw.size()));
    const auto n = static_cast<std::size_t>(in.gcount());
    if (!n || (n == raw.size() && in.peek() != std::ifstream::traits_type::eof())) return;
    raw.resize(n);
    const auto root = nlohmann::json::parse(raw, nullptr, false);
    if (!root.is_object()) return;

#if defined(QDNX_WILI_SETTINGS)
    if (const auto it = root.find("theme"); it != root.end()) {
        if (it->is_string()) {
            const auto& v = it->get_ref<const std::string&>();
            if (v == "light") view.themeChoice = ThemeChoice::Light;
            else if (v == "dark") view.themeChoice = ThemeChoice::Dark;
            else if (v == "system") view.themeChoice = ThemeChoice::System;
        } else if (it->is_number_integer()) {
            const auto v = it->get<int>();
            if (v >= 0 && v <= 2) view.themeChoice = static_cast<ThemeChoice>(v);
        }
    }
    if (const auto it = root.find("keep_video_controls"); it != root.end() && it->is_boolean())
        view.keepVideoControls = it->get<bool>();
#endif
    if (const auto it = root.find("ui_sound"); it != root.end() && it->is_boolean())
        view.uiSound = it->get<bool>();
    if (const auto it = root.find("low_quality_decode"); it != root.end() && it->is_boolean())
        view.tuning.lowQualityDecode = it->get<bool>();
    if (const auto it = root.find("try_hardware"); it != root.end() && it->is_boolean())
        view.tryHardware = it->get<bool>();
    if (const auto it = root.find("cache_choice"); it != root.end() && it->is_number_integer()) {
        const int maxChoice = std::max(1, cacheChoices(view.nextMode)) - 1;
        view.tuning.cacheChoice = std::clamp(it->get<int>(), 0, maxChoice);
    }
#if defined(QDNX_WILI_OSD)
    if (const auto it = root.find("volume"); it != root.end() && it->is_number_integer())
        view.wili.volume = std::clamp(it->get<int>(), 0, 100);
#endif
    if (const auto it = root.find("aspect"); it != root.end() && it->is_number_integer()) {
        const int v = it->get<int>();
        if (v >= static_cast<int>(VideoAspect::Fit) && v <= static_cast<int>(VideoAspect::Ratio16x9))
            view.aspect = static_cast<VideoAspect>(v);
    }
    if (const auto it = root.find("mirror"); it != root.end() && it->is_boolean())
        view.mirror = it->get<bool>();
    if (const auto it = root.find("sort_field"); it != root.end() && it->is_string()) {
        const auto& v = it->get_ref<const std::string&>();
        if (v == "updated_at") view.fileSort.field = SortField::UpdatedAt;
        else if (v == "file_name") view.fileSort.field = SortField::Name;
        else if (v == "size" || v == "file_size") view.fileSort.field = SortField::Size;
        else if (v == "category" || v == "format_type") view.fileSort.field = SortField::Type;
    }
    if (const auto it = root.find("sort_order"); it != root.end() && it->is_string()) {
        const auto& v = it->get_ref<const std::string&>();
        if (v == "asc") view.fileSort.order = SortOrder::Asc;
        else if (v == "desc") view.fileSort.order = SortOrder::Desc;
    }
}

void saveSettings(const View& view) {
    if (!ensureSettingsDir()) return;
    nlohmann::json root = nlohmann::json::object();
    root["version"] = 1;
#if defined(QDNX_WILI_SETTINGS)
    root["theme"] = themeChoiceKey(view.themeChoice);
    root["keep_video_controls"] = view.keepVideoControls;
#endif
    root["ui_sound"] = view.uiSound;
    root["low_quality_decode"] = view.tuning.lowQualityDecode;
    root["try_hardware"] = view.tryHardware;
    root["cache_choice"] = view.tuning.cacheChoice;
#if defined(QDNX_WILI_OSD)
    root["volume"] = std::clamp(view.wili.volume, 0, 100);
#endif
    root["aspect"] = static_cast<int>(view.aspect);
    root["mirror"] = view.mirror;
    root["sort_field"] = sortFieldKey(view.fileSort.field);
    root["sort_order"] = view.fileSort.order == SortOrder::Asc ? "asc" : "desc";

    const std::string text = root.dump(2) + "\n";
    FILE* f = std::fopen(SettingsTempPath, "wb");
    if (!f) return;
    const bool wrote = std::fwrite(text.data(), 1, text.size(), f) == text.size() && std::fflush(f) == 0;
    const bool closed = std::fclose(f) == 0;
    if (!wrote || !closed) {
        std::remove(SettingsTempPath);
        return;
    }
    std::remove(SettingsPath);
    if (std::rename(SettingsTempPath, SettingsPath) != 0) std::remove(SettingsTempPath);
}

std::uint64_t millis() { return armTicksToNs(armGetSystemTick()) / 1'000'000; }

class ScopedLock {
public:
    explicit ScopedLock(Mutex& mutex) : mutex_(mutex) { mutexLock(&mutex_); }
    ~ScopedLock() { mutexUnlock(&mutex_); }
    ScopedLock(const ScopedLock&) = delete;
    ScopedLock& operator=(const ScopedLock&) = delete;
private:
    Mutex& mutex_;
};

enum class Task { None, SignIn, Restore, Remember, Profile, List, Recent, ClearRecentVideos, RemoveRecentItem, Save, Preview, Video
#if defined(QDNX_SPEED_DIAG)
    , SpeedTest
#endif
};
#if defined(QDNX_SPEED_DIAG)
constexpr char FileDiagnosticHint[] = "";
#elif defined(QDNX_WILI_SETTINGS)
constexpr char FileDiagnosticHint[] = " · 按 − 再按 Y 查看诊断";
#else
constexpr char FileDiagnosticHint[] = " · 按 − 查看诊断";
#endif

struct Job {
    Task type = Task::None;
    std::string folder;
    unsigned page = 1;
    Entry entry;
    Password password{};
    PlaybackRequest playback{};
    TextPage textPage{};
    PdfRequest pdf{};
    OfficeRequest office{};
#if defined(QDNX_HLS)
    HlsQuality cloudQuality{};
    bool allowQualityLookup = false;
    double switchPosition = 0., originalDuration = 0.;
#endif
    FileSort sort{};
    std::string recordId{};
    std::uint64_t epochMs = 0;
    bool loadParentDir = false;
    std::string parentDirName{};
};

// Best-effort non-blocking cloud event / play_progress reporter.
// Uses its own CurlHttp handle initialized from an in-memory cookie snapshot so
// it never blocks the UI thread or competes with libmpv's primary transport.
class BehaviorSyncWorker {
public:
    BehaviorSyncWorker() { mutexInit(&lock_); }
    ~BehaviorSyncWorker() { stop(); }

    void enqueue(const std::string& session, BehaviorReport report) {
        if (session.empty() || !cloud::validId(report.fid)) return;
        poll();
        {
            ScopedLock guard(lock_);
            forget(pendingSession_);
            pendingSession_ = session;
            pending_ = std::move(report);
        }
        maybeStart();
    }

    void poll() {
        if (running_ && finished_.load()) {
            join();
            maybeStart();
        }
    }

    void stop() {
        cancel_.store(true);
        {
            ScopedLock guard(lock_);
            forget(pendingSession_);
            pending_.reset();
        }
        if (running_) join();
    }

private:
    Mutex lock_{};
    Thread thread_{};
    bool running_ = false;
    std::atomic_bool cancel_{false}, finished_{false};
    std::string activeSession_, pendingSession_;
    BehaviorReport activeReport_{};
    std::optional<BehaviorReport> pending_;

    void join() {
        threadWaitForExit(&thread_);
        threadClose(&thread_);
        forget(activeSession_);
        running_ = false;
    }

    void maybeStart() {
        if (running_) return;
        {
            ScopedLock guard(lock_);
            if (!pending_ || pendingSession_.empty()) return;
            activeSession_ = std::move(pendingSession_);
            pendingSession_.clear();
            activeReport_ = std::move(*pending_);
            pending_.reset();
        }
        cancel_.store(false);
        finished_.store(false);
        if (R_FAILED(threadCreate(&thread_, run, this, nullptr, 0x50000, 0x33, -2))) {
            forget(activeSession_);
            return;
        }
        if (R_FAILED(threadStart(&thread_))) {
            threadClose(&thread_);
            forget(activeSession_);
            return;
        }
        running_ = true;
    }

    static void run(void* data) {
        auto& self = *static_cast<BehaviorSyncWorker*>(data);
        {
            CurlHttp http;
            if (!self.cancel_.load() && http.init() && http.restore(self.activeSession_)) {
                Client client(http, nonce);
                (void)client.reportBehavior(self.activeReport_, self.cancel_);
            }
        }
        forget(self.activeSession_);
        self.finished_.store(true);
    }
};

// Asynchronous 16:9 cover loader for the Recent Playback carousel.
// Clones session cookies in memory so first-party img-p-*.drive.quark.cn
// thumbnails authenticate while third-party hosts remain cookie-free.
class CoverLoader {
public:
    struct RequestItem {
        std::string fid;
        std::string url;
    };
    struct Completion {
        std::uint64_t generation = 0;
        std::vector<RecentCoverImage> covers;
        bool hadExpired = false;
    };

    ~CoverLoader() { cancel(); if (running_) join(); forget(session_); }
    bool running() const { return running_; }

    bool start(std::uint64_t generation, std::string session, std::vector<RequestItem> items) {
        if (running_ || items.empty()) {
            forget(session);
            return false;
        }
        generation_ = generation;
        forget(session_);
        session_ = std::move(session);
        items_ = std::move(items);
        result_ = {generation, {}, false};
        cancel_.store(false);
        finished_.store(false);
        if (R_FAILED(threadCreate(&thread_, run, this, nullptr, 0x80000, 0x32, -2))) {
            forget(session_);
            items_.clear();
            return false;
        }
        if (R_FAILED(threadStart(&thread_))) {
            threadClose(&thread_);
            forget(session_);
            items_.clear();
            return false;
        }
        running_ = true;
        return true;
    }

    void cancel() { cancel_.store(true); }

    std::optional<Completion> take() {
        if (!running_ || !finished_.load()) return std::nullopt;
        join();
        return std::move(result_);
    }

private:
    Thread thread_{};
    bool running_ = false;
    std::atomic_bool cancel_{false}, finished_{false};
    std::uint64_t generation_ = 0;
    std::string session_;
    std::vector<RequestItem> items_;
    Completion result_{};

    void join() {
        threadWaitForExit(&thread_);
        threadClose(&thread_);
        forget(session_);
        running_ = false;
    }

    static void run(void* data) {
        auto& self = *static_cast<CoverLoader*>(data);
        CurlHttp http;
        if (!self.cancel_.load() && http.init()) {
            if (!self.session_.empty()) (void)http.restore(self.session_);
            Client client(http, nonce);
            for (const auto& item : self.items_) {
                if (self.cancel_.load()) break;
                if (item.url.empty()) continue;
                auto raw = client.fetchAvatar(item.url, self.cancel_, 4 * 1024 * 1024);
                if (self.cancel_.load()) break;
                if (!raw) {
                    if (raw.error.http == 401 || raw.error.http == 403 || raw.error.http == 404 ||
                        raw.error.kind == Error::Restricted) {
                        self.result_.hadExpired = true;
                    }
                    continue;
                }
                auto img = decodeCover(raw.value, item.fid, 320, 180);
                if (img.width > 0 && img.height > 0 && !img.rgba.empty()) {
                    self.result_.covers.push_back(std::move(img));
                }
            }
        }
        forget(self.session_);
        self.items_.clear();
        self.finished_.store(true);
    }
};

#if defined(QDNX_HLS)
struct QualityLookupInput {
    std::string fid, session;
    std::uint64_t generation = 0;
    ~QualityLookupInput() { forget(session); }
};

// A best-effort lookup runs with its own easy handles, not concurrently on
// the player's Client. The existing login is cloned in memory, never to SD.
class QualityLookup {
public:
    struct Completion {
        HlsCatalog catalog;
        std::uint64_t generation = 0;
        HlsLookupIssue issue;
    };

    ~QualityLookup() {
        cancel();
        if (running_) join();
    }

    bool running() const { return running_; }

    bool start(std::shared_ptr<const QualityLookupInput> input) {
        if (!input || running_) return false;
        input_ = std::move(input);
        cancel_.store(false);
        finished_.store(false);
        if (R_FAILED(threadCreate(&thread_, run, this, nullptr, 0x60000, 0x31, -2))) {
            input_.reset();
            return false;
        }
        if (R_FAILED(threadStart(&thread_))) {
            threadClose(&thread_);
            input_.reset();
            return false;
        }
        running_ = true;
        return true;
    }

    void cancel() { cancel_.store(true); }

    std::optional<Completion> take() {
        if (!running_ || !finished_.load()) return std::nullopt;
        join();
        return result_;
    }

private:
    Thread thread_{};
    bool running_ = false;
    std::atomic_bool cancel_{false}, finished_{false};
    std::shared_ptr<const QualityLookupInput> input_;
    Completion result_;

    void join() {
        threadWaitForExit(&thread_);
        threadClose(&thread_);
        running_ = false;
    }

    static void run(void* data) {
        auto& self = *static_cast<QualityLookup*>(data);
        auto input = std::move(self.input_);
        self.result_ = {{}, input->generation, {}};
        {
            CurlHttp http;
            const bool restored = !self.cancel_.load() && http.init() && http.restore(input->session);
            if (restored && !self.cancel_.load()) {
                Client client(http, nonce);
                const auto catalog = client.discoverHls(input->fid, self.cancel_, &self.result_.issue);
                if (catalog && !self.cancel_.load()) self.result_.catalog = catalog.value;
            } else if (!self.cancel_.load())
                self.result_.issue = {HlsLookupStep::Worker, {Error::HttpStartup}};
        }
        self.finished_.store(true);
    }
};
#endif

struct Completed {
    Problem error;
    Page page;
    std::string saved;
    PreviewData preview;
    PreparedVideo video;
    Profile profile;
    std::vector<RecentVideoItem> recentVideos;
    std::vector<RecentOpenItem> recentOpened;
    std::vector<FileRefreshInfo> recentRefreshed;
    std::vector<std::string> recentQueriedFids;
    bool recentVideosOk = false, recentOpenedOk = false;
    bool hasParentPage = false;
    std::string parentDirFid, parentDirName;
    std::string recordId;
    std::uint64_t recentEpochMs = 0;
    std::string bgSession;
    bool vaultBackupLeft = false;
    Problem automaticSaveError;
    const char* action = "";
#if defined(QDNX_SPEED_DIAG)
    netdiag::Sample speedSample;
#endif
#if defined(QDNX_SAVE_TIMING)
    netdiag::SaveTiming saveTiming;
#endif
#if defined(QDNX_RANGE_DIAG)
    rangediag::Report rangeComparison;
#endif
#if defined(QDNX_HLS)
    std::unique_ptr<QualityLookupInput> cloudAccess;
#endif
    ~Completed() { forget(bgSession); }
    Completed() = default;
    Completed(Completed&&) = default;
    Completed& operator=(Completed&&) = default;
};

struct LoginView {
    Screen screen = Screen::Preparing;
    QrImage qr;
    std::uint64_t deadline = 0;
};

class Worker {
public:
    explicit Worker(Client& client) : client_(client) { mutexInit(&lock_); }
    ~Worker() {
        if (running_) {
            cancel_.store(true);
            threadWaitForExit(&thread_);
            threadClose(&thread_);
        }
#if defined(QDNX_BOREALIS)
        if (authenticated_) keepAutomatic();
#else
        if (key_.valid) checkpoint(key_);
#endif
    }

    Problem start(Job job) {
        if (running_) return {Error::Startup};
        job_ = std::move(job);
        {
            ScopedLock guard(lock_);
            login_ = {};
        }
        result_ = {};
        finished_.store(false);
        cancel_.store(false);
        progress_.total.store(0);
        progress_.done.store(0);
#if defined(QDNX_SPEED_DIAG)
        sampleStarted_.store(0);
#endif
        if (job_.type == Task::Preview) previewLoad_.reset();
        const auto format = job_.type == Task::Preview ? previewKind(job_.entry) : PreviewKind::None;
        const std::size_t stack = format == PreviewKind::Pdf || isOffice(format) ?
            0x100000 : 0x60000;
        const auto created = threadCreate(&thread_, run, this, nullptr, stack, 0x2c, -2);
        if (R_FAILED(created)) {
            job_.password.clear();
            return {Error::ThreadCreate, 0, created};
        }
        const auto started = threadStart(&thread_);
        if (R_FAILED(started)) {
            threadClose(&thread_);
            job_.password.clear();
            return {Error::ThreadStart, 0, started};
        }
        running_ = true;
        return {};
    }

    void cancel() { cancel_.store(true); }
    bool cancelled() const { return cancel_.load(); }
    LoginView login() {
        ScopedLock guard(lock_);
        return login_;
    }
    const Progress& progress() const { return progress_; }
#if defined(QDNX_SPEED_DIAG)
    Tick sampleStarted() const { return sampleStarted_.load(); }
#endif
    PreviewLoadView previewLoad() const { return previewLoad_.snapshot(); }
    bool logout(bool discard) {
        if (running_) return false;
        key_.clear();
        authenticated_ = false;
        client_.clear();
        return !discard || deleteVaultFiles();
    }

    std::optional<Completed> take() {
        if (!running_ || !finished_.load()) return std::nullopt;
        threadWaitForExit(&thread_);
        threadClose(&thread_);
        running_ = false;
        return std::move(result_);
    }

private:
    Client& client_;
    Thread thread_{};
    Mutex lock_{};
    LoginView login_{};
    Job job_{};
    Completed result_{};
    Progress progress_;
#if defined(QDNX_SPEED_DIAG)
    std::atomic<Tick> sampleStarted_{0};
#endif
    PreviewLoad previewLoad_;
    VaultKey key_;
    std::atomic_bool finished_{false}, cancel_{false};
    bool running_ = false;
    bool authenticated_ = false;

    void loginState(Screen screen, QrImage qr = {}, std::uint64_t deadline = 0) {
        ScopedLock guard(lock_);
        login_ = {screen, std::move(qr), deadline};
    }

    Problem signIn() {
        result_.action = "获取二维码：";
        auto challenge = client_.begin(cancel_);
        if (!challenge) return challenge.error;
        QrImage image;
        const bool made = image.make(challenge.value.address);
        forget(challenge.value.address);
        if (!made) { forget(challenge.value.token); return {Error::QrImage}; }
        const auto deadline = millis() + static_cast<std::uint64_t>(QrLifetime) * 1000;
        loginState(Screen::Scan, image, deadline);
        image.data.fill(0);
        result_.action = "扫码登录：";
        unsigned misses = 0;
        while (!cancel_.load() && millis() < deadline) {
            const auto until = std::min(deadline, millis() + (misses ? 3200 : 2000));
            while (!cancel_.load() && millis() < until) svcSleepThread(70'000'000);
            if (cancel_.load() || millis() >= deadline) break;
            auto poll = client_.poll(challenge.value.token, cancel_);
            if (!poll) {
                if ((poll.error.kind == Error::Network || poll.error.kind == Error::Timeout) && ++misses < 3)
                    continue;
                forget(challenge.value.token);
                return poll.error;
            }
            misses = 0;
            if (poll.value.state == Poll::State::Waiting) continue;
            forget(challenge.value.token);
            loginState(Screen::Verify);
            result_.action = "确认登录：";
            const auto error = client_.authorize(poll.value.ticket, cancel_);
            forget(poll.value.ticket);
            if (error) return error;
            result_.action = "读取根目录：";
            auto root = client_.list("0", 1, cancel_, job_.sort);
            if (!root) return root.error;
            if (cancel_.load()) return {Error::Cancelled};
            result_.page = std::move(root.value);
            return {};
        }
        forget(challenge.value.token);
        return {cancel_.load() ? Error::Cancelled : Error::Expired};
    }

    Problem checkpoint(const VaultKey& key, const std::atomic_bool* cancel = nullptr, bool* backupLeft = nullptr) {
        std::array<std::uint8_t, NonceSize> nonce{};
        if (!secureBytes(nonce.data(), nonce.size())) return {Error::Vault};
        auto session = client_.sessionSnapshot();
        auto blob = sealVault(key, nonce, session);
        forget(session);
        if (blob.error) return blob.error;
        if (cancel && cancel->load()) return {Error::Cancelled};
        const auto written = writeVaultFile(blob.value);
        if (backupLeft) *backupLeft = written == VaultWrite::SavedWithBackup;
        return written == VaultWrite::Failed ? Problem{Error::Vault} : Problem{};
    }

    Problem restore() {
        const auto file = readVaultFile();
        if (!file) return file.error;
#if defined(QDNX_BOREALIS)
        auto local = automaticKey(false);
        if (!local) return local.error;
        auto unlocked = openVaultWithKey(std::move(local.value), file.value);
        if (!unlocked) return unlocked.error.kind == Error::VaultPassword ? Problem{Error::Expired} : unlocked.error;
#else
        auto unlocked = unlockVault(job_.password.view(), file.value);
        job_.password.clear();
        if (!unlocked) return unlocked.error;
#endif
        auto root = client_.verifySavedSession(unlocked.value.session, cancel_, job_.sort);
#if defined(QDNX_BOREALIS)
        if (root.error.kind == Error::VaultSession) return {Error::Expired};
#endif
        if (!root) return root.error;
        key_ = std::move(unlocked.value.key);
        result_.page = std::move(root.value);
        return {};
    }

#if defined(QDNX_BOREALIS)
    Problem keepAutomatic() {
        if (!key_.valid) {
            auto key = automaticKey(true);
            if (!key) return key.error;
            key_ = std::move(key.value);
        }
        return checkpoint(key_);
    }
#endif

    Problem remember() {
        std::array<std::uint8_t, SaltSize> salt{};
        if (!secureBytes(salt.data(), salt.size())) return {Error::Vault};
        auto key = deriveVaultKey(job_.password.view(), salt);
        job_.password.clear();
        if (!key) return key.error;
        if (cancel_.load()) return {Error::Cancelled};
        const auto result = checkpoint(key.value, &cancel_, &result_.vaultBackupLeft);
        if (!result) key_ = std::move(key.value);
        return result;
    }

    static void run(void* data) {
        auto& w = *static_cast<Worker*>(data);
        switch (w.job_.type) {
        case Task::SignIn:
            w.result_.error = w.signIn();
            w.loginState(Screen::Welcome);
            if (w.result_.error) w.client_.clear();
#if defined(QDNX_BOREALIS)
            else {
                w.authenticated_ = true;
                w.result_.automaticSaveError = w.keepAutomatic();
            }
#endif
            break;
        case Task::Restore:
            w.result_.action = "恢复登录：";
            w.result_.error = w.restore();
#if defined(QDNX_BOREALIS)
            if (!w.result_.error) {
                w.authenticated_ = true;
                w.result_.automaticSaveError = w.keepAutomatic();
            }
#endif
            break;
        case Task::Remember:
            w.result_.action = "保存登录：";
            w.result_.error = w.remember();
            break;
        case Task::Profile: {
            w.result_.action = "读取个人信息：";
            auto profile = w.client_.profile(w.cancel_);
            w.result_.error = profile.error;
            if (w.cancel_.load()) w.result_.error = {Error::Cancelled};
            if (!w.result_.error) {
                if (!profile.value.avatarUrl.empty() && !w.cancel_.load()) {
                    auto raw = w.client_.fetchAvatar(profile.value.avatarUrl, w.cancel_);
                    if (raw && !raw.value.empty() && !w.cancel_.load()) {
                        profile.value.avatar = decodeAvatar(raw.value, 128);
                    }
                    if (w.cancel_.load()) w.result_.error = {Error::Cancelled};
                }
                if (!w.result_.error) w.result_.profile = std::move(profile.value);
            }
            break;
        }
        case Task::List: {
            w.result_.action = "读取目录：";
            auto listing = w.client_.list(w.job_.folder, w.job_.page, w.cancel_, w.job_.sort);
            w.result_.error = listing.error;
            w.result_.page = std::move(listing.value);
            break;
        }
        case Task::Recent: {
            w.result_.action = "同步最近记录：";
            w.result_.recentEpochMs = w.job_.epochMs ? w.job_.epochMs : wallEpochMs();
            auto videos = w.client_.recentVideos(w.result_.recentEpochMs, w.cancel_, 15);
            if (w.cancel_.load()) { w.result_.error = {Error::Cancelled}; break; }
            auto opened = w.client_.recentOpened(w.cancel_, 30);
            if (w.cancel_.load()) { w.result_.error = {Error::Cancelled}; break; }
            if (videos.error.kind == Error::Expired && opened.error.kind == Error::Expired) {
                w.result_.error = videos.error;
                break;
            }
            if (videos) {
                w.result_.recentVideosOk = true;
                w.result_.recentVideos = std::move(videos.value);
            }
            if (opened) {
                w.result_.recentOpenedOk = true;
                w.result_.recentOpened = std::move(opened.value);
            }
            // Auto-refresh cover URLs and live file status via GET /1/clouddrive/file/info/list.
            std::vector<std::string> fids;
            auto addFid = [&](const std::string& fid) {
                if (fids.size() >= 20 || !cloud::validId(fid)) return;
                if (std::find(fids.begin(), fids.end(), fid) == fids.end()) fids.push_back(fid);
            };
            for (const auto& v : w.result_.recentVideos) addFid(v.entry.id);
            for (const auto& o : w.result_.recentOpened) addFid(o.entry.id);
            if (!fids.empty() && !w.cancel_.load()) {
                auto fresh = w.client_.refreshFileInfos(fids, w.cancel_);
                if (fresh && !w.cancel_.load()) {
                    w.result_.recentRefreshed = std::move(fresh.value);
                    w.result_.recentQueriedFids = std::move(fids);
                }
            }
            if (w.cancel_.load()) w.result_.error = {Error::Cancelled};
            break;
        }
        case Task::ClearRecentVideos: {
            w.result_.action = "清空最近播放：";
            w.result_.recentEpochMs = w.job_.epochMs ? w.job_.epochMs : wallEpochMs();
            w.result_.error = w.client_.clearRecentVideos(w.result_.recentEpochMs, w.cancel_);
            break;
        }
        case Task::RemoveRecentItem: {
            w.result_.action = "移除最近记录：";
            w.result_.recordId = w.job_.recordId;
            if (!w.job_.recordId.empty()) {
                w.result_.error = w.client_.removeRecentRecord(w.job_.recordId, w.cancel_);
            }
            break;
        }
        case Task::Save: {
            w.result_.action = "下载：";
            SdOutput output(w.job_.entry.name);
#if defined(QDNX_SAVE_TIMING)
            auto download = w.client_.download(w.job_.entry, output, w.progress_, w.cancel_, &w.result_.saveTiming);
#else
#if defined(QDNX_SPEED_DIAG)
            const auto began = clockUs();
#endif
            auto download = w.client_.download(w.job_.entry, output, w.progress_, w.cancel_);
#if defined(QDNX_SPEED_DIAG)
            if (!download.error) w.result_.speedSample = {w.progress_.done.load(), clockUs() - began};
#endif
#endif
            w.result_.error = download.error;
            w.result_.saved = std::move(download.value);
            break;
        }
#if defined(QDNX_SPEED_DIAG)
        case Task::SpeedTest: {
#if defined(QDNX_RANGE_DIAG)
            auto speed = w.client_.compareDownload(w.job_.entry, w.progress_, w.sampleStarted_, w.cancel_);
            w.result_.error = w.cancel_.load() ? Problem{Error::Cancelled} : speed.error;
            w.result_.rangeComparison = speed.value;
#else
            auto speed = sampleQuarkSpeed(w.client_, w.job_.entry, w.cancel_, w.progress_, w.sampleStarted_);
            w.result_.error = w.cancel_.load() ? Problem{Error::Cancelled} : speed.error;
            w.result_.speedSample = speed.value;
#endif
            break;
        }
#endif
        case Task::Preview: {
            w.result_.action = "预览：";
#if defined(QDNX_OFFICE)
            if (isOffice(previewKind(w.job_.entry))) {
                w.result_.action = "Office 预览：";
                auto result = loadOffice(w.client_, w.job_.entry, w.cancel_, std::move(w.job_.office), &w.previewLoad_);
                w.result_.error = w.cancel_.load() ? Problem{Error::Cancelled} : result.error;
                if (!w.result_.error) w.result_.preview = std::move(result.value);
                break;
            }
#endif
#if defined(QDNX_PDF)
            if (previewKind(w.job_.entry) == PreviewKind::Pdf) {
                w.result_.action = "PDF 预览：";
                auto result = loadPdf(w.client_, w.job_.entry, w.cancel_, std::move(w.job_.pdf), &w.previewLoad_);
                w.result_.error = w.cancel_.load() ? Problem{Error::Cancelled} : result.error;
                if (!w.result_.error) w.result_.preview = std::move(result.value);
                break;
            }
#endif
            auto result = loadPreview(w.client_, w.job_.entry, w.cancel_, std::move(w.job_.textPage), &w.previewLoad_);
            w.result_.error = result.error;
            if (w.cancel_.load()) w.result_.error = {Error::Cancelled};
            if (!w.result_.error) w.result_.preview = std::move(result.value);
            break;
        }
        case Task::Video: {
            w.result_.action = previewKind(w.job_.entry) == PreviewKind::Audio ? "音乐播放：" : "在线播放：";
            if (w.job_.loadParentDir && !w.cancel_.load()) {
                std::string parentFid = w.job_.folder;
                std::string parentName = w.job_.parentDirName;
                if (!cloud::validId(parentFid) || (parentFid != "0" && parentName.empty())) {
                    auto info = w.client_.refreshFileInfos({w.job_.entry.id}, w.cancel_);
                    if (w.cancel_.load()) { w.result_.error = {Error::Cancelled}; break; }
                    if (info.error.kind == Error::Expired) { w.result_.error = info.error; break; }
                    if (info && !info.value.empty()) {
                        const auto& item = info.value.front();
                        if (!cloud::validId(parentFid) && cloud::validId(item.pdirFid)) parentFid = item.pdirFid;
                        if (parentName.empty() && !item.pdirName.empty()) parentName = item.pdirName;
                    }
                }
                if (cloud::validId(parentFid) && parentFid != "0" && parentName.empty() && !w.cancel_.load()) {
                    auto dirInfo = w.client_.refreshFileInfos({parentFid}, w.cancel_);
                    if (w.cancel_.load()) { w.result_.error = {Error::Cancelled}; break; }
                    if (dirInfo.error.kind == Error::Expired) { w.result_.error = dirInfo.error; break; }
                    if (dirInfo && !dirInfo.value.empty() && !dirInfo.value.front().name.empty()) {
                        parentName = dirInfo.value.front().name;
                    }
                }
                if (cloud::validId(parentFid) && !w.cancel_.load()) {
                    std::optional<Page> firstPage, matchedPage;
                    for (unsigned pageNum = 1; pageNum <= 5 && !w.cancel_.load(); ++pageNum) {
                        auto listing = w.client_.list(parentFid, pageNum, w.cancel_, w.job_.sort);
                        if (w.cancel_.load()) { w.result_.error = {Error::Cancelled}; break; }
                        if (listing.error.kind == Error::Expired) { w.result_.error = listing.error; break; }
                        if (!listing) break;
                        auto it = std::find_if(listing.value.entries.begin(), listing.value.entries.end(),
                                               [&](const Entry& e) { return e.id == w.job_.entry.id; });
                        if (it != listing.value.entries.end()) {
                            const std::string savedThumb = w.job_.entry.thumbnail;
                            w.job_.entry = *it;
                            if (w.job_.entry.thumbnail.empty()) w.job_.entry.thumbnail = savedThumb;
                            matchedPage = std::move(listing.value);
                            break;
                        }
                        const bool hasMore = listing.value.hasNext;
                        if (pageNum == 1) firstPage = std::move(listing.value);
                        if (!hasMore) break;
                    }
                    if (w.result_.error || w.cancel_.load()) {
                        if (w.cancel_.load()) w.result_.error = {Error::Cancelled};
                        break;
                    }
                    if (matchedPage || firstPage) {
                        w.result_.hasParentPage = true;
                        w.result_.page = matchedPage ? std::move(*matchedPage) : std::move(*firstPage);
                        w.result_.parentDirFid = parentFid;
                        w.result_.parentDirName = parentFid == "0" ? "我的文件"
                                                                   : (parentName.empty() ? "视频目录" : parentName);
                    }
                }
            }
#if defined(QDNX_HLS)
            auto result = w.job_.cloudQuality.grade == HlsGrade::Original ?
                prepareVideo(w.client_, w.job_.entry, w.cancel_, std::move(w.job_.playback)) :
                prepareHlsVideo(w.client_, w.job_.entry, w.job_.cloudQuality, w.job_.switchPosition,
                                w.cancel_, std::move(w.job_.playback), w.job_.originalDuration);
            if (w.job_.allowQualityLookup && result && !w.cancel_.load() && !result.value.audioOnly) {
                // Snapshot before handing the primary connection to mpv.
                // No cloud request belongs on this first-frame path.
                auto input = std::make_unique<QualityLookupInput>();
                input->fid = w.job_.entry.id;
                input->session = w.client_.sessionSnapshot();
                if (!input->session.empty()) w.result_.cloudAccess = std::move(input);
            }
#else
            auto result = prepareVideo(w.client_, w.job_.entry, w.cancel_, std::move(w.job_.playback));
#endif
            w.result_.error = result.error;
            if (w.cancel_.load()) w.result_.error = {Error::Cancelled};
            if (!w.result_.error) w.result_.video = std::move(result.value);
            break;
        }
        case Task::None: break;
        }
        if (!w.result_.error && !w.cancel_.load() && w.job_.type != Task::None) {
            w.result_.bgSession = w.client_.sessionSnapshot();
        }
        w.job_.password.clear();
        w.finished_.store(true);
    }
};

struct Location {
    std::string id, name;
    unsigned page = 1;
    std::size_t cursor = 0;
};

class App {
public:
    explicit App(Worker& worker, Client& client, Problem startup) : worker_(worker), client_(client) {
        loadSettings(view_);
        view_.ready = !startup;
        view_.vaultPresent = hasVault();
        if (startup) view_.notice = explain(startup);
#if defined(QDNX_BOREALIS)
        view_.automaticLogin = true;
        view_.nativeBrowser = true;
        if (view_.ready && view_.vaultPresent) start({Task::Restore, {}, 1, {}});
#endif
    }
    ~App() {
        behaviorSync_.stop();
        coverLoader_.cancel();
        forget(bgSession_);
        flushHistory(true);
        flushSettings();
    }

    const View& view() const { return view_; }
#ifdef QDNX_USB_LIVE
    void usbSample(std::uint64_t now) {
        if (now < nextUsb_) return;
        nextUsb_=now+1000;
        if (player_) {
            const auto report=player_->report();
            usbtrace::publish(usbtrace::packet(++usbSeq_,usbSession_,now,&player_->status(),&report));
        } else usbtrace::publish(usbtrace::packet(++usbSeq_,usbSession_,now));
    }
#endif
    void closePlayer() {
        if (player_ && view_.screen == Screen::Video) {
            finishPlaySync(player_->status(), millis());
        }
        flushHistory(true);
        flushSettings();
        player_.reset();
    } // Before Borealis destroys its graphics device.
#if defined(QDNX_DEKO3D)
    bool drawDeko() { return player_ && view_.screen == Screen::Video && player_->drawDeko(); }
#elif defined(QDNX_WILI_OPENGL)
    bool drawGl(float scale) { return player_ && view_.screen == Screen::Video && player_->drawWiliGl(view_.fullscreen, scale); }
#endif
    void presented(Tick at, Tick compose, Tick submit) {
#if defined(QDNX_SYNC_LAB) || defined(QDNX_GL_PRESENT)
        syncbench::afterDisplaySwap();
#endif
        if (player_ && view_.screen == Screen::Video) player_->presented(at, compose, submit);
    }

    bool tick(std::uint64_t down, std::uint64_t held, std::uint64_t now, TouchAction touch) {
        bool dirty = false;
#ifdef QDNX_SYNC_LAB
        if(player_ && view_.screen==Screen::Video){
            using namespace syncbench;
            const auto& s=player_->status();auto p=phase();
            const bool testing=p==Before || p==After;
            const bool manual=(down&HidNpadButton_StickR)!=0;
            // This separate NRO is the opt-in experiment. Acknowledge only an
            // explicit Back/Exit; stick noise and transient pause/cache/seek
            // properties used to discard the entire first run.
            if(testing){
                if((down&HidNpadButton_B) || touch.command==TouchCommand::Back || touch.command==TouchCommand::Exit){
                    finish(false,UserBack);notice("已退出对照，已采到的帧仍可由 USB 读取");
                }else if(s.error || s.ended){
                    finish(false,s.error?PlayerError:ReachedEof);notice("媒体提前结束，部分数据已保留");
                }else{
                    down=0;held=0;touch={};
                    if(drained()){
                        if(p==Before){
                            begin(After);
                            if(!player_->seekTo(Preroll/s.duration))finish(false,SeekRefused);
                            else notice("USB 对照 B：修复时序");
                        }else{finish(true);notice("USB 对照完成，可继续播放");}
                        dirty=true;
                    }
                }
            }else if(manual || (!autoBenchStarted_ && p==Idle && now>=nextBenchCheck_ && s.position>=1.)){
                nextBenchCheck_=now+1000;
                down &= ~HidNpadButton_StickR;
                if(!s.ready() || !s.seekable || s.paused || s.duration<125 || std::abs(s.speed-1.)>.001 ||
                         s.sourceHeight!=720 || player_->report().formats.video!="h264"){
                    if(manual)notice("对照需要可跳转的 720p H.264 视频，1 倍速播放，时长超过 125 秒");
                }else{
                    autoBenchStarted_=true;begin(Before);
                    if(!player_->seekTo(Preroll/s.duration))finish(false,SeekRefused);
                    else notice("USB 对照 A：同一片段，原版时序");
                    dirty=true;
                }
            }
        }
#endif
#if defined(QDNX_HLS)
        if (const auto result = qualityLookup_.take(); result && result->generation == qualityGeneration_) {
            view_.cloudQualities = result->catalog;
            view_.cloudIssue = result->issue;
            view_.cloudChecking = false;
            dirty = true;
        }
#endif
        behaviorSync_.poll();
        if (auto cov = coverLoader_.take()) {
            view_.recentLoadingCovers = false;
            if (cov->generation == coverGeneration_) {
                for (auto& img : cov->covers) {
                    bool replaced = false;
                    for (auto& existing : recent_.covers) {
                        if (existing.fid == img.fid) {
                            existing = std::move(img);
                            replaced = true;
                            break;
                        }
                    }
                    if (!replaced) recent_.covers.push_back(std::move(img));
                }
                if (cov->hadExpired && !recentAutoRefreshedCovers_ && active_ == Task::None &&
                    view_.screen == Screen::Recent) {
                    recentAutoRefreshedCovers_ = true;
                    startRecentSync(true);
                }
                dirty = true;
            } else if (view_.screen == Screen::Recent && active_ == Task::None) {
                startCoverFetch();
                dirty = true;
            }
        }
        using Touch = TouchCommand;
        switch (touch.command) {
        case Touch::Confirm: case Touch::Pause: down |= HidNpadButton_A; break;
        case Touch::Back: down |= HidNpadButton_B; break;
        case Touch::Secondary: case Touch::Fullscreen: case Touch::Mode: down |= HidNpadButton_X; break;
        case Touch::Logout: case Touch::VideoOptions: case Touch::Hardware: down |= HidNpadButton_Y; break;
        case Touch::TextPrevious: down |= HidNpadButton_ZL; break;
        case Touch::TextNext: down |= HidNpadButton_ZR; break;
        case Touch::PdfPrevious: down |= HidNpadButton_L; break;
        case Touch::PdfNext: down |= HidNpadButton_R; break;
        case Touch::PdfZoomIn: down |= HidNpadButton_ZR; break;
        case Touch::PdfZoomOut: down |= HidNpadButton_ZL; break;
        case Touch::PdfFit: down |= HidNpadButton_X; break;
        case Touch::PdfPan:
            if (active_ == Task::None && view_.screen == Screen::Preview && preview_.kind == PreviewKind::Pdf)
                return panPdf(touch.delta.x, touch.delta.y);
            break;
        case Touch::Diagnostics: down |= HidNpadButton_Minus; break;
        case Touch::Previous: down |= HidNpadButton_L; break;
        case Touch::Next: down |= HidNpadButton_R; break;
        case Touch::FilesTab:
            if (active_ == Task::None && view_.modal == Modal::None &&
                (view_.screen == Screen::Files || view_.screen == Screen::Recent || view_.screen == Screen::Profile)) {
                return openBrowserTab(Screen::Files);
            }
            break;
        case Touch::RecentTab:
            if (active_ == Task::None && view_.modal == Modal::None &&
                (view_.screen == Screen::Files || view_.screen == Screen::Recent || view_.screen == Screen::Profile)) {
                return openBrowserTab(Screen::Recent);
            }
            break;
        case Touch::ProfileTab:
            if (active_ == Task::None && view_.modal == Modal::None &&
                (view_.screen == Screen::Files || view_.screen == Screen::Recent || view_.screen == Screen::Profile)) {
                return openBrowserTab(Screen::Profile);
            }
            break;
        case Touch::RefreshProfile:
        case Touch::ParentFolder:
            view_.browserFocus = BrowserFocus::Content;
            down |= touch.command == Touch::RefreshProfile ? HidNpadButton_A : HidNpadButton_B;
            break;
        case Touch::FileRow:
            if (active_ == Task::None && view_.screen == Screen::Files) {
                view_.browserFocus = BrowserFocus::Content;
                select(touch.value);
                down |= HidNpadButton_A;
            }
            break;
        case Touch::RecentVideoCard:
            if (active_ == Task::None && view_.screen == Screen::Recent &&
                touch.value >= 0 && static_cast<std::size_t>(touch.value) < recent_.videos.size()) {
                view_.browserFocus = BrowserFocus::Content;
                view_.recentArea = RecentArea::Videos;
                selectRecentVideo(touch.value);
                down |= HidNpadButton_A;
            }
            break;
        case Touch::RecentVideoScroll:
            if (active_ == Task::None && view_.screen == Screen::Recent) {
                view_.browserFocus = BrowserFocus::Content;
                view_.recentArea = RecentArea::Videos;
                return scrollRecentVideos(touch.value);
            }
            break;
        case Touch::RecentOpenRow:
            if (active_ == Task::None && view_.screen == Screen::Recent &&
                touch.value >= 0 && static_cast<std::size_t>(touch.value) < recent_.opened.size()) {
                view_.browserFocus = BrowserFocus::Content;
                view_.recentArea = RecentArea::Opened;
                selectRecentOpened(touch.value);
                down |= HidNpadButton_A;
            }
            break;
        case Touch::RecentOpenScroll:
            if (active_ == Task::None && view_.screen == Screen::Recent) {
                view_.browserFocus = BrowserFocus::Content;
                view_.recentArea = RecentArea::Opened;
                return scrollRecentOpened(touch.value);
            }
            break;
        case Touch::RecentClear:
            if (active_ == Task::None && view_.screen == Screen::Recent && view_.modal == Modal::None) {
                view_.browserFocus = BrowserFocus::Content;
                if (view_.recentArea == RecentArea::Videos && !recent_.videos.empty()) {
                    view_.modal = Modal::ClearRecentVideos;
                    return true;
                }
                if (view_.recentArea == RecentArea::Opened && view_.recentOpenCursor < recent_.opened.size()) {
                    view_.modal = Modal::RemoveRecentItem;
                    return true;
                }
            }
            break;
        case Touch::Scroll:
            if (active_ == Task::None && view_.screen == Screen::Files) {
                const bool hadRail = view_.browserFocus != BrowserFocus::Content;
                view_.browserFocus = BrowserFocus::Content;
                return scrollFiles(touch.value) || hadRail;
            }
            if (view_.screen == Screen::Preview) return scrollText(touch.value);
            break;
        case Touch::SortMenu:
            if (active_ == Task::None && view_.screen == Screen::Files && view_.modal == Modal::None) {
                view_.browserFocus = BrowserFocus::Content;
                view_.sortFocus = static_cast<int>(view_.fileSort.field);
                view_.modal = Modal::Sort;
                return true;
            }
            break;
        case Touch::SortColumn:
            if (active_ == Task::None && view_.screen == Screen::Files &&
                (view_.modal == Modal::None || view_.modal == Modal::Sort)) {
                view_.browserFocus = BrowserFocus::Content;
                applyFileSort(static_cast<SortField>(std::clamp(touch.value, 0, sort_dialog_layout::Count - 1)), true);
                return true;
            }
            break;
        case Touch::SortFlip:
            if (active_ == Task::None && view_.screen == Screen::Files && view_.modal == Modal::Sort) {
                flipFileSort(static_cast<SortField>(std::clamp(view_.sortFocus, 0, sort_dialog_layout::Count - 1)));
                return true;
            }
            break;
        default: break;
        }
        if (view_.modal == Modal::ExitConfirm) {
            if (down & (HidNpadButton_B | HidNpadButton_Plus)) {
                view_.modal = exitBack_;
                exitBack_ = Modal::None;
                return true;
            }
            if (down & HidNpadButton_A) {
                view_.exitRequested = true;
                return true;
            }
            return dirty;
        }
        if (((down & HidNpadButton_Plus)
#if defined(QDNX_WILI_OSD)
            && view_.screen != Screen::Video
#endif
            ) || touch.command == Touch::Exit) {
            openExitConfirm();
            return true;
        }
        if (active_ != Task::None) {
            if (auto result = worker_.take()) {
#if defined(QDNX_WILI_OSD)
                if (active_ == Task::Video && view_.modal == Modal::PlaybackDiag)
                    down &= ~static_cast<std::uint64_t>(HidNpadButton_B);
#endif
#if defined(QDNX_HLS)
                if (active_ == Task::Video && preparationTimedOut_) result->error = {Error::PlaybackLoading};
#endif
                if (active_ == Task::Video && (down & HidNpadButton_B) && (!result->error
#if defined(QDNX_HLS)
                    || (sourceChange_ && !preparationTimedOut_)
#endif
                    )) {
                    if (!exitPressed_) exitPressed_ = clockUs();
                    result->error = {Error::Cancelled};
                }
                completed(std::move(*result));
                return true;
            }
            else {
#if defined(QDNX_HLS)
                if (active_ == Task::Video) {
                    if ((down & HidNpadButton_Minus) ||
                        (view_.modal == Modal::PlaybackDiag && (down & HidNpadButton_B))) {
                        if (view_.modal == Modal::PlaybackDiag) view_.modal = diagnosticBack_;
                        else {
                            openDiagnostics();
                            showPreparation();
                        }
                        dirty = true;
                        down &= ~static_cast<std::uint64_t>(HidNpadButton_B);
                    }
                    if (view_.modal == Modal::PlaybackDiag && now >= nextReport_) {
                        showPreparation();
                        nextReport_ = now + 250;
                        dirty = true;
                    }
                    const auto at = clockUs();
                    if (playbackRequest_.mode != PlaybackMode::Wiliwili && !view_.cancelling &&
                        !(down & HidNpadButton_B) && playbackRequest_.started &&
                        at >= playbackRequest_.started && at - playbackRequest_.started >= PreparationLimitUs) {
                        preparationTimedOut_ = true;
                        worker_.cancel();
                        view_.cancelling = true;
                        dirty = true;
                    }
                }
#endif
                if ((down & HidNpadButton_B) && !view_.cancelling) {
                    if (active_ == Task::Video) exitPressed_ = clockUs();
                    worker_.cancel();
                    view_.cancelling = true;
                    view_.qr = {};
                    dirty = true;
                }
                if (active_ == Task::SignIn) {
                    auto login = worker_.login();
                    if (login.screen != Screen::Welcome) {
                        const int seconds = login.deadline > now ?
                            static_cast<int>((login.deadline - now + 999) / 1000) : 0;
                        if (view_.screen != login.screen || view_.seconds != seconds) {
                            view_.screen = login.screen;
                            view_.qr = (!view_.cancelling && seconds) ? login.qr : QrImage{};
                            view_.seconds = seconds;
                            dirty = true;
                        }
                    }
                } else if (active_ == Task::Preview && now >= nextProgress_) {
                    nextProgress_ = now + 75;
                    const auto progress = worker_.previewLoad();
                    if (!(progress == view_.previewLoad)) { view_.previewLoad = progress; dirty = true; }
                } else if (active_ == Task::Save && now >= nextProgress_) {
                    nextProgress_ = now + 120;
                    auto done = worker_.progress().done.load(), total = worker_.progress().total.load();
                    if (done != view_.done || total != view_.total) {
                        if (saveSpeedAt_ && now > saveSpeedAt_ && done >= saveSpeedDone_) {
                            const auto dtMs = now - saveSpeedAt_;
                            const auto instant = static_cast<double>(done - saveSpeedDone_) * 1000. / dtMs;
                            const auto smoothed = view_.liveSpeedBytes ?
                                (view_.liveSpeedBytes * 0.65 + instant * 0.35) : instant;
                            view_.liveSpeedBytes = static_cast<std::uint64_t>(std::llround(std::max(0., smoothed)));
                        }
                        saveSpeedAt_ = now;
                        saveSpeedDone_ = done;
                        view_.done = done; view_.total = total; dirty = true;
                    } else if (saveSpeedAt_ && now > saveSpeedAt_ + 2000 && view_.liveSpeedBytes) {
                        view_.liveSpeedBytes = 0;
                        dirty = true;
                    }
                } else if (active_ == Task::Video && now >= nextProgress_) {
                    nextProgress_ = now + 150;
                    std::uint64_t rate = 0;
                    if (playbackRequest_.io) {
                        if (const auto mbps = playbackRequest_.io->snapshot().liveMBps; mbps && *mbps > 0.)
                            rate = static_cast<std::uint64_t>(std::llround(*mbps * 1048576.));
                    }
                    if (rate != view_.liveSpeedBytes) {
                        view_.liveSpeedBytes = rate;
                        dirty = true;
                    }
#if defined(QDNX_SPEED_DIAG)
                } else if (active_ == Task::SpeedTest && now >= nextProgress_) {
                    nextProgress_ = now + 150;
                    const auto clock = clockUs();
                    const auto began = worker_.sampleStarted();
                    view_.network.target = worker_.progress().total.load();
                    view_.network.test = {worker_.progress().done.load(), began && clock >= began ? clock - began : 0};
                    dirty = true;
#endif
                }
                return dirty;
            }
        }

        if (view_.screen == Screen::Video && player_) return playback(down, touch, now) || dirty;
        if (view_.screen == Screen::Preview) return preview(down, held, now) || dirty;
#if defined(QDNX_SPEED_DIAG)
        if (view_.modal == Modal::NetworkDiag) return networkInput(down) || dirty;
#endif
#if defined(QDNX_COMBINED)
        if (view_.modal == Modal::PlayerConfig) return configInput(down, touch, now) || dirty;
        if (view_.nativeBrowser &&
            (view_.screen == Screen::Files || view_.screen == Screen::Recent || view_.screen == Screen::Profile) &&
            view_.modal == Modal::None && (touch.command == Touch::PlayerConfig
#if defined(QDNX_WILI_SETTINGS)
            || ((down & HidNpadButton_Minus) && touch.command != Touch::Diagnostics)
#endif
            )) {
            openConfig();
            return true;
        }
#endif
        if (view_.modal == Modal::PlaybackDiag) return diagnosticInput(down, now, touch) || dirty;
        if ((view_.screen == Screen::Files ||
             (view_.nativeBrowser && (view_.screen == Screen::Recent || view_.screen == Screen::Profile))) &&
            view_.modal == Modal::None && (down & HidNpadButton_Minus)) {
            openHomeDiagnostics();
            return true;
        }

        if (view_.screen == Screen::Welcome && view_.modal == Modal::None) {
            if (down & HidNpadButton_B) {
                openExitConfirm();
                return true;
            }
            if ((view_.ready || view_.automaticLogin) && view_.vaultPresent && (down & HidNpadButton_X)) {
                view_.modal = Modal::DiscardSaved;
                return true;
            }
            if (view_.ready && (down & HidNpadButton_A)) {
                if (!view_.vaultPresent) beginQr(now);
                else {
#if defined(QDNX_BOREALIS)
                    start({Task::Restore, {}, 1, {}});
#else
                    auto password = askPassword("解锁本机登录");
                    if (password) start({Task::Restore, {}, 1, {}, std::move(password.value)});
                    else if (password.error.kind != Error::Cancelled) notice(explain(password.error));
#endif
                }
                return true;
            }
            return dirty;
        }
        if (view_.modal != Modal::None) {
            if (view_.modal == Modal::Sort) {
                if (down & (HidNpadButton_B | HidNpadButton_Y)) { view_.modal = Modal::None; return true; }
                const int step = (down & (HidNpadButton_Down | HidNpadButton_StickLDown) ? 1 : 0) -
                                 (down & (HidNpadButton_Up | HidNpadButton_StickLUp) ? 1 : 0);
                if (step) {
                    view_.sortFocus = (view_.sortFocus + step + sort_dialog_layout::Count) % sort_dialog_layout::Count;
                    return true;
                }
                if (down & (HidNpadButton_X | HidNpadButton_Left | HidNpadButton_Right |
                            HidNpadButton_StickLLeft | HidNpadButton_StickLRight)) {
                    flipFileSort(static_cast<SortField>(std::clamp(view_.sortFocus, 0, sort_dialog_layout::Count - 1)));
                    return true;
                }
                if (down & HidNpadButton_A) {
                    applyFileSort(static_cast<SortField>(std::clamp(view_.sortFocus, 0, sort_dialog_layout::Count - 1)), true);
                    return true;
                }
                return dirty;
            }
            if (down & HidNpadButton_B) { view_.modal = Modal::None; return true; }
            if (view_.modal == Modal::FileActions && (down & HidNpadButton_X)) {
                view_.modal = Modal::Save;
                return true;
            }
            if (down & HidNpadButton_A) {
                if (view_.modal == Modal::Logout) reset("已退出本机登录", true, true);
                else if (view_.modal == Modal::DiscardSaved) {
                    reset({}, true);
                    if (!view_.vaultPresent) beginQr(now);
                } else if (view_.modal == Modal::Remember) {
                    view_.modal = Modal::None;
                    promptRemember();
                } else if (view_.modal == Modal::ClearRecentVideos) {
                    view_.modal = Modal::None;
                    Job job{Task::ClearRecentVideos, {}, 1, {}};
                    job.epochMs = wallEpochMs();
                    start(std::move(job));
                } else if (view_.modal == Modal::RemoveRecentItem) {
                    view_.modal = Modal::None;
                    if (view_.recentOpenCursor < recent_.opened.size()) {
                        const auto item = recent_.opened[view_.recentOpenCursor];
                        history_.removeOpened(item.entry.id, item.recordId);
                        flushHistory(true);
                        if (!item.recordId.empty()) {
                            Job job{Task::RemoveRecentItem, {}, 1, item.entry};
                            job.recordId = item.recordId;
                            start(std::move(job));
                        } else {
                            recent_.opened.erase(recent_.opened.begin() + static_cast<std::ptrdiff_t>(view_.recentOpenCursor));
                            clampRecentCursors();
                            notice("已从本机最近记录移除", true);
                        }
                    }
                }
                else if (view_.modal == Modal::FileActions && view_.cursor < listing_.entries.size()) {
                    const std::string pdirFid = path_.empty() ? "0" : path_.back().id;
                    const std::string pdirName = path_.size() <= 1 ? "全部文件" : path_.back().name;
                    openMedia(listing_.entries[view_.cursor], Screen::Files, pdirFid, pdirName);
                }
                else if (view_.modal == Modal::Save && view_.cursor < listing_.entries.size()) {
                    const auto& entry = listing_.entries[view_.cursor];
                    if (start({Task::Save, {}, 1, entry})) {
                        view_.modal = Modal::Downloading;
                        view_.done = view_.total = 0;
                    } else view_.modal = Modal::None;
                }
                return true;
            }
            return dirty;
        }

        if (down & HidNpadButton_Y) {
            if (view_.nativeBrowser && view_.screen == Screen::Files && touch.command != Touch::Logout) {
                view_.browserFocus = BrowserFocus::Content;
                view_.sortFocus = static_cast<int>(view_.fileSort.field);
                view_.modal = Modal::Sort;
                return true;
            }
            if (view_.nativeBrowser && view_.screen == Screen::Recent && touch.command != Touch::Logout) {
                view_.browserFocus = BrowserFocus::Content;
                if (view_.recentArea == RecentArea::Videos && !recent_.videos.empty()) {
                    view_.modal = Modal::ClearRecentVideos;
                    return true;
                }
                if (view_.recentArea == RecentArea::Opened && view_.recentOpenCursor < recent_.opened.size()) {
                    view_.modal = Modal::RemoveRecentItem;
                    return true;
                }
                return dirty;
            }
            view_.modal = Modal::Logout;
            return true;
        }
        if (view_.nativeBrowser &&
            (view_.screen == Screen::Files || view_.screen == Screen::Recent || view_.screen == Screen::Profile)) {
            if (down & HidNpadButton_ZL) {
                const Screen target = view_.screen == Screen::Profile ? Screen::Recent : Screen::Files;
                return openBrowserTab(target);
            }
            if (down & HidNpadButton_ZR) {
                const Screen target = view_.screen == Screen::Files ? Screen::Recent : Screen::Profile;
                return openBrowserTab(target);
            }
            const bool suppressLeftToRail = view_.screen == Screen::Recent &&
                view_.browserFocus == BrowserFocus::Content &&
                view_.recentArea == RecentArea::Videos &&
                view_.recentVideoCursor > 0;
            const auto nav = browserKey(down);
            if (nav && !(suppressLeftToRail && *nav == BrowserKey::Left)) {
                const auto step = browserStep(view_.screen, view_.browserFocus, *nav);
                if (step.handled) {
                    view_.browserFocus = step.focus;
#if defined(QDNX_WILI_SETTINGS)
                    if (step.action == Touch::PlayerConfig) { openConfig(); return true; }
                    if (step.action == Touch::Diagnostics) { openHomeDiagnostics(); return true; }
#endif
                    if (step.screen != view_.screen) return openBrowserTab(step.screen);
                    return true;
                }
            }
            if (view_.browserFocus != BrowserFocus::Content && !(down & HidNpadButton_X)) return dirty;
        }
        if (view_.screen == Screen::Recent) return recentInput(down, held, now) || dirty;
        if (view_.screen == Screen::Profile) {
            if (down & (HidNpadButton_ZL | HidNpadButton_B)) {
                view_.screen = Screen::Files;
                notice({});
                return true;
            }
            if (down & HidNpadButton_A) { start({Task::Profile, {}, 1, {}}); return true; }
            if (!view_.automaticLogin && (down & HidNpadButton_X)) { promptRemember(); return true; }
            return dirty;
        }
        if (down & HidNpadButton_ZR) {
            view_.screen = Screen::Profile;
            notice({});
            if (!view_.profile) start({Task::Profile, {}, 1, {}});
            return true;
        }
        if (down & HidNpadButton_B) {
            if (path_.size() > 1) {
                auto goal = path_;
                goal.pop_back();
                load(std::move(goal));
                return true;
            }
            openExitConfirm();
            return true;
        }
        if (down & HidNpadButton_X) {
            load(path_);
            return true;
        }
        if (((down & HidNpadButton_L) && listing_.number > 1) ||
            ((down & HidNpadButton_R) && listing_.hasNext && listing_.number < 1'000'000)) {
            auto goal = path_;
            if ((down & HidNpadButton_L) && listing_.number > 1) --goal.back().page;
            else ++goal.back().page;
            goal.back().cursor = 0;
            load(std::move(goal));
            return true;
        }

        constexpr auto up = HidNpadButton_Up | HidNpadButton_StickLUp;
        constexpr auto dn = HidNpadButton_Down | HidNpadButton_StickLDown;
        int direction = (held & up ? -1 : 0) + (held & dn ? 1 : 0);
        if (direction != direction_ || (down & (up | dn))) {
            direction_ = direction;
            nextMove_ = now + 280;
        } else if (direction && now >= nextMove_) nextMove_ = now + 72;
        else direction = 0;
        if (direction && !listing_.entries.empty()) {
            dirty = select(static_cast<int>(view_.cursor) + direction) || dirty;
        }

        if ((down & HidNpadButton_A) && view_.cursor < listing_.entries.size()) {
            const auto& entry = listing_.entries[view_.cursor];
            if (entry.folder) {
                if (path_.size() >= 48) notice("目录过深，无法继续进入");
                else {
                    auto goal = path_;
                    goal.push_back({entry.id, entry.name, 1, 0});
                    load(std::move(goal));
                }
            } else view_.modal = previewKind(entry) == PreviewKind::None ? Modal::Save : Modal::FileActions;
            return true;
        }
        return dirty;
    }

private:
    Worker& worker_;
    Client& client_;
    View view_;
    bool settingsDirty_ = false;
    void persistSettings(bool immediate = true) {
        if (immediate) {
            saveSettings(view_);
            settingsDirty_ = false;
        } else {
            settingsDirty_ = true;
        }
    }
    void flushSettings() {
        if (settingsDirty_) {
            saveSettings(view_);
            settingsDirty_ = false;
        }
    }
    Page listing_;
    PreviewData preview_;
    Profile profile_;
    LocalHistory history_;
    RecentFeed recent_;
    std::string historyAccountKey_ = "default";
    std::string bgSession_;
    BehaviorSyncWorker behaviorSync_;
    CoverLoader coverLoader_;
    std::uint64_t coverGeneration_ = 0;
    bool recentLoadedOnce_ = false, recentDirty_ = true, recentAutoRefreshedCovers_ = false;
    bool historyDirty_ = false;
    std::uint64_t lastHistorySaveMs_ = 0;
    PlaySyncPolicy playSync_;
    Entry activeMediaEntry_{};
    std::string activeMediaPdirFid_, activeMediaPdirName_, activeVideoSeriesName_;
    Screen mediaReturnScreen_ = Screen::Files;
    double initialResumeSec_ = 0.;
    std::uint64_t activeVideoDurationSec_ = 0;
    bool activeVideoPortrait_ = false;
    std::unique_ptr<Player> player_;
#ifdef QDNX_USB_LIVE
    std::uint64_t nextUsb_=0;
    std::uint32_t usbSession_=0,usbSeq_=0;
#ifdef QDNX_SYNC_LAB
    bool autoBenchStarted_=false;std::uint64_t nextBenchCheck_=0;
#endif
#endif
    std::vector<std::uint64_t> textHistory_;
    std::optional<std::size_t> nextAudio_;
    std::vector<Location> path_, target_;
    Task active_ = Task::None;
    std::uint64_t nextQr_ = 0, nextProgress_ = 0, nextMove_ = 0;
    std::uint64_t saveSpeedAt_ = 0, saveSpeedDone_ = 0;
    int direction_ = 0;
    int scrollDirection_ = 0;
    std::uint64_t nextScroll_ = 0;
    std::uint64_t nextPdfPan_ = 0;
    std::uint64_t controlsUntil_ = 0;
    std::uint64_t nextReport_ = 0;
    Modal diagnosticBack_ = Modal::None;
    Modal exitBack_ = Modal::None;
#if defined(QDNX_SPEED_DIAG)
    Modal networkBack_ = Modal::None;
#endif
    PlaybackRequest playbackRequest_;
#if defined(QDNX_COMBINED)
    VideoDecoder decodeAttempt_ = VideoDecoder::Software;
#if defined(QDNX_PIPELINE_DIAG)
    bool classicSession_ = false;
#endif
    PlaybackTuning attemptTuning_;
    Modal configBack_ = Modal::None;
#endif
    std::optional<Tick> exitPressed_;
#if defined(QDNX_HLS)
    struct SourceChange {
        HlsQuality target;
        PlaybackStart start;
        PlaybackMode mode;
        VideoDecoder decoder;
        bool stopping = true, fallback = false, cancel = false;
    };
    std::optional<SourceChange> sourceChange_;
    PlaybackStart sourceStart_;
    double originalDuration_ = 0.;
    std::uint64_t fallbackNoticeAt_ = 0;
    QualityLookup qualityLookup_;
    // Retained only while this file is open. A retry never reads or mutates
    // the live player's cookie jar from the UI thread.
    std::shared_ptr<const QualityLookupInput> currentQualityLookup_;
    std::uint64_t qualityGeneration_ = 0;
    bool preparationTimedOut_ = false;
#endif

    static std::optional<BrowserKey> browserKey(std::uint64_t down) {
        if (down & HidNpadButton_B) return BrowserKey::Back;
        if (down & HidNpadButton_A) return BrowserKey::Confirm;
        if (down & (HidNpadButton_Left | HidNpadButton_StickLLeft)) return BrowserKey::Left;
        if (down & (HidNpadButton_Right | HidNpadButton_StickLRight)) return BrowserKey::Right;
        if (down & (HidNpadButton_Up | HidNpadButton_StickLUp)) return BrowserKey::Up;
        if (down & (HidNpadButton_Down | HidNpadButton_StickLDown)) return BrowserKey::Down;
        return std::nullopt;
    }

    bool openBrowserTab(Screen screen) {
        view_.browserFocus = BrowserFocus::Content;
        if (view_.screen == screen) return true;
        view_.screen = screen;
        notice({});
        if (screen == Screen::Profile && !view_.profile) start({Task::Profile, {}, 1, {}});
        if (screen == Screen::Recent) {
            if (!view_.recent) rebuildRecentFromLocal();
            const std::uint64_t nowWall = wallEpochMs();
            const bool stale = !recentLoadedOnce_ || recentDirty_ ||
                (recent_.fetchedAtMs && nowWall > recent_.fetchedAtMs && nowWall - recent_.fetchedAtMs >= 60'000ULL);
            if (stale) startRecentSync(false);
            else startCoverFetch();
        }
        return true;
    }

    void sendBehavior(BehaviorReport report) {
        behaviorSync_.enqueue(bgSession_, std::move(report));
    }

    void flushHistory(bool immediate) {
        if (!historyDirty_) return;
        const auto now = millis();
        if (!immediate && lastHistorySaveMs_ && now < lastHistorySaveMs_ + PlayHeartbeatIntervalMs) return;
        if (ensureSettingsDir() && history_.save(HistoryPath, historyAccountKey_)) {
            historyDirty_ = false;
            lastHistorySaveMs_ = now;
        }
    }

    void reloadHistoryForAccount(std::string_view key) {
        const std::string nextKey = key.empty() ? std::string("default") : std::string(key);
        if (nextKey == historyAccountKey_ && (!history_.videos().empty() || !history_.opened().empty())) return;
        flushHistory(true);
        historyAccountKey_ = nextKey;
        history_.load(HistoryPath, historyAccountKey_);
    }

    void clampRecentCursors() {
        namespace rl = recent_layout;
        if (recent_.videos.empty()) {
            view_.recentVideoCursor = view_.recentVideoTop = 0;
            if (!recent_.opened.empty()) view_.recentArea = RecentArea::Opened;
        } else {
            view_.recentVideoCursor = std::min(view_.recentVideoCursor, recent_.videos.size() - 1);
            const std::size_t maxTop = recent_.videos.size() > rl::CardCount ? recent_.videos.size() - rl::CardCount : 0;
            view_.recentVideoTop = std::min(view_.recentVideoTop, maxTop);
            if (view_.recentVideoCursor < view_.recentVideoTop) view_.recentVideoTop = view_.recentVideoCursor;
            else if (view_.recentVideoCursor >= view_.recentVideoTop + rl::CardCount)
                view_.recentVideoTop = view_.recentVideoCursor - rl::CardCount + 1;
        }
        if (recent_.opened.empty()) {
            view_.recentOpenCursor = view_.recentOpenTop = 0;
            if (!recent_.videos.empty()) view_.recentArea = RecentArea::Videos;
        } else {
            view_.recentOpenCursor = std::min(view_.recentOpenCursor, recent_.opened.size() - 1);
            const std::size_t maxTop = recent_.opened.size() > rl::OpenCount ? recent_.opened.size() - rl::OpenCount : 0;
            view_.recentOpenTop = std::min(view_.recentOpenTop, maxTop);
            if (view_.recentOpenCursor < view_.recentOpenTop) view_.recentOpenTop = view_.recentOpenCursor;
            else if (view_.recentOpenCursor >= view_.recentOpenTop + rl::OpenCount)
                view_.recentOpenTop = view_.recentOpenCursor - rl::OpenCount + 1;
        }
    }

    bool selectRecentVideo(int candidate) {
        if (recent_.videos.empty()) return false;
        namespace rl = recent_layout;
        const auto next = static_cast<std::size_t>(std::clamp(candidate, 0, static_cast<int>(recent_.videos.size()) - 1));
        if (view_.recentVideoCursor == next) return false;
        view_.recentVideoCursor = next;
        if (next < view_.recentVideoTop) view_.recentVideoTop = next;
        else if (next >= view_.recentVideoTop + rl::CardCount) view_.recentVideoTop = next - rl::CardCount + 1;
        return true;
    }

    bool scrollRecentVideos(int diff) {
        if (!diff || recent_.videos.size() <= recent_layout::CardCount) return false;
        namespace rl = recent_layout;
        const auto top = static_cast<std::size_t>(std::clamp(
            static_cast<int>(view_.recentVideoTop) + diff, 0,
            static_cast<int>(recent_.videos.size() - rl::CardCount)));
        if (top == view_.recentVideoTop) return false;
        view_.recentVideoTop = top;
        view_.recentVideoCursor = std::clamp(view_.recentVideoCursor, top, top + rl::CardCount - 1);
        return true;
    }

    bool selectRecentOpened(int candidate) {
        if (recent_.opened.empty()) return false;
        namespace rl = recent_layout;
        const auto next = static_cast<std::size_t>(std::clamp(candidate, 0, static_cast<int>(recent_.opened.size()) - 1));
        if (view_.recentOpenCursor == next) return false;
        view_.recentOpenCursor = next;
        if (next < view_.recentOpenTop) view_.recentOpenTop = next;
        else if (next >= view_.recentOpenTop + rl::OpenCount) view_.recentOpenTop = next - rl::OpenCount + 1;
        return true;
    }

    bool scrollRecentOpened(int diff) {
        if (!diff || recent_.opened.size() <= recent_layout::OpenCount) return false;
        namespace rl = recent_layout;
        const auto top = static_cast<std::size_t>(std::clamp(
            static_cast<int>(view_.recentOpenTop) + diff, 0,
            static_cast<int>(recent_.opened.size() - rl::OpenCount)));
        if (top == view_.recentOpenTop) return false;
        view_.recentOpenTop = top;
        view_.recentOpenCursor = std::clamp(view_.recentOpenCursor, top, top + rl::OpenCount - 1);
        return true;
    }

    void rebuildRecentFromLocal() {
        auto preservedCovers = std::move(recent_.covers);
        const bool wasSynced = recent_.cloudSynced;
        recent_ = history_.mergeFeed(nullptr, nullptr, nullptr, {}, wallEpochMs(), wasSynced);
        recent_.covers = std::move(preservedCovers);
        ++recent_.generation;
        view_.recent = &recent_;
        clampRecentCursors();
    }

    void startRecentSync(bool manual) {
        if (active_ != Task::None) return;
        if (manual) recentAutoRefreshedCovers_ = false;
        if (coverLoader_.running()) {
            coverLoader_.cancel();
            ++coverGeneration_;
            view_.recentLoadingCovers = false;
        }
        Job job{Task::Recent, {}, 1, {}};
        job.epochMs = wallEpochMs();
        start(std::move(job));
    }

    void startCoverFetch() {
        if (coverLoader_.running() || recent_.videos.empty()) return;
        std::vector<CoverLoader::RequestItem> todo;
        todo.reserve(12);
        for (const auto& v : recent_.videos) {
            if (todo.size() >= 12) break;
            if (v.deleted || v.entry.thumbnail.empty()) continue;
            const bool have = std::any_of(recent_.covers.begin(), recent_.covers.end(), [&](const RecentCoverImage& c) {
                return c.fid == v.entry.id && c.width > 0 && !c.rgba.empty();
            });
            if (!have) todo.push_back({v.entry.id, v.entry.thumbnail});
        }
        if (todo.empty()) {
            view_.recentLoadingCovers = false;
            return;
        }
        ++coverGeneration_;
        view_.recentLoadingCovers = coverLoader_.start(coverGeneration_, bgSession_, std::move(todo));
    }

    bool recentInput(std::uint64_t down, std::uint64_t held, std::uint64_t now) {
        if (down & HidNpadButton_B) return openBrowserTab(Screen::Files);
        if (down & HidNpadButton_X) {
            startRecentSync(true);
            return true;
        }
        constexpr auto up = HidNpadButton_Up | HidNpadButton_StickLUp;
        constexpr auto dn = HidNpadButton_Down | HidNpadButton_StickLDown;
        constexpr auto lt = HidNpadButton_Left | HidNpadButton_StickLLeft;
        constexpr auto rt = HidNpadButton_Right | HidNpadButton_StickLRight;
        if (view_.recentArea == RecentArea::Videos) {
            if (down & dn) {
                if (!recent_.opened.empty()) {
                    view_.recentArea = RecentArea::Opened;
                    return true;
                }
                return false;
            }
            if (down & lt) return selectRecentVideo(static_cast<int>(view_.recentVideoCursor) - 1);
            if (down & rt) return selectRecentVideo(static_cast<int>(view_.recentVideoCursor) + 1);
            if ((down & HidNpadButton_A) && view_.recentVideoCursor < recent_.videos.size()) {
                const auto& rv = recent_.videos[view_.recentVideoCursor];
                if (rv.deleted) {
                    notice("该视频已在云端删除或移动，按 X 可刷新状态");
                    return true;
                }
                openRecentPlayable(rv.entry, rv.pdirFid, rv.pdirName,
                                   rv.durationSec, rv.playProgressSec, rv.seriesName);
                return true;
            }
            return false;
        }
        // RecentArea::Opened
        int direction = (held & up ? -1 : 0) + (held & dn ? 1 : 0);
        if (direction != direction_ || (down & (up | dn))) {
            direction_ = direction;
            nextMove_ = now + 280;
        } else if (direction && now >= nextMove_) nextMove_ = now + 72;
        else direction = 0;
        if (direction < 0 && view_.recentOpenCursor == 0 && !recent_.videos.empty()) {
            view_.recentArea = RecentArea::Videos;
            return true;
        }
        if (direction && !recent_.opened.empty()) {
            return selectRecentOpened(static_cast<int>(view_.recentOpenCursor) + direction);
        }
        if ((down & HidNpadButton_A) && view_.recentOpenCursor < recent_.opened.size()) {
            const auto& ro = recent_.opened[view_.recentOpenCursor];
            if (ro.deleted) {
                notice("该文件已在云端删除或移动，按 X 可刷新状态");
                return true;
            }
            if (ro.entry.folder) {
                std::vector<Location> goal{{"0", "我的文件", 1, 0}, {ro.entry.id, ro.entry.name, 1, 0}};
                load(std::move(goal));
                return true;
            }
            if (playable(previewKind(ro.entry))) {
                openRecentPlayable(ro.entry, ro.pdirFid, ro.pdirName,
                                   ro.durationSec, ro.playProgressSec, ro.seriesName);
                return true;
            }
            if (previewKind(ro.entry) != PreviewKind::None) {
                openMedia(ro.entry, Screen::Recent, ro.pdirFid, ro.pdirName,
                          ro.durationSec, ro.playProgressSec, ro.seriesName, ro.docProgress);
                return true;
            }
            if (start({Task::Save, {}, 1, ro.entry})) {
                view_.mediaTitle = ro.entry.name;
                view_.modal = Modal::Downloading;
                view_.done = view_.total = 0;
            }
            return true;
        }
        return false;
    }

    double resolveResumeSeconds(std::string_view fid, std::uint64_t knownDur, std::uint64_t knownProg) const {
        double local = history_.resumeSecondsFor(fid, knownDur);
        double cloud = 0.;
        std::uint64_t prog = knownProg;
        std::uint64_t dur = knownDur;
        if (!prog) {
            for (const auto& v : recent_.videos) {
                if (v.entry.id == fid) {
                    prog = v.playProgressSec;
                    if (!dur) dur = v.durationSec;
                    break;
                }
            }
        }
        if (prog >= 5ULL && !(dur > 0 && (prog * 100ULL >= dur * 95ULL || prog + 10ULL >= dur))) {
            cloud = static_cast<double>(prog);
        }
        return std::max(local, cloud);
    }

    void recordPlayProgressSnapshot(double posSec, double durSec, bool eof) {
        if (!cloud::validId(activeMediaEntry_.id)) return;
        const std::uint64_t dur = (std::isfinite(durSec) && durSec > 0.)
            ? static_cast<std::uint64_t>(std::llround(durSec))
            : activeVideoDurationSec_;
        const std::uint64_t prog = eof && dur > 0
            ? dur
            : static_cast<std::uint64_t>(std::floor(std::max(0., std::isfinite(posSec) ? posSec : 0.)));
        const std::uint64_t nowWall = wallEpochMs();
        if (view_.mediaKind == PreviewKind::Audio) {
            history_.recordOpenedFile(activeMediaEntry_, activeMediaPdirFid_, activeMediaPdirName_,
                                      2, dur, prog, 0, nowWall);
        } else {
            history_.recordVideoProgress(activeMediaEntry_, activeMediaPdirFid_, activeMediaPdirName_,
                                         dur, prog, nowWall, activeVideoPortrait_, activeVideoSeriesName_);
        }
        historyDirty_ = true;
        recentDirty_ = true;
        // Also update the live in-memory RecentFeed immediately so cards reflect progress on return!
        for (auto& v : recent_.videos) {
            if (v.entry.id == activeMediaEntry_.id) {
                if (dur > 0) v.durationSec = dur;
                v.playProgressSec = prog;
                v.viewAt = nowWall;
                v.isOpen = true;
                break;
            }
        }
        for (auto& o : recent_.opened) {
            if (o.entry.id == activeMediaEntry_.id) {
                if (dur > 0) o.durationSec = dur;
                o.playProgressSec = prog;
                o.eventTime = nowWall;
                o.isOpen = true;
                break;
            }
        }
    }

    void finishPlaySync(const PlaybackStatus& state, std::uint64_t nowMono) {
        if (!playSync_.active()) return;
        const bool completed = state.eof || (state.duration > 0. && state.position >= state.duration * 0.95);
        if (auto rep = playSync_.onFinish(state.position, state.duration, completed, nowMono)) {
            recordPlayProgressSnapshot(state.position, state.duration, completed);
            sendBehavior(*rep);
        } else if (state.ready() && state.position >= 3.) {
            recordPlayProgressSnapshot(state.position, state.duration, completed);
        }
        flushHistory(true);
    }

    void beginQr(std::uint64_t now) {
        if (now < nextQr_) return;
        nextQr_ = now + 2500;
        if (start({Task::SignIn, {}, 1, {}})) view_.screen = Screen::Preparing;
    }

    void promptRemember() {
        auto first = askPassword("设置本机解锁密码");
        if (!first) { if (first.error.kind != Error::Cancelled) notice(explain(first.error)); return; }
        auto again = askPassword("再输入一次解锁密码");
        if (!again) { if (again.error.kind != Error::Cancelled) notice(explain(again.error)); return; }
        if (first.value.view() != again.value.view()) { notice("两次输入不一致，未保存"); return; }
        again.value.clear();
        start({Task::Remember, {}, 1, {}, std::move(first.value)});
    }

    bool select(int candidate) {
        if (listing_.entries.empty() || path_.empty()) return false;
        const auto selected = static_cast<std::size_t>(std::clamp(candidate, 0, static_cast<int>(listing_.entries.size()) - 1));
        if (view_.cursor == selected) return false;
        view_.cursor = path_.back().cursor = selected;
        if (selected < view_.top) view_.top = selected;
        else if (selected >= view_.top + Visible) view_.top = selected - Visible + 1;
        return true;
    }

    bool scrollFiles(int diff) {
        if (!diff || path_.empty() || listing_.entries.size() <= Visible) return false;
        const auto top = static_cast<std::size_t>(std::clamp(static_cast<int>(view_.top) + diff, 0,
            static_cast<int>(listing_.entries.size() - Visible)));
        if (top == view_.top) return false;
        view_.top = top;
        view_.cursor = path_.back().cursor = std::clamp(view_.cursor, top, top + Visible - 1);
        return true;
    }

    bool scrollText(int diff) {
        if (!diff || !isTextView(preview_.kind) || preview_.lines.size() <= TextRows) return false;
        const auto limit = static_cast<int>(preview_.lines.size() - TextRows);
        const auto next = static_cast<std::size_t>(std::clamp(static_cast<int>(view_.textTop) + diff, 0, limit));
        const bool changed = next != view_.textTop;
        view_.textTop = next;
        return changed;
    }

    void openRecentPlayable(const Entry& entry, std::string_view pdirFid, std::string_view pdirName,
                            std::uint64_t knownDur, std::uint64_t knownProg, std::string_view seriesName) {
        if (!path_.empty() && cloud::validId(pdirFid) && path_.back().id == pdirFid) {
            for (std::size_t i = 0; i < listing_.entries.size(); ++i) {
                if (listing_.entries[i].id == entry.id) {
                    select(static_cast<int>(i));
                    Entry merged = listing_.entries[i];
                    if (merged.thumbnail.empty()) merged.thumbnail = entry.thumbnail;
                    const std::string resolvedName = path_.size() <= 1 ? "全部文件" : path_.back().name;
                    openMedia(merged, Screen::Files, pdirFid, resolvedName, knownDur, knownProg, seriesName);
                    return;
                }
            }
        }
        openMedia(entry, Screen::Recent, pdirFid, pdirName, knownDur, knownProg, seriesName, 0, true);
    }

    void openMedia(const Entry& entry, Screen returnScreen = Screen::Files,
                   std::string_view pdirFid = {}, std::string_view pdirName = {},
                   std::uint64_t knownDur = 0, std::uint64_t knownProg = 0,
                   std::string_view seriesName = {}, unsigned knownDocPage = 0,
                   bool loadParentDir = false) {
#if defined(QDNX_HLS)
        clearQualityLookup();
#endif
        activeMediaEntry_ = entry;
        mediaReturnScreen_ = returnScreen;
        activeMediaPdirFid_.assign(pdirFid);
        activeMediaPdirName_.assign(pdirName);
        activeVideoSeriesName_.assign(seriesName);
        activeVideoDurationSec_ = knownDur;
        activeVideoPortrait_ = false;
        view_.mediaKind = previewKind(entry);
        view_.mediaTitle = entry.name;
        const auto task = playable(view_.mediaKind) ? Task::Video : Task::Preview;
        PdfRequest pdfReq{};
        if (task == Task::Video) {
            initialResumeSec_ = resolveResumeSeconds(entry.id, knownDur, knownProg);
            playSync_.reset(entry.id, view_.mediaKind == PreviewKind::Audio,
                            static_cast<std::uint64_t>(std::max(0., initialResumeSec_)));
#if defined(QDNX_HLS)
            view_.cloudQualities = {};
            view_.cloudSource = {};
            view_.cloudSwitching = view_.cloudFallbackNotice = false;
            sourceChange_.reset();
            sourceStart_ = {};
            originalDuration_ = 0.;
            fallbackNoticeAt_ = 0;
#endif
#if defined(QDNX_COMBINED)
#if defined(QDNX_PIPELINE_DIAG)
            classicSession_ = view_.mediaKind == PreviewKind::Video && view_.nextClassicOutput;
            decodeAttempt_ = view_.mediaKind == PreviewKind::Video ? preferredDecoder() : VideoDecoder::Software;
#else
            decodeAttempt_ = view_.mediaKind == PreviewKind::Video && view_.tryHardware ?
                VideoDecoder::PreferHardware : VideoDecoder::Software;
#endif
            attemptTuning_ = view_.tuning;
#endif
            playbackRequest_ = {view_.nextMode, clockUs(), std::make_shared<PlaybackIo>()};
            exitPressed_.reset();
        } else {
            initialResumeSec_ = 0.;
            playSync_.reset({}, false, 0);
            textHistory_.clear();
            view_.textPrev = false;
            view_.textPage = 1;
            view_.previewNotice.clear();
            view_.pdfCamera = {};
            if (view_.mediaKind == PreviewKind::Pdf) {
                const unsigned savedPage = std::max(knownDocPage, history_.resumePdfPageFor(entry.id));
                if (savedPage > 1) pdfReq.page = static_cast<int>(savedPage - 1);
            }
            const int cat = view_.mediaKind == PreviewKind::Image ? 3 :
                            (view_.mediaKind == PreviewKind::Pdf || isTextView(view_.mediaKind)) ? 4 : 6;
            const unsigned docP = view_.mediaKind == PreviewKind::Pdf ? static_cast<unsigned>(pdfReq.page + 1) : 0U;
            history_.recordOpenedFile(entry, pdirFid, pdirName, cat, 0, 0, docP, wallEpochMs());
            historyDirty_ = true;
            recentDirty_ = true;
            flushHistory(true);
            if (view_.mediaKind == PreviewKind::Image) {
                sendBehavior({BehaviorEvent::ViewPic, entry.id, std::nullopt, std::nullopt});
            } else if (view_.mediaKind == PreviewKind::Pdf || isTextView(view_.mediaKind)) {
                sendBehavior({BehaviorEvent::ViewFile, entry.id, std::nullopt,
                              docP > 0 ? std::optional<unsigned>(docP) : std::nullopt});
            } else {
                sendBehavior({BehaviorEvent::OpenFile, entry.id, std::nullopt, std::nullopt});
            }
        }
        Job job{task, {}, 1, entry, {}, playbackRequest_, {}, std::move(pdfReq)};
        if (task == Task::Video && loadParentDir) {
            job.folder.assign(pdirFid);
            job.parentDirName.assign(pdirName);
            job.loadParentDir = true;
        }
#if defined(QDNX_HLS)
        job.allowQualityLookup = view_.mediaKind == PreviewKind::Video;
#endif
        view_.modal = start(std::move(job)) ? Modal::MediaOpening : Modal::None;
        if (task == Task::Video) {
            if (view_.modal == Modal::None) finishPreparation();
#if defined(QDNX_WILI_OSD)
            else {
                wiliui::enter(view_);
                if (returnScreen == Screen::Files) {
                    for (std::size_t i = 0; i < listing_.entries.size(); ++i)
                        if (previewKind(listing_.entries[i]) == view_.mediaKind) view_.wili.playlist.push_back(i);
                }
            }
#endif
        }
    }

    bool panPdf(int dx, int dy) {
        auto& camera = view_.pdfCamera;
        const auto old = camera;
        camera.x += dx;
        camera.y += dy;
        clampPdfPan(preview_.image.width, preview_.image.height, camera);
        return old.x != camera.x || old.y != camera.y;
    }

    bool readPdf(std::uint64_t down, std::uint64_t held, std::uint64_t now) {
        auto& camera = view_.pdfCamera;
        if (down & HidNpadButton_X) { camera = {}; return true; }
        if (down & (HidNpadButton_ZL | HidNpadButton_ZR)) {
            const int old = camera.percent();
            camera.level = std::clamp(camera.level + (down & HidNpadButton_ZR ? 1 : -1), 0, PdfMaxZoom);
            camera.x = camera.x * camera.percent() / old;
            camera.y = camera.y * camera.percent() / old;
            clampPdfPan(preview_.image.width, preview_.image.height, camera);
            return true;
        }
        constexpr auto left = HidNpadButton_Left | HidNpadButton_StickLLeft;
        constexpr auto right = HidNpadButton_Right | HidNpadButton_StickLRight;
        constexpr auto up = HidNpadButton_Up | HidNpadButton_StickLUp;
        constexpr auto downDir = HidNpadButton_Down | HidNpadButton_StickLDown;
        const int change = (down & HidNpadButton_R) || (!camera.level && (down & right)) ? 1 :
                           (down & HidNpadButton_L) || (!camera.level && (down & left)) ? -1 : 0;
        if (change && !activeMediaEntry_.id.empty()) {
            PdfRequest target{preview_.pdf.request.document, preview_.pdf.request.page + change};
            if (target.page >= 0 && target.page < preview_.pdf.count) {
                view_.previewNotice.clear();
                const unsigned docPage = static_cast<unsigned>(target.page + 1);
                history_.recordOpenedFile(activeMediaEntry_, activeMediaPdirFid_, activeMediaPdirName_,
                                          4, 0, 0, docPage, wallEpochMs());
                historyDirty_ = true;
                recentDirty_ = true;
                sendBehavior({BehaviorEvent::ViewFile, activeMediaEntry_.id, std::nullopt, docPage});
                if (!start({Task::Preview, {}, 1, activeMediaEntry_, {}, {}, {}, std::move(target)}))
                    view_.previewNotice = view_.notice;
                return true;
            }
        }
        if (!camera.level || now < nextPdfPan_) return false;
        nextPdfPan_ = now + 16;
        const auto pan = down | held;
        const int x = (pan & left ? 10 : 0) - (pan & right ? 10 : 0);
        const int y = (pan & up ? 10 : 0) - (pan & downDir ? 10 : 0);
        return (x || y) && panPdf(x, y);
    }

    bool preview(std::uint64_t down, std::uint64_t held, std::uint64_t now) {
        if (down & HidNpadButton_B) {
            flushHistory(true);
            view_.preview = nullptr;
            preview_ = {};
            textHistory_.clear();
            view_.previewNotice.clear();
            view_.mediaTitle.clear();
            view_.screen = mediaReturnScreen_;
            if (mediaReturnScreen_ == Screen::Recent) {
                rebuildRecentFromLocal();
                startCoverFetch();
            }
            return true;
        }
        if (preview_.kind == PreviewKind::Pdf) return readPdf(down, held, now);
        if (!isTextView(preview_.kind)) return false;
        if ((down & (HidNpadButton_ZL | HidNpadButton_ZR)) && !activeMediaEntry_.id.empty()) {
            const bool back = down & HidNpadButton_ZL;
            if (isOffice(preview_.kind)) {
                const auto& current = preview_.office;
                if ((back && current.request.section > 0) || (!back && current.request.section + 1 < current.count)) {
                    OfficeRequest target{current.request.document, back ? current.request.section - 1 : current.request.section + 1};
                    view_.previewNotice.clear();
                    if (!start({Task::Preview, {}, 1, activeMediaEntry_, {}, {}, {}, {}, std::move(target)}))
                        view_.previewNotice = view_.notice;
                    return true;
                }
            } else if ((back && !textHistory_.empty()) || (!back && preview_.next)) {
                const auto offset = back ? textHistory_.back() : preview_.next;
                view_.previewNotice.clear();
                if (!start({Task::Preview, {}, 1, activeMediaEntry_, {}, {}, {preview_.text.file, offset}}))
                    view_.previewNotice = view_.notice;
                return true;
            }
        }
        if (preview_.lines.size() <= TextRows) return false;
        constexpr auto up = HidNpadButton_Up | HidNpadButton_StickLUp;
        constexpr auto dn = HidNpadButton_Down | HidNpadButton_StickLDown;
        const int heldDirection = (held & up ? -1 : 0) + (held & dn ? 1 : 0);
        int diff = 0;
        if (heldDirection != scrollDirection_ || (down & (up | dn))) {
            scrollDirection_ = heldDirection;
            diff = heldDirection;
            nextScroll_ = now + 260;
        } else if (heldDirection && now >= nextScroll_) {
            diff = heldDirection;
            nextScroll_ = now + 62;
        }
        if (down & HidNpadButton_L) diff = -TextRows;
        if (down & HidNpadButton_R) diff = TextRows;
        return scrollText(diff);
    }

    void finishPreparation(Problem error = {}, std::optional<PlaybackReport> report = {}) {
        view_.report = report.value_or(PlaybackReport{});
        if (!report) {
            view_.report.mode = playbackRequest_.mode;
            if (playbackRequest_.io) view_.report.io = playbackRequest_.io->snapshot();
            view_.report.stage = view_.report.io.stage;
            view_.report.failure = error;
            view_.report.audioOnly = view_.mediaKind == PreviewKind::Audio;
        }
        if (exitPressed_) view_.report.exitUs = clockUs() - *exitPressed_;
        view_.reportAvailable = true;
        playbackRequest_ = {};
        exitPressed_.reset();
    }

    void openExitConfirm() {
        if (view_.modal == Modal::ExitConfirm) return;
        exitBack_ = view_.modal;
        view_.modal = Modal::ExitConfirm;
    }

    void openDiagnostics() {
        diagnosticBack_ = view_.modal;
        view_.modal = Modal::PlaybackDiag;
        view_.scrubFraction.reset();
        view_.controls = true;
        nextReport_ = 0;
        if (player_) {
            view_.report = player_->report();
            view_.reportAvailable = true;
        }
#if defined(QDNX_PIPELINE_DIAG)
        view_.diagnosticStall = view_.report.pipeline.lastStall;
#endif
    }

    void openHomeDiagnostics() {
#if defined(QDNX_SPEED_DIAG)
        networkBack_ = view_.modal;
        view_.modal = Modal::NetworkDiag;
#else
        openDiagnostics();
#endif
    }

#if defined(QDNX_SPEED_DIAG)
    bool networkInput(std::uint64_t down) {
        if (down & (HidNpadButton_B | HidNpadButton_Minus)) {
            view_.modal = networkBack_;
            return true;
        }
        if (!(down & HidNpadButton_A)) return false;
        const auto* entry = diagnosticFile(view_.page, view_.cursor);
        if (!entry) return false;
        auto& net = view_.network;
        net.test = {};
        net.target = 0;
        net.message.clear();
#if defined(QDNX_RANGE_DIAG)
        net.comparison.reset();
#endif
        if (start({Task::SpeedTest, {}, 1, *entry})) {
            nextProgress_ = 0;
            view_.busyLabel = "正在测量网盘线路…";
        } else net.message = view_.notice;
        return true;
    }
#endif

#if defined(QDNX_COMBINED)
    void openConfig() {
        configBack_ = view_.modal;
        view_.modal = Modal::PlayerConfig;
        view_.configFocus = 0;
#if defined(QDNX_WILI_SETTINGS)
        view_.settingsRail = false;
#endif
        view_.controls = true;
        nextReport_ = 0;
        if (player_) {
            view_.report = player_->report();
            view_.reportAvailable = true;
        }
    }

    bool configInput(std::uint64_t down, TouchAction touch, std::uint64_t now) {
        if (down & HidNpadButton_B) {
            view_.modal = configBack_;
            controlsUntil_ = now + 4000;
            return true;
        }
        bool changed = false;
        const int vertical = (down & (HidNpadButton_Down | HidNpadButton_StickLDown) ? 1 : 0) -
                             (down & (HidNpadButton_Up | HidNpadButton_StickLUp) ? 1 : 0);
#if defined(QDNX_WILI_SETTINGS)
        if ((down & HidNpadButton_Y) || touch.command == TouchCommand::Diagnostics) {
#if defined(QDNX_SPEED_DIAG)
            if (view_.screen == Screen::Files || view_.screen == Screen::Recent || view_.screen == Screen::Profile) {
                openHomeDiagnostics();
                return true;
            }
#endif
            if (configBack_ == Modal::PlaybackDiag) view_.modal = Modal::PlaybackDiag;
            else {
                view_.modal = configBack_;
                openDiagnostics();
            }
            return true;
        }
        const auto selectTab = [&](SettingsTab tab, bool rail) {
            view_.settingsTab = tab;
            view_.settingsRail = rail;
            view_.configFocus = 0;
        };
        if (touch.command == TouchCommand::ConfigTab && touch.value >= 0 && touch.value < 2) {
            selectTab(static_cast<SettingsTab>(touch.value), false);
            return true;
        }
        if (down & (HidNpadButton_L | HidNpadButton_R)) {
            selectTab(view_.settingsTab == SettingsTab::Playback ? SettingsTab::Interface : SettingsTab::Playback, false);
            return true;
        }
        const auto left = down & (HidNpadButton_Left | HidNpadButton_StickLLeft);
        const auto right = down & (HidNpadButton_Right | HidNpadButton_StickLRight);
        const int count = settingRows(view_.settingsTab);
        const bool tapped = touch.command == TouchCommand::ConfigField && touch.value >= 0 && touch.value < count;
        if (tapped) { view_.settingsRail = false; view_.configFocus = touch.value; }
        if (view_.settingsRail) {
            if (vertical) { selectTab(vertical < 0 ? SettingsTab::Playback : SettingsTab::Interface, true); return true; }
            if (right || (down & HidNpadButton_A)) { view_.settingsRail = false; return true; }
        } else {
            if (left) { view_.settingsRail = true; return true; }
            if (vertical) { view_.configFocus = (view_.configFocus + vertical + count) % count; changed = true; }
            if (tapped || right || (down & HidNpadButton_A)) {
                if (view_.settingsTab == SettingsTab::Interface) {
                    switch (view_.configFocus) {
                        case 0:
                            view_.themeChoice = static_cast<ThemeChoice>((static_cast<int>(view_.themeChoice) + 1) % 3);
                            break;
                        case 1:
                            view_.keepVideoControls = !view_.keepVideoControls;
                            break;
                        case 2:
                            view_.uiSound = !view_.uiSound;
                            break;
                    }
                } else switch (view_.configFocus) {
                    case 0: view_.tuning.lowQualityDecode = !view_.tuning.lowQualityDecode; break;
                    case 1: view_.tryHardware = !view_.tryHardware; break;
                    case 2:
                        view_.tuning.cacheChoice = (view_.tuning.cacheChoice + 1) % cacheChoices(view_.nextMode);
                        break;
                }
                persistSettings();
                changed = true;
            }
        }
#else
        if (vertical) { view_.configFocus = (view_.configFocus + vertical + 3) % 3; changed = true; }
        const bool tapped = touch.command == TouchCommand::ConfigField && touch.value >= 0 && touch.value < 3;
        if (tapped) view_.configFocus = touch.value;
        const int horizontal = (down & (HidNpadButton_Right | HidNpadButton_StickLRight) ? 1 : 0) -
                               (down & (HidNpadButton_Left | HidNpadButton_StickLLeft) ? 1 : 0);
        if (tapped || horizontal || (down & HidNpadButton_A)) {
            switch (view_.configFocus) {
                case 0: view_.tuning.lowQualityDecode = !view_.tuning.lowQualityDecode; break;
                case 1: view_.tryHardware = !view_.tryHardware; break;
                case 2:
                    constexpr auto size = static_cast<int>(PlaybackCacheMiB.size());
                    view_.tuning.cacheChoice = (view_.tuning.cacheChoice + (horizontal < 0 ? -1 : 1) + size) % size;
                    break;
            }
            persistSettings();
            changed = true;
        }
#endif
        if (player_ && now >= nextReport_) {
            nextReport_ = now + 250;
            view_.report = player_->report();
            changed = true;
        }
        return changed;
    }
#endif

    bool diagnosticInput(std::uint64_t down, std::uint64_t now, TouchAction touch) {
        if (down & (HidNpadButton_B | HidNpadButton_Minus)) {
            view_.modal = diagnosticBack_;
            controlsUntil_ = now + 4000;
            return true;
        }
#if defined(QDNX_COMBINED)
        if ((down & HidNpadButton_Y) || touch.command == TouchCommand::PlayerConfig) {
#if defined(QDNX_WILI_OSD)
            if (view_.screen == Screen::Video) {
                if (player_ && !wiliui::busy(view_)) {
                    view_.wili.settingsRow = wiliui::Diagnostics;
                    wiliOpen(Modal::WiliSettings, now);
                    return true;
                }
                return false;
            }
#endif
            openConfig();
            return true;
        }
#elif defined(QDNX_TRY_HW)
        if (down & HidNpadButton_Y) {
            view_.tryHardware = !view_.tryHardware;
            persistSettings();
            return true;
        }
#endif
        (void)touch;
#if defined(QDNX_PIPELINE_DIAG) && !defined(QDNX_WILI_CORE)
        if ((down & HidNpadButton_X) && !view_.working) {
            view_.nextClassicOutput = !view_.nextClassicOutput;
            return true; // Next file only. The data source, cache policy and open player stay unchanged.
        }
#endif
        if ((down & HidNpadButton_X) && view_.nextMode != PlaybackMode::Wiliwili) {
            view_.nextMode = view_.nextMode == PlaybackMode::Reference ?
                PlaybackMode::Optimized : PlaybackMode::Reference;
            return true;
        }
        if (player_ && now >= nextReport_) {
            nextReport_ = now + 250;
            view_.report = player_->report();
#if defined(QDNX_PIPELINE_DIAG)
            if (!view_.diagnosticStall) view_.diagnosticStall = view_.report.pipeline.lastStall;
#endif
            return true;
        }
        return false;
    }

    void leaveVideo() {
        const auto finalStatus = player_->status();
        finishPlaySync(finalStatus, millis());
        const auto error = finalStatus.error;
        view_.playback = nullptr;
        view_.video = {};
        view_.liveSpeedBytes = 0;
        view_.scrubFraction.reset();
        view_.report = player_->report();
#if defined(QDNX_SPEED_DIAG)
        view_.network.lastPlaybackMBps = player_->lastTransferMBps();
#endif
        player_.reset(); // Wait for the player to release the native transport before using it again.
        if (exitPressed_) view_.report.exitUs = clockUs() - *exitPressed_;
        exitPressed_.reset();
        view_.reportAvailable = true;
        view_.cancelling = false;
        view_.fullscreen = false;
        view_.controls = true;
        view_.modal = Modal::None;
        view_.screen = mediaReturnScreen_;
        view_.mediaTitle.clear();
#if defined(QDNX_WILI_OSD)
        wiliui::returnToFiles(view_, mediaReturnScreen_);
#endif
#if defined(QDNX_HLS)
        clearQualityLookup();
        sourceChange_.reset();
        view_.cloudSwitching = view_.cloudFallbackNotice = false;
        view_.cloudQualities = {};
        view_.cloudSource = {};
#endif
        if (error.kind == Error::Expired) reset(explain(error), true);
        else {
            if (mediaReturnScreen_ == Screen::Recent) {
                if (view_.recent) clampRecentCursors();
                else rebuildRecentFromLocal();
                startCoverFetch();
            }
            if (error) notice("播放失败：" + explain(error) + FileDiagnosticHint);
        }
    }

    void chooseSpeed(int choice) {
        if (choice < 0 || choice >= static_cast<int>(PlaybackSpeeds.size())) return;
        if (player_->setSpeed(PlaybackSpeeds[static_cast<std::size_t>(choice)])) view_.speedChoice = choice;
    }

    void chooseQuality(int choice) {
        if (choice < 0 || choice > 2) return;
        view_.quality = static_cast<DisplayQuality>(choice);
        player_->setDisplay(view_.quality, view_.fullscreen);
    }

#if defined(QDNX_HLS)
    void clearQualityLookup() {
        qualityLookup_.cancel();
        currentQualityLookup_.reset();
        ++qualityGeneration_;
        view_.cloudChecking = false;
        view_.cloudCanRetry = false;
        view_.cloudIssue = {};
    }

    bool maybeLookupQuality(const PlaybackStatus& state) {
        if (!currentQualityLookup_ || !view_.cloudChecking || qualityLookup_.running() || view_.cancelling ||
            (!state.ready() && view_.modal != Modal::VideoOptions && view_.modal != Modal::WiliQuality)) return false;
        if (qualityLookup_.start(currentQualityLookup_)) return false;
        view_.cloudChecking = false;
        view_.cloudIssue = {HlsLookupStep::Worker, {Error::Startup}};
        return true;
    }

    void showPreparation() {
        view_.report = {};
        view_.report.mode = playbackRequest_.mode;
        if (playbackRequest_.io) view_.report.io = playbackRequest_.io->snapshot();
        view_.report.stage = view_.report.io.stage == PlaybackStage::None ? PlaybackStage::Authorize :
            view_.report.io.stage;
        view_.report.audioOnly = view_.mediaKind == PreviewKind::Audio;
        view_.reportAvailable = true;
    }

    void finishSourceChangeFailure() {
        clearQualityLookup();
        sourceChange_.reset();
        view_.cloudSwitching = view_.cloudFallbackNotice = false;
        view_.fullscreen = false;
        view_.controls = true;
        view_.screen = mediaReturnScreen_;
#if defined(QDNX_WILI_OSD)
        wiliui::returnToFiles(view_, mediaReturnScreen_);
#endif
    }

    void launchSourceChange() {
        auto& change = *sourceChange_;
        // Never start a request on Client until the old demux thread has
        // acknowledged stop and its renderer + transport references are gone.
        view_.playback = nullptr;
        view_.video = {};
        view_.liveSpeedBytes = 0;
        view_.scrubFraction.reset();
        player_.reset();
        change.stopping = false;
        decodeAttempt_ = change.decoder;
        playbackRequest_ = {change.mode, clockUs(), std::make_shared<PlaybackIo>()};
        Job job{Task::Video, {}, 1, activeMediaEntry_, {}, playbackRequest_};
        job.cloudQuality = change.target;
        job.switchPosition = change.start.position;
        job.originalDuration = originalDuration_;
        if (start(std::move(job))) view_.modal = Modal::MediaOpening;
        else {
            finishPreparation({Error::Startup});
            finishSourceChangeFailure();
        }
    }

    VideoDecoder preferredDecoder() const {
#if defined(QDNX_PIPELINE_DIAG)
        if (classicSession_) return VideoDecoder::ClassicOutput;
#endif
        return view_.tryHardware ? VideoDecoder::PreferHardware : VideoDecoder::Software;
    }

    bool beginSourceChange(HlsQuality target, bool fallback = false, std::optional<VideoDecoder> retry = {},
                           std::optional<double> jump = {}, bool resume = false) {
        if (sourceChange_ || activeMediaEntry_.id.empty() ||
            (target.grade == view_.cloudSource.grade && !retry && !jump)) return false;
        const auto& playback = player_->status();
        if (playback.audioOnly) return false;
        const double speed = PlaybackSpeeds[static_cast<std::size_t>(view_.speedChoice)];
        double position = playback.seekTarget.value_or(playback.position);
        bool paused = playback.paused;
        if (!playback.ready() && playback.error) {
            position = sourceStart_.position;
            paused = sourceStart_.paused;
        }
        if (jump) position = *jump;
        if (resume) paused = false;
        position = std::isfinite(position) ? std::max(0., position) : 0.;
        if (playback.duration > 0. && !playback.error)
            position = std::min(position, std::max(0., playback.duration - .25));
        if (!jump && playback.ready() && position >= 3.) {
            recordPlayProgressSnapshot(position, playback.duration, false);
            sendBehavior({BehaviorEvent::PlayVideo, activeMediaEntry_.id,
                          static_cast<std::uint64_t>(std::floor(position)), std::nullopt});
        }
        sourceChange_ = SourceChange{target, {position, speed, paused}, player_->report().mode,
                                     retry.value_or(preferredDecoder()), true, fallback || view_.cloudFallbackNotice};
        view_.cloudSwitching = true;
        view_.cloudFallbackNotice = false;
        view_.modal = Modal::None;
        view_.scrubFraction.reset();
#if defined(QDNX_WILI_OSD)
        view_.wili.controllerScrub = false;
        view_.controls = true;
#endif
        if (playback.ended) launchSourceChange();
        else player_->requestStop();
        return true;
    }

    bool fallBackToOriginal(Problem problem) {
        if (!sourceChange_ || sourceChange_->target.grade == HlsGrade::Original ||
            problem.kind == Error::Cancelled || problem.kind == Error::Expired) return false;
        view_.cloudQualities.remove(sourceChange_->target.grade);
        view_.cloudIssue = {HlsLookupStep::Switch, problem};
        sourceChange_->target = {};
        sourceChange_->decoder = preferredDecoder();
        sourceChange_->fallback = true;
        launchSourceChange();
        return true;
    }

    void chooseCloudQuality(int choice) {
        if (choice >= 0 && choice < view_.cloudQualities.options())
            beginSourceChange(view_.cloudQualities.at(choice));
    }
#endif

    bool seekPlaybackTo(double fraction) {
        const auto& st = player_->status();
        if (st.duration > 0. && std::isfinite(fraction)) {
            playSync_.onSeek(st.duration * std::clamp(fraction, 0., 1.), millis());
        }
#if defined(QDNX_HLS_FMP4)
        if (player_->usesFmp4Window()) {
            const auto& state = player_->status();
            if (!state.loaded || state.ended || state.error || state.duration <= 0. || !std::isfinite(fraction))
                return false;
            return beginSourceChange(view_.cloudSource, false, {},
                state.duration * std::clamp(fraction, 0., 1.));
        }
#endif
        return player_->seekTo(fraction);
    }

    bool seekPlaybackBy(double seconds) {
        const auto& st = player_->status();
        if (st.duration > 0. && std::isfinite(seconds) && seconds != 0.) {
            playSync_.onSeek(std::clamp(st.position + seconds, 0., st.duration), millis());
        }
#if defined(QDNX_HLS_FMP4)
        if (player_->usesFmp4Window()) {
            const auto& state = player_->status();
            if (!state.loaded || state.ended || state.error || state.duration <= 0. ||
                !std::isfinite(seconds) || !seconds) return false;
            return beginSourceChange(view_.cloudSource, false, {},
                std::clamp(state.position + seconds, 0., state.duration));
        }
#endif
        return player_->seekBy(seconds);
    }

#if defined(QDNX_WILI_OSD)
    void wiliShow(std::uint64_t now) {
        view_.controls = true;
        controlsUntil_ = now + wiliui::AutoHideMs;
    }

    void wiliOpen(Modal m, std::uint64_t now) {
        if (view_.modal == Modal::WiliVolume && m != Modal::WiliVolume) flushSettings();
        view_.modal = m;
        view_.scrubFraction.reset();
        view_.wili.controllerScrub = false;
        view_.wili.top = 0;
        wiliui::focusRow(view_, wiliui::selected(view_));
        wiliShow(now);
    }

    void wiliLeave(std::optional<std::size_t> next = {}) {
        flushSettings();
        exitPressed_ = clockUs();
        view_.modal = Modal::None;
        view_.scrubFraction.reset();
        if (!player_->status().ended) {
            nextAudio_ = next; // Reopen only after the old libmpv player releases the transport.
            player_->requestStop();
            view_.cancelling = true;
        } else {
            leaveVideo();
            if (next && view_.screen == Screen::Files && *next < listing_.entries.size()) {
                select(static_cast<int>(*next));
                const std::string pdirFid = path_.empty() ? "0" : path_.back().id;
                const std::string pdirName = path_.size() <= 1 ? "全部文件" : path_.back().name;
                openMedia(listing_.entries[*next], Screen::Files, pdirFid, pdirName);
            }
        }
    }

    void wiliPause() {
        const auto& state = player_->status();
#if defined(QDNX_HLS_FMP4)
        if (state.eof && !state.ended && player_->usesFmp4Window()) {
            beginSourceChange(view_.cloudSource, false, {}, 0., true);
            return;
        }
#endif
        if (state.eof && !state.ended && seekPlaybackTo(0.)) {
            if (state.paused) player_->togglePause();
        } else if ((state.eof || state.ended) && !state.error) wiliLeave(view_.cursor);
        else player_->togglePause();
    }

    void wiliVolume(int gain) {
        gain = std::clamp(gain, 0, 100);
        if (player_->setVolume(gain)) {
            if (view_.wili.volume != gain) {
                view_.wili.volume = gain;
                persistSettings(false);
            }
        }
    }

    void wiliControl(wiliui::Control c, const PlaybackStatus& state, std::uint64_t now) {
        using namespace wiliui;
        if (!enabled(view_, c)) return;
        wiliShow(now);
        switch (c) {
            case Control::Back: wiliLeave(); break;
            case Control::Play: wiliPause(); break;
            case Control::Seek:
                view_.wili.controllerScrub = true;
                view_.scrubFraction = wiliui::progress(state.position, state.duration);
                break;
            case Control::Volume: wiliOpen(Modal::WiliVolume, now); break;
            case Control::Quality: wiliOpen(Modal::WiliQuality, now); break;
            case Control::Speed: wiliOpen(Modal::WiliSpeed, now); break;
            case Control::Playlist: wiliOpen(Modal::WiliPlaylist, now); break;
            case Control::Fullscreen:
                view_.fullscreen = !view_.fullscreen;
                player_->setDisplay(view_.quality, view_.fullscreen);
                break;
            case Control::Lock:
                view_.wili.locked = !view_.wili.locked;
                view_.controls = !view_.wili.locked;
                view_.wili.focus = view_.wili.locked ? Control::Lock : Control::Play;
                break;
            case Control::Settings:
                view_.wili.settingsRow = 0;
                wiliOpen(Modal::WiliSettings, now);
                break;
            case Control::Count: break;
        }
    }

    void wiliSetting(int row, const PlaybackStatus& state, std::uint64_t now) {
        using namespace wiliui;
        view_.wili.settingsRow = std::clamp(row, 0, int(SettingsCount) - 1);
        switch (row) {
            case Subtitle: wiliOpen(Modal::WiliSubtitle, now); break;
            case Audio: if (state.audioCount) wiliOpen(Modal::WiliAudio, now); break;
            case Aspect: if (!state.audioOnly) wiliOpen(Modal::WiliAspect, now); break;
            case Mirror:
                if (player_->setMirror(!view_.mirror)) { view_.mirror = !view_.mirror; persistSettings(); }
                break;
            case LowDecode: view_.tuning.lowQualityDecode = !view_.tuning.lowQualityDecode; persistSettings(); break;
            case Hardware: view_.tryHardware = !view_.tryHardware; persistSettings(); break;
            case Cache: wiliOpen(Modal::WiliCache, now); break;
            case AutoHide: view_.keepVideoControls = !view_.keepVideoControls; persistSettings(); break;
            case Diagnostics: openDiagnostics(); break;
        }
    }

    void wiliChoose(int row, const PlaybackStatus& state, std::uint64_t now) {
        using namespace wiliui;
        if (row < 0 || row >= itemCount(view_)) return;
        const auto panel = view_.modal;
        view_.modal = nested(panel) ? Modal::WiliSettings : Modal::None;
        wiliShow(now);
        switch (panel) {
            case Modal::WiliQuality: chooseCloudQuality(row); break;
            case Modal::WiliSpeed: chooseSpeed(row); break;
            case Modal::WiliAspect:
                if (player_->setAspect(static_cast<VideoAspect>(row))) {
                    view_.aspect = static_cast<VideoAspect>(row);
                    persistSettings();
                }
                break;
            case Modal::WiliCache: view_.tuning.cacheChoice = row; persistSettings(); break;
            case Modal::WiliAudio: player_->selectTrack(false, state.audioTracks[row].id); break;
            case Modal::WiliSubtitle:
                player_->selectTrack(true, row ? state.subtitleTracks[row - 1].id : 0);
                break;
            case Modal::WiliPlaylist: {
                const auto target = view_.wili.playlist[row];
                if (target < listing_.entries.size() && listing_.entries[target].id != activeMediaEntry_.id)
                    wiliLeave(target);
                break;
            }
            default: break;
        }
    }

    bool wiliPlayback(std::uint64_t down, TouchAction touch, std::uint64_t now, const PlaybackStatus& state) {
        using namespace wiliui;
        using Touch = TouchCommand;
        constexpr auto up = HidNpadButton_Up | HidNpadButton_StickLUp;
        constexpr auto dn = HidNpadButton_Down | HidNpadButton_StickLDown;
        constexpr auto lt = HidNpadButton_Left | HidNpadButton_StickLLeft;
        constexpr auto rt = HidNpadButton_Right | HidNpadButton_StickLRight;
        const int dy = int(bool(down & dn)) - int(bool(down & up));
        const int dx = int(bool(down & rt)) - int(bool(down & lt));
        auto& hud = view_.wili;
        if (view_.cancelling) {
            if (!state.ended) return false;
            const auto next = nextAudio_;
            nextAudio_.reset();
            leaveVideo();
            if (next && view_.screen == Screen::Files && *next < listing_.entries.size()) {
                select(static_cast<int>(*next));
                const std::string pdirFid = path_.empty() ? "0" : path_.back().id;
                const std::string pdirName = path_.size() <= 1 ? "全部文件" : path_.back().name;
                openMedia(listing_.entries[*next], Screen::Files, pdirFid, pdirName);
            }
            return true;
        }
        if (view_.modal == Modal::PlaybackDiag) return diagnosticInput(down, now, touch);
        if (down & HidNpadButton_Minus) {
            hud.controllerScrub = false;
            openDiagnostics();
            return true;
        }
        if (view_.modal == Modal::WiliSettings) {
            if (down & (HidNpadButton_B | HidNpadButton_Y)) { wiliOpen(Modal::None, now); return true; }
            if (dy) { hud.settingsRow = (hud.settingsRow + dy + SettingsCount) % SettingsCount; return true; }
            if (touch.command == Touch::WiliItem || (down & HidNpadButton_A)) {
                wiliSetting(touch.command == Touch::WiliItem ? touch.value : hud.settingsRow, state, now);
                return true;
            }
            return false;
        }
        if (dropdown(view_.modal)) {
#if defined(QDNX_CLOUD_QUALITY_UI)
            if (canRetryQuality(view_) && ((down & HidNpadButton_X) || touch.command == Touch::WiliRetryQuality)) {
                view_.cloudIssue = {};
                view_.cloudChecking = true;
                return true;
            }
#endif
            if (down & (HidNpadButton_B | HidNpadButton_Y) ||
                (view_.modal == Modal::WiliQuality && (down & HidNpadButton_Plus))) {
                wiliOpen(nested(view_.modal) ? Modal::WiliSettings : Modal::None, now);
                return true;
            }
            focusRow(view_, hud.row);
            if (dy || (down & (HidNpadButton_L | HidNpadButton_R))) {
                focusRow(view_, hud.row + dy + (down & HidNpadButton_L ? -DropdownMaxRows : 0) +
                                             (down & HidNpadButton_R ? DropdownMaxRows : 0));
                return true;
            }
            if (touch.command == Touch::WiliScroll) {
                hud.top = std::clamp(hud.top + touch.value, 0, std::max(0, itemCount(view_) - DropdownMaxRows));
                hud.row = std::clamp(hud.row, hud.top, hud.top + DropdownMaxRows - 1);
                return true;
            }
            if (touch.command == Touch::WiliItem || (down & HidNpadButton_A)) {
                wiliChoose(touch.command == Touch::WiliItem ? touch.value : hud.row, state, now);
                return true;
            }
            return false;
        }
        if (view_.modal == Modal::WiliVolume) {
            if (down & (HidNpadButton_B | HidNpadButton_Y | HidNpadButton_A)) { wiliOpen(Modal::None, now); return true; }
            if (touch.command == Touch::WiliVolume) { wiliVolume(touch.value); return true; }
            if (dx || dy) { wiliVolume(hud.volume + (dx - dy) * 5); return true; }
            return false;
        }
        if (hud.controllerScrub) {
            if (!canSeek(view_) || (down & (HidNpadButton_B | HidNpadButton_Y))) {
                hud.controllerScrub = false;
                view_.scrubFraction.reset();
                wiliShow(now);
                return true;
            }
            if (dx && view_.scrubFraction) {
                view_.scrubFraction = std::clamp(*view_.scrubFraction + dx * 5. / state.duration, 0., 1.);
                return true;
            }
            if (down & HidNpadButton_A) {
                if (view_.scrubFraction) seekPlaybackTo(*view_.scrubFraction);
                view_.scrubFraction.reset();
                hud.controllerScrub = false;
                wiliShow(now);
                return true;
            }
            return false;
        }
        if (down & HidNpadButton_B) { wiliLeave(); return true; }
        if (touch.command == Touch::WiliControl) {
            hud.focusVisible = false;
            wiliControl(static_cast<Control>(touch.value), state, now);
            return true;
        }
        if (hud.locked) {
            if (down & HidNpadButton_A) { wiliControl(Control::Lock, state, now); return true; }
            return false;
        }
        if (touch.command == Touch::Scrub || touch.command == Touch::Seek || touch.command == Touch::ScrubCancel) {
            if (touch.command == Touch::Scrub) view_.scrubFraction = touch.fraction;
            else view_.scrubFraction.reset();
            if (touch.command == Touch::Seek) seekPlaybackTo(touch.fraction);
            wiliShow(now);
            return true;
        }
        if (touch.command == Touch::Controls || (down & HidNpadButton_Y)) {
            view_.controls = !view_.controls;
            hud.focusVisible = false;
            if (view_.controls) wiliShow(now);
            return true;
        }
        if ((down & HidNpadButton_Plus) && playingVideo(view_)) { wiliOpen(Modal::WiliQuality, now); return true; }
        if ((down & HidNpadButton_X) && playingVideo(view_)) {
            wiliShow(now);
            wiliControl(Control::Fullscreen, state, now);
            return true;
        }
        if (down & HidNpadButton_A) {
            const auto c = hud.focusVisible && enabled(view_, hud.focus) ? hud.focus : Control::Play;
            wiliShow(now);
            wiliControl(c, state, now);
            return true;
        }
        if (down & (HidNpadButton_L | HidNpadButton_R)) {
            const int dir = (down & HidNpadButton_R) ? 1 : -1;
            wiliShow(now);
            if (!state.audioOnly) seekPlaybackBy(dir * 10.);
            else {
                const auto found = std::find(hud.playlist.begin(), hud.playlist.end(), view_.cursor);
                if (found != hud.playlist.end()) {
                    const auto i = std::distance(hud.playlist.begin(), found) + dir;
                    if (i >= 0 && i < static_cast<std::ptrdiff_t>(hud.playlist.size())) wiliLeave(hud.playlist[i]);
                }
            }
            return true;
        }
        if (down & (HidNpadButton_ZL | HidNpadButton_ZR)) {
            chooseSpeed(std::clamp(view_.speedChoice + (down & HidNpadButton_ZR ? -1 : 1),
                                   0, static_cast<int>(PlaybackSpeeds.size()) - 1));
            wiliShow(now);
            return true;
        }
        if (dx || dy) {
            const auto from = hud.focusVisible ? hud.focus : Control::Play;
            wiliShow(now);
            hud.focus = from;
            const auto origin = controlBox(from);
            int best = 100000;
            for (int i = 0; i < static_cast<int>(Control::Count); ++i) {
                const auto c = static_cast<Control>(i);
                if (c == from || !enabled(view_, c)) continue;
                const auto box = controlBox(c);
                const int x = box.middle() - origin.middle(), y = box.y + box.h / 2 - (origin.y + origin.h / 2);
                const int primary = dx ? x * dx : y * dy;
                const int cross = std::abs(dx ? y : x);
                if (primary > 0 && primary + 4 * cross < best) { best = primary + 4 * cross; hud.focus = c; }
            }
            hud.focusVisible = true;
            return true;
        }
        if (shouldAutoHide(view_, now, controlsUntil_)) {
            view_.controls = hud.focusVisible = false;
            return true;
        }
        if (!view_.controls && (state.error || state.ended || state.eof)) { wiliShow(now); return true; }
        return false;
    }
#endif

    bool playback(std::uint64_t down, TouchAction touch, std::uint64_t now) {
        const bool showCache = view_.modal == Modal::PlaybackDiag || view_.modal == Modal::PlayerConfig ||
            (view_.modal == Modal::None && (!view_.fullscreen || view_.controls));
        bool changed = player_->pulse(showCache);
        const auto& state = player_->status();
#if defined(QDNX_WILI_OSD)
        if (!view_.wili.firstFrameShown && state.ready() && !wiliui::busy(view_)) {
            view_.wili.firstFrameShown = true;
            wiliShow(now);
            changed = true;
        }
#endif
        const bool music = state.audioOnly;
        if (state.ready()) {
            if (state.sourceHeight > state.sourceWidth && state.sourceWidth > 0) activeVideoPortrait_ = true;
            if (state.duration > 0.) activeVideoDurationSec_ = static_cast<std::uint64_t>(std::llround(state.duration));
            if (playSync_.active()) {
                if (auto rep = playSync_.onFirstFrame(state.position, state.duration, now)) {
                    recordPlayProgressSnapshot(state.position, state.duration, false);
                    sendBehavior(*rep);
                } else if (auto hb = playSync_.onHeartbeat(state.position, state.duration, state.paused, now)) {
                    recordPlayProgressSnapshot(state.position, state.duration, false);
                    flushHistory(false);
                    sendBehavior(*hb);
                }
            }
        }
        view_.video = player_->frame();
        using Touch = TouchCommand;
#if defined(QDNX_HLS)
        if (sourceChange_ && sourceChange_->stopping) {
            if (down & HidNpadButton_B) {
                sourceChange_->cancel = true;
                view_.cancelling = true;
                changed = true;
            }
            if (state.ended) {
                if (sourceChange_->cancel) leaveVideo();
                else launchSourceChange();
                return true;
            }
            return changed;
        }
        changed = maybeLookupQuality(state) || changed;
        if (!music && view_.cloudSource.grade == HlsGrade::Original && state.ready() && state.duration > 0.) {
            originalDuration_ = state.duration;
            bool tooShort = false;
            for (int i = view_.cloudQualities.count; i > 0; --i) {
                const auto option = view_.cloudQualities.at(i);
                if (!hlsFullLength(originalDuration_, option.durationUs)) {
                    view_.cloudQualities.remove(option.grade);
                    tooShort = true;
                    changed = true;
                }
            }
            if (tooShort && !view_.cloudQualities.count)
                view_.cloudIssue = {HlsLookupStep::Timeline, {Error::Restricted}};
            if (view_.optionRow == 1)
                view_.optionIndex = std::min(view_.optionIndex, view_.cloudQualities.options() - 1);
        }
        if (view_.cloudFallbackNotice && state.ready()) {
            if (!fallbackNoticeAt_) fallbackNoticeAt_ = now;
            if (now - fallbackNoticeAt_ >= 4500) { view_.cloudFallbackNotice = false; changed = true; }
        }
#endif
#if defined(QDNX_COMBINED)
        if (view_.modal == Modal::PlayerConfig) return configInput(down, touch, now) || changed;
        if (state.ended && (state.error.kind == Error::VideoPixels || state.error.kind == Error::VideoOutput ||
                           state.error.kind == Error::VideoFirstFrame) &&
            !view_.cancelling &&
            view_.modal == Modal::None && !(down & (HidNpadButton_B | HidNpadButton_Y | HidNpadButton_Minus)) &&
            !activeMediaEntry_.id.empty()) {
            const auto first = player_->report();
            const bool larger = shouldTryLargeVideo(decodeAttempt_, state.ready(), first);
            if (larger || shouldRetrySoftware(decodeAttempt_, state.ready(), first)) {
#if defined(QDNX_HLS)
                return beginSourceChange(view_.cloudSource, false,
                                         larger ? VideoDecoder::LargeHardware : VideoDecoder::SafeSoftware);
#else
                view_.playback = nullptr;
                view_.video = {};
                view_.scrubFraction.reset();
                player_.reset();
                view_.screen = mediaReturnScreen_;
                view_.fullscreen = false;
                view_.controls = true;
                decodeAttempt_ = larger ? VideoDecoder::LargeHardware : VideoDecoder::SafeSoftware;
                playbackRequest_ = {first.mode, clockUs(), std::make_shared<PlaybackIo>()};
                if (start({Task::Video, {}, 1, activeMediaEntry_, {}, playbackRequest_}))
                    view_.modal = Modal::MediaOpening;
                else finishPreparation(first.failure, first);
                return true;
#endif
            }
        }
#endif
#if defined(QDNX_HLS)
        if (view_.cloudSource.grade != HlsGrade::Original && state.ended && state.error &&
            state.error.kind != Error::Expired && state.error.kind != Error::Cancelled && !view_.cancelling &&
            !(down & (HidNpadButton_B | HidNpadButton_Minus))) {
            view_.cloudQualities.remove(view_.cloudSource.grade);
            view_.cloudIssue = {HlsLookupStep::Switch, state.error};
            return beginSourceChange({}, true);
        }
#endif
#if defined(QDNX_WILI_OSD)
        return wiliPlayback(down, touch, now, state) || changed;
#else
        if (view_.modal == Modal::PlaybackDiag) return diagnosticInput(down, now, touch) || changed;
        if ((down & HidNpadButton_Minus) && !view_.cancelling) {
            openDiagnostics();
            return true;
        }
        if (view_.modal == Modal::VideoOptions) {
            if (down & (HidNpadButton_B | HidNpadButton_Y)) {
                view_.modal = Modal::None;
                controlsUntil_ = now + 4000;
                return true;
            }
#if defined(QDNX_COMBINED)
            if ((down & HidNpadButton_L) || touch.command == Touch::PlayerConfig) {
                openConfig();
                return true;
            }
            const auto apply = [&](int row, int index) {
                switch (row) {
                    case 0: chooseSpeed(index); break;
#if defined(QDNX_HLS)
                    case 1: chooseCloudQuality(index); break;
#else
                    case 1: chooseQuality(index); break;
#endif
                    case 2:
                        if (index == 5) {
                            if (player_->setMirror(!view_.mirror)) { view_.mirror = !view_.mirror; persistSettings(); }
                        } else if (player_->setAspect(static_cast<VideoAspect>(index))) {
                            view_.aspect = static_cast<VideoAspect>(index);
                            persistSettings();
                        }
                        break;
                    case 3: player_->stepTrack(index == 1, 1); break;
                    case 4: view_.tryHardware = index == 0; persistSettings(); break;
                }
            };
            constexpr Touch rows[]{Touch::Speed, Touch::Quality, Touch::Aspect, Touch::Track, Touch::Decoder};
#if defined(QDNX_HLS)
            const int maxIndex[]{5, view_.cloudQualities.options() - 1, 5, 1, 1};
#elif defined(QDNX_DEKO3D)
            constexpr int maxIndex[]{5, 0, 5, 1, 1};
#else
            constexpr int maxIndex[]{5, 2, 5, 1, 1};
#endif
            for (int i = 0; i < 5; ++i) {
                if (touch.command != rows[i] || touch.value < 0 || touch.value > maxIndex[i]) continue;
                view_.optionRow = i;
                view_.optionIndex = touch.value;
                apply(i, touch.value);
                return true;
            }
            const auto vertical = (down & (HidNpadButton_Down | HidNpadButton_StickLDown) ? 1 : 0) -
                                  (down & (HidNpadButton_Up | HidNpadButton_StickLUp) ? 1 : 0);
            if (vertical) {
                view_.optionRow = (view_.optionRow + vertical + 5) % 5;
#if defined(QDNX_DEKO3D) && !defined(QDNX_HLS)
                if (view_.optionRow == 1) view_.optionRow += vertical;
#endif
#if defined(QDNX_HLS)
                const auto qualityIndex = view_.cloudQualities.indexOf(view_.cloudSource.grade);
#else
                const auto qualityIndex = static_cast<int>(view_.quality);
#endif
                const int selected[]{view_.speedChoice, qualityIndex, static_cast<int>(view_.aspect),
                                     0, view_.tryHardware ? 0 : 1};
                view_.optionIndex = selected[view_.optionRow];
                changed = true;
            }
            const auto shift = (down & (HidNpadButton_Right | HidNpadButton_StickLRight) ? 1 : 0) -
                               (down & (HidNpadButton_Left | HidNpadButton_StickLLeft) ? 1 : 0);
            if (shift) {
                view_.optionIndex = std::clamp(view_.optionIndex + shift, 0, maxIndex[view_.optionRow]);
                changed = true;
            }
            if (down & HidNpadButton_A) {
                apply(view_.optionRow, view_.optionIndex);
                changed = true;
            }
#else
            if (touch.command == Touch::Speed || touch.command == Touch::Quality) {
                view_.optionRow = touch.command == Touch::Speed ? 0 : 1;
                view_.optionIndex = touch.value;
                if (view_.optionRow == 0) chooseSpeed(touch.value);
                else chooseQuality(touch.value);
                return true;
            }
            if (down & (HidNpadButton_Up | HidNpadButton_Down | HidNpadButton_StickLUp | HidNpadButton_StickLDown)) {
                view_.optionRow ^= 1;
                view_.optionIndex = view_.optionRow ? static_cast<int>(view_.quality) : view_.speedChoice;
                changed = true;
            }
            const auto shift = (down & (HidNpadButton_Right | HidNpadButton_StickLRight) ? 1 : 0) -
                               (down & (HidNpadButton_Left | HidNpadButton_StickLLeft) ? 1 : 0);
            if (shift) {
                view_.optionIndex = std::clamp(view_.optionIndex + shift, 0, view_.optionRow ? 2 : 5);
                changed = true;
            }
            if (down & HidNpadButton_A) {
                if (view_.optionRow) chooseQuality(view_.optionIndex);
                else chooseSpeed(view_.optionIndex);
                changed = true;
            }
#endif
            return changed;
        }
        if (view_.cancelling) {
            if (state.ended) {
                const auto next = nextAudio_;
                nextAudio_.reset();
                leaveVideo();
                if (next && view_.screen == Screen::Files && *next < listing_.entries.size()) {
                    select(static_cast<int>(*next));
                    openMedia(listing_.entries[*next]);
                }
                return true;
            }
            return changed;
        }
        if (touch.command == Touch::Scrub) {
            const bool moved = view_.scrubFraction != touch.fraction;
            view_.scrubFraction = touch.fraction;
            view_.controls = true;
            controlsUntil_ = now + 4000;
            return changed || moved;
        }
        if (touch.command == Touch::ScrubCancel || touch.command == Touch::Seek) {
            changed = view_.scrubFraction.has_value() || changed;
            view_.scrubFraction.reset();
        }
        if (!music && ((down & HidNpadButton_X) || ((down & HidNpadButton_B) && view_.fullscreen))) {
            view_.scrubFraction.reset();
            view_.fullscreen = !view_.fullscreen;
            view_.controls = true;
            controlsUntil_ = now + 4000;
            player_->setDisplay(view_.quality, view_.fullscreen);
            return true;
        }
        if (down & HidNpadButton_B) {
            exitPressed_ = clockUs();
            if (state.ended) leaveVideo();
            else {
                player_->requestStop();
                view_.cancelling = true;
            }
            return true;
        }
        if (music && (down & (HidNpadButton_L | HidNpadButton_R))) {
            const int step = down & HidNpadButton_L ? -1 : 1;
            for (int i = static_cast<int>(view_.cursor) + step; i >= 0 && i < static_cast<int>(listing_.entries.size()); i += step) {
                if (previewKind(listing_.entries[static_cast<std::size_t>(i)]) != PreviewKind::Audio) continue;
                nextAudio_ = static_cast<std::size_t>(i);
                exitPressed_ = clockUs();
                player_->requestStop();
                view_.cancelling = true;
                return true;
            }
            return changed;
        }
        if (!music && (down & HidNpadButton_Y)) {
            view_.scrubFraction.reset();
            view_.modal = Modal::VideoOptions;
            view_.optionRow = 0;
            view_.optionIndex = view_.speedChoice;
            view_.controls = true;
            return true;
        }
        if (touch.command == Touch::Controls) {
#if defined(QDNX_WILI_SETTINGS)
            if (view_.keepVideoControls && view_.fullscreen) return changed;
#endif
            view_.controls = !view_.controls;
            controlsUntil_ = view_.controls ? now + 4000 : 0;
            return true;
        }
        if (down & HidNpadButton_A) changed = player_->togglePause() || changed;
        constexpr auto left = HidNpadButton_Left | HidNpadButton_StickLLeft;
        constexpr auto right = HidNpadButton_Right | HidNpadButton_StickLRight;
        const double seek = (down & left ? -10. : 0.) + (down & right ? 10. : 0.) +
                            (down & HidNpadButton_L ? -60. : 0.) + (down & HidNpadButton_R ? 60. : 0.);
        if (seek != 0.) changed = seekPlaybackBy(seek) || changed;
        if (touch.command == Touch::Seek) changed = seekPlaybackTo(touch.fraction) || changed;
        const auto speedStep = (down & HidNpadButton_ZR ? 1 : 0) - (down & HidNpadButton_ZL ? 1 : 0);
        if (speedStep) {
            chooseSpeed(std::clamp(view_.speedChoice + speedStep, 0, 5));
            changed = true;
        }
        if (down || touch.command == Touch::Seek) controlsUntil_ = now + 4000;
        const bool controls = !view_.fullscreen || state.paused || state.error || state.ended || now < controlsUntil_
#if defined(QDNX_WILI_SETTINGS)
            || view_.keepVideoControls
#endif
            ;
        if (view_.controls != controls) { view_.controls = controls; changed = true; }
        return changed;
#endif
    }

    void notice(std::string value, bool success = false) {
        view_.notice = std::move(value);
        view_.success = success;
    }

    bool start(Job job) {
        job.sort = view_.fileSort;
#if defined(QDNX_HLS)
        if (job.type == Task::Video) preparationTimedOut_ = false;
#endif
        notice({});
        const auto type = job.type;
        if (const auto problem = worker_.start(std::move(job))) { notice(explain(problem)); return false; }
        active_ = type;
        view_.liveSpeedBytes = 0;
        saveSpeedAt_ = saveSpeedDone_ = 0;
        if (type == Task::Preview) { view_.previewLoad = worker_.previewLoad(); nextProgress_ = 0; }
        if (type == Task::Video || type == Task::Save) nextProgress_ = 0;
        view_.busyLabel = type == Task::Restore ? "正在验证已保存的登录…" :
                          type == Task::Remember ? "正在加密保存登录…" :
                          type == Task::Profile ? "正在读取个人信息…" :
                          type == Task::Recent ? "正在同步最近记录与封面…" :
                          type == Task::ClearRecentVideos ? "正在清空最近播放…" :
                          type == Task::RemoveRecentItem ? "正在移除最近记录…" : "";
        view_.working = true;
        view_.cancelling = false;
        return true;
    }

    void applyFileSort(SortField field, bool toggleIfSame) {
        if (view_.fileSort.field == field) {
            if (toggleIfSame) {
                view_.fileSort.order = view_.fileSort.order == SortOrder::Desc ? SortOrder::Asc : SortOrder::Desc;
            }
        } else {
            view_.fileSort.field = field;
            view_.fileSort.order = defaultSortOrder(field);
        }
        view_.sortFocus = static_cast<int>(view_.fileSort.field);
        view_.modal = Modal::None;
        persistSettings();
        if (!path_.empty()) {
            auto goal = path_;
            goal.back().page = 1;
            goal.back().cursor = 0;
            load(std::move(goal));
        }
    }

    void flipFileSort(SortField field) {
        view_.fileSort.field = field;
        view_.fileSort.order = view_.fileSort.order == SortOrder::Desc ? SortOrder::Asc : SortOrder::Desc;
        view_.sortFocus = static_cast<int>(view_.fileSort.field);
        view_.modal = Modal::None;
        persistSettings();
        if (!path_.empty()) {
            auto goal = path_;
            goal.back().page = 1;
            goal.back().cursor = 0;
            load(std::move(goal));
        }
    }

    void load(std::vector<Location> goal) {
        const auto& dir = goal.back();
        if (start({Task::List, dir.id, dir.page, {}})) target_ = std::move(goal);
    }

    void install(Page page, std::vector<Location> path) {
        path_ = std::move(path);
        listing_ = std::move(page);
        auto& here = path_.back();
        here.cursor = listing_.entries.empty() ? 0 : std::min(here.cursor, listing_.entries.size() - 1);
        view_.screen = Screen::Files;
        view_.browserFocus = BrowserFocus::Content;
        view_.page = &listing_;
        view_.folder = path_.size() == 1 ? "全部文件" : here.name;
        view_.depth = path_.size();
        view_.cursor = here.cursor;
        view_.top = here.cursor >= Visible ? here.cursor - Visible + 1 : 0;
        view_.breadcrumb = "我的网盘";
        if (path_.size() > 2) view_.breadcrumb += "  /  " + path_[path_.size() - 2].name;
        if (path_.size() > 1) view_.breadcrumb += "  /  " + here.name;
    }

    void reset(std::string alert, bool discard, bool success = false) {
#if defined(QDNX_HLS)
        clearQualityLookup();
#endif
        behaviorSync_.stop();
        coverLoader_.cancel();
        ++coverGeneration_;
        forget(bgSession_);
        flushHistory(true);
        history_.clearMemory();
        recent_ = {};
        recentLoadedOnce_ = false;
        recentDirty_ = true;
        recentAutoRefreshedCovers_ = false;
        playSync_.reset({}, false, 0);
        activeMediaEntry_ = {};
        mediaReturnScreen_ = Screen::Files;
        view_.recent = nullptr;
        view_.recentLoadingCovers = false;
        view_.recentArea = RecentArea::Videos;
        view_.recentVideoCursor = view_.recentVideoTop = 0;
        view_.recentOpenCursor = view_.recentOpenTop = 0;
        if (!worker_.logout(discard)) {
            alert = "本次会话已退出，但未能清除 SD 卡登录记录";
            success = false;
        }
        view_.vaultPresent = hasVault();
        view_.screen = Screen::Welcome;
        view_.browserFocus = BrowserFocus::Content;
        view_.modal = Modal::None;
        view_.qr = {};
        view_.page = nullptr;
        view_.profile = nullptr;
        view_.folder.clear();
        view_.breadcrumb.clear();
        path_.clear();
        target_.clear();
        listing_ = {};
        profile_ = {};
        view_.report = {};
        view_.reportAvailable = false;
#if defined(QDNX_SPEED_DIAG)
        view_.network = {};
        networkBack_ = Modal::None;
#endif
        view_.scrubFraction.reset();
        exitPressed_.reset();
        playbackRequest_ = {};
        notice(std::move(alert), success);
    }

    void completed(Completed result) {
        const auto task = active_;
        active_ = Task::None;
        view_.working = view_.cancelling = false;
        view_.previewLoad = {};
        view_.busyLabel.clear();
        view_.qr = {};
        view_.modal = Modal::None;
        if (!result.bgSession.empty()) {
            forget(bgSession_);
            bgSession_ = std::move(result.bgSession);
        }
#if defined(QDNX_SPEED_DIAG)
        if (task == Task::SpeedTest) {
            view_.modal = Modal::NetworkDiag;
#if defined(QDNX_RANGE_DIAG)
            view_.network.target = 0;
            view_.network.comparison = result.rangeComparison;
            view_.network.message = result.error ? explain(result.error) : std::string{};
#else
            view_.network.test = result.error ? netdiag::Sample{} : result.speedSample;
            view_.network.message = result.error ? explain(result.error) : std::string{};
#endif
            return;
        }
#endif
#if defined(QDNX_HLS)
        if (task == Task::Video && result.error && sourceChange_) {
            if (fallBackToOriginal(result.error)) return;
            finishSourceChangeFailure();
        }
#endif
        if (result.error) {
            if (task == Task::Video) {
                finishPreparation(result.error);
#if defined(QDNX_WILI_OSD)
                wiliui::returnToFiles(view_, mediaReturnScreen_);
#endif
            }
            const auto message = result.error.kind == Error::Cancelled ? explain(result.error) :
                std::string(result.action) + explain(result.error);
            if (task == Task::SignIn || result.error.kind == Error::Expired)
                reset(message, task != Task::SignIn);
            else if (task == Task::Restore && view_.automaticLogin)
                notice(message + "；登录记录已保留");
            else if (task == Task::Preview && view_.screen == Screen::Preview) view_.previewNotice = message;
            else notice(task == Task::Video && result.error.kind != Error::Cancelled ?
                        message + FileDiagnosticHint : message);
        } else if (task == Task::SignIn || task == Task::Restore) {
            install(std::move(result.page), {{"0", "我的文件", 1, 0}});
            reloadHistoryForAccount(profile_.accountTag);
            recentDirty_ = true;
            recentLoadedOnce_ = false;
            view_.vaultPresent = hasVault();
            if (view_.automaticLogin) {
                if (result.automaticSaveError) notice("已登录，但未能更新 SD 卡登录记录");
                else notice(task == Task::Restore ? "已自动恢复登录" : "登录成功，已自动保存", true);
            } else {
                notice(task == Task::Restore ? "已恢复登录" : "登录成功", true);
                if (task == Task::SignIn && !view_.vaultPresent) view_.modal = Modal::Remember;
            }
        } else if (task == Task::Remember) {
            view_.vaultPresent = hasVault();
            if (result.vaultBackupLeft) notice("已保存新记录，但 SD 卡上的旧备份未能删除");
            else notice("已保存加密记录，下次打开可用本机密码解锁", true);
        } else if (task == Task::Profile) {
            profile_ = std::move(result.profile);
            view_.profile = &profile_;
            if (!profile_.accountTag.empty()) reloadHistoryForAccount(profile_.accountTag);
        } else if (task == Task::List) install(std::move(result.page), std::move(target_));
        else if (task == Task::Recent) {
            auto preservedCovers = std::move(recent_.covers);
            const bool cloudOk = result.recentVideosOk || result.recentOpenedOk;
            recent_ = history_.mergeFeed(
                result.recentVideosOk ? &result.recentVideos : nullptr,
                result.recentOpenedOk ? &result.recentOpened : nullptr,
                result.recentQueriedFids.empty() ? nullptr : &result.recentRefreshed,
                result.recentQueriedFids,
                result.recentEpochMs ? result.recentEpochMs : wallEpochMs(),
                cloudOk);
            // Retain already decoded covers for still-present items whose cover URL has not changed.
            for (auto& cov : preservedCovers) {
                const bool needed = std::any_of(recent_.videos.begin(), recent_.videos.end(), [&](const RecentVideoItem& v) {
                    return v.entry.id == cov.fid && !v.deleted;
                });
                if (needed) recent_.covers.push_back(std::move(cov));
            }
            ++recent_.generation;
            recentLoadedOnce_ = true;
            recentDirty_ = false;
            if (!cloudOk) recent_.syncNotice = "云端最近接口暂不可用，已展示本机缓存记录";
            view_.recent = &recent_;
            clampRecentCursors();
            startCoverFetch();
        } else if (task == Task::ClearRecentVideos) {
            const auto ts = result.recentEpochMs ? result.recentEpochMs : wallEpochMs();
            history_.clearVideos(ts);
            historyDirty_ = true;
            flushHistory(true);
            coverLoader_.cancel();
            ++coverGeneration_;
            view_.recentLoadingCovers = false;
            recent_.videos.clear();
            recent_.covers.clear();
            recentDirty_ = false;
            clampRecentCursors();
            notice("已清空最近播放记录", true);
        } else if (task == Task::RemoveRecentItem) {
            if (view_.recentOpenCursor < recent_.opened.size()) {
                const auto& cur = recent_.opened[view_.recentOpenCursor];
                if (result.recordId.empty() || cur.recordId == result.recordId) {
                    recent_.opened.erase(recent_.opened.begin() + static_cast<std::ptrdiff_t>(view_.recentOpenCursor));
                } else {
                    recent_.opened.erase(std::remove_if(recent_.opened.begin(), recent_.opened.end(),
                        [&](const RecentOpenItem& item) { return item.recordId == result.recordId; }),
                        recent_.opened.end());
                }
            }
            clampRecentCursors();
            notice("已移除最近打开记录", true);
        } else if (task == Task::Save) {
#if defined(QDNX_SAVE_TIMING)
            view_.network.lastSave = result.saveTiming.total;
            view_.network.lastSaveTiming = result.saveTiming;
#elif defined(QDNX_SPEED_DIAG)
            view_.network.lastSave = result.speedSample;
#endif
            notice("已保存到 SD 卡： " + result.saved, true);
        }
        else if (task == Task::Preview) {
            if (result.preview.kind == PreviewKind::Pdf) {
                ++view_.pdfRevision;
                view_.pdfCamera.x = view_.pdfCamera.y = 0;
                nextPdfPan_ = 0;
            }
            if (view_.screen == Screen::Preview && preview_.kind == PreviewKind::Text) {
                if (result.preview.text.offset > preview_.text.offset) textHistory_.push_back(preview_.text.offset);
                else if (!textHistory_.empty()) textHistory_.pop_back();
            }
            view_.textPage = textHistory_.size() + 1;
            view_.textPrev = !textHistory_.empty();
            view_.previewNotice.clear();
            preview_ = std::move(result.preview);
            view_.preview = &preview_;
            view_.textTop = 0;
            scrollDirection_ = 0;
            view_.screen = Screen::Preview;
        } else if (task == Task::Video) {
            if (result.hasParentPage) {
                std::size_t foundIdx = 0;
                for (std::size_t i = 0; i < result.page.entries.size(); ++i) {
                    if (result.page.entries[i].id == activeMediaEntry_.id) {
                        foundIdx = i;
                        const std::string savedThumb = activeMediaEntry_.thumbnail;
                        activeMediaEntry_ = result.page.entries[i];
                        if (activeMediaEntry_.thumbnail.empty()) activeMediaEntry_.thumbnail = savedThumb;
                        break;
                    }
                }
                std::vector<Location> newPath;
                if (result.parentDirFid == "0") {
                    newPath.push_back({"0", "我的文件", result.page.number, foundIdx});
                } else {
                    newPath.push_back({"0", "我的文件", 1, 0});
                    newPath.push_back({result.parentDirFid, result.parentDirName, result.page.number, foundIdx});
                }
                install(std::move(result.page), std::move(newPath));
                mediaReturnScreen_ = Screen::Files;
                activeMediaPdirFid_ = result.parentDirFid;
                activeMediaPdirName_ = result.parentDirFid == "0" ? "全部文件" : result.parentDirName;
#if defined(QDNX_WILI_OSD)
                view_.wili.playlist.clear();
                for (std::size_t i = 0; i < listing_.entries.size(); ++i) {
                    if (previewKind(listing_.entries[i]) == view_.mediaKind)
                        view_.wili.playlist.push_back(i);
                }
#endif
            }
            auto player = std::make_unique<Player>(client_);
#if defined(QDNX_HLS)
            const bool switched = sourceChange_.has_value();
            const PlaybackStart initial = switched ? sourceChange_->start : PlaybackStart{initialResumeSec_, 1., false};
            const auto selected = result.video.hls ? result.video.hls->quality : HlsQuality{};
            if (const auto problem = player->start(std::move(result.video), decodeAttempt_, attemptTuning_, initial)) {
                const auto report = player->report();
                player.reset();
                if (switched) {
                    if (fallBackToOriginal(problem)) return;
                    finishSourceChangeFailure();
                }
                finishPreparation(problem, report);
#if defined(QDNX_WILI_OSD)
                wiliui::returnToFiles(view_, mediaReturnScreen_);
#endif
                notice("播放失败：" + explain(problem) + FileDiagnosticHint);
                return;
            }
            sourceStart_ = initial;
            if (result.cloudAccess) {
                result.cloudAccess->generation = qualityGeneration_;
                currentQualityLookup_ = std::move(result.cloudAccess);
                view_.cloudCanRetry = true;
                view_.cloudChecking = true;
            }
            view_.cloudSource = selected;
            view_.cloudFallbackNotice = switched && sourceChange_->fallback;
            view_.cloudSwitching = false;
            fallbackNoticeAt_ = 0;
            sourceChange_.reset();
#else
#if defined(QDNX_COMBINED)
            if (const auto problem = player->start(std::move(result.video), decodeAttempt_, attemptTuning_,
                                                   PlaybackStart{initialResumeSec_, 1., false})) {
#else
            if (const auto problem = player->start(std::move(result.video), view_.tryHardware)) {
#endif
                finishPreparation(problem, player->report());
#if defined(QDNX_WILI_OSD)
                wiliui::returnToFiles(view_, mediaReturnScreen_);
#endif
                notice("播放失败：" + explain(problem) + FileDiagnosticHint);
                return;
            }
#endif
            initialResumeSec_ = 0.;
            player_ = std::move(player);
#ifdef QDNX_USB_LIVE
            ++usbSession_; nextUsb_=0;
#endif
            playbackRequest_ = {};
            view_.reportAvailable = false;
            view_.scrubFraction.reset();
            view_.playback = &player_->status();
            view_.video = {};
            view_.controls = true;
#if defined(QDNX_HLS)
            if (!switched)
#endif
            {
#if defined(QDNX_WILI_OSD)
                view_.fullscreen = true;
#else
                view_.fullscreen = false;
#endif
                view_.speedChoice = DefaultSpeedChoice;
            }
#if defined(QDNX_WILI_OSD)
            wiliShow(millis());
            view_.wili.firstFrameShown = false;
            if (view_.wili.volume != 100) player_->setVolume(view_.wili.volume);
#else
            controlsUntil_ = millis() + 4000;
#endif
            player_->setDisplay(view_.quality, view_.fullscreen);
#if defined(QDNX_COMBINED)
            if (view_.aspect != VideoAspect::Fit) player_->setAspect(view_.aspect);
            if (view_.mirror) player_->setMirror(true);
#endif
            view_.screen = Screen::Video;
        }
    }
};

#if !defined(QDNX_BOREALIS)
void present(Framebuffer& fb, const std::vector<std::uint32_t>& canvas) {
    u32 stride = 0;
    auto* dest = static_cast<std::uint8_t*>(framebufferBegin(&fb, &stride));
    const auto row = Width * sizeof(canvas[0]);
    for (int y = 0; y < Height; ++y)
        std::memcpy(dest + static_cast<std::size_t>(y) * stride, canvas.data() + y * Width, row);
    framebufferEnd(&fb);
}
#endif

int fallback() {
    consoleInit(nullptr);
    std::puts("QuarkDriveNX: shared font or display not available.\n"
              "Open again from hbmenu. Press + to exit.");
    PadState pad{};
    padInitializeDefault(&pad);
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(nullptr);
        svcSleepThread(16'000'000);
    }
    consoleExit(nullptr);
    return 1;
}

}

int main() {
#if !defined(QDNX_BOREALIS)
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    hidInitializeTouchScreen();
    PadState pad{};
    padInitializeAny(&pad);
#endif
    const bool pl = R_SUCCEEDED(plInitialize(PlServiceType_User));
    PlFontData standard{}, chinese{};
    if (pl) {
        plGetSharedFontByType(&standard, PlSharedFontType_Standard);
        plGetSharedFontByType(&chinese, PlSharedFontType_ChineseSimplified);
    }
    const bool sysChineseOk = pl && ttfHasChineseGlyphs(chinese.address, chinese.size);
    const bool sysStandardOk = pl && standard.address && standard.size >= 64;
    std::vector<std::uint8_t> bundledFont;
    if (!sysChineseOk || !sysStandardOk) {
        std::ifstream fontFile(BundledChineseFontPath, std::ios::binary | std::ios::ate);
        if (fontFile) {
            const auto len = fontFile.tellg();
            if (len > 64 && len < 64 * 1024 * 1024) {
                bundledFont.resize(static_cast<std::size_t>(len));
                fontFile.seekg(0, std::ios::beg);
                if (!fontFile.read(reinterpret_cast<char*>(bundledFont.data()), len))
                    bundledFont.clear();
            }
        }
    }
    const void* latinPtr = sysStandardOk ? standard.address : (bundledFont.empty() ? nullptr : bundledFont.data());
    const std::size_t latinSz = sysStandardOk ? standard.size : bundledFont.size();
    const void* cjkPtr = sysChineseOk ? chinese.address : (bundledFont.empty() ? nullptr : bundledFont.data());
    const std::size_t cjkSz = sysChineseOk ? chinese.size : bundledFont.size();
    Renderer renderer;
    if (!renderer.fonts(latinPtr, latinSz, cjkPtr, cjkSz)) {
        if (pl) plExit();
        return fallback();
    }
#if !defined(QDNX_BOREALIS)
    Framebuffer fb{};
    if (R_FAILED(framebufferCreate(&fb, nwindowGetDefault(), Width, Height, PIXEL_FORMAT_RGBA_8888, 2))) {
        plExit();
        return 1;
    }
    if (R_FAILED(framebufferMakeLinear(&fb))) {
        framebufferClose(&fb);
        plExit();
        return 1;
    }
#endif

    int result = 0;
#if defined(QDNX_BOREALIS)
    // This upstream wrapper runs before main and owns socketExit in userAppExit.
    // Reuse its registered device, or try the legacy configuration once if it failed.
    const Result socketResult = reuseOrInitializeSockets(
        [] { return FindDevice("soc:") != -1; }, socketInitializeDefault);
#else
    const Result socketResult = socketInitializeDefault();
#endif
    const auto curlResult = R_SUCCEEDED(socketResult) ? curl_global_init(CURL_GLOBAL_DEFAULT) : CURLE_FAILED_INIT;
    const bool curlReady = curlResult == CURLE_OK;
    Problem startup;
    if (R_FAILED(socketResult)) startup = {Error::SocketStartup, 0, socketResult};
    else if (!curlReady) startup = {Error::HttpStartup, 0, curlResult};
    {
        CurlHttp http;
        if (!startup && !http.init()) startup = {Error::HttpStartup};
        Client client(http, nonce);
        Worker worker(client);
        App app(worker, client, startup);
#if defined(QDNX_BOREALIS)
#ifdef QDNX_USB_LIVE
        usbtrace::start();
#endif
        result = runBorealis(renderer, {
            [&]() -> const View& { return app.view(); },
            [&](std::uint64_t down, std::uint64_t held, std::uint64_t now, TouchAction input) {
#ifdef QDNX_USB_LIVE
                app.usbSample(now);
#endif
                return app.tick(down, held, now, input);
            },
            [&](Tick at, Tick compose, Tick submit) { app.presented(at, compose, submit); },
            [&]() { app.closePlayer(); }
#if defined(QDNX_DEKO3D)
            , [&](float) { return app.drawDeko(); }
#elif defined(QDNX_WILI_OPENGL)
            , [&](float scale) { return app.drawGl(scale); }
#endif
        });
#ifdef QDNX_USB_LIVE
        usbtrace::stop();
#endif
#else
        TouchInput touch;
        bool initial = true;
        while (appletMainLoop()) {
            padUpdate(&pad);
            const auto down = padGetButtonsDown(&pad);
            HidTouchScreenState state{};
            unsigned fingers = 0;
            Point point;
            if (hidGetTouchScreenStates(&state, 1) && state.count > 0) {
                fingers = static_cast<unsigned>(state.count);
                point = {static_cast<int>(state.touches[0].x), static_cast<int>(state.touches[0].y)};
            }
            const auto gesture = touch.update(app.view(), fingers, point);
            if (app.tick(down, padGetButtons(&pad), millis(), gesture) || initial) {
                if (app.view().exitRequested) break;
                if (app.view().screen == Screen::Video) {
                    const auto began = clockUs();
                    const auto& frame = renderer.draw(app.view());
                    const auto composed = clockUs();
                    present(fb, frame);
                    const auto submitted = clockUs();
                    app.presented(submitted, composed - began, submitted - composed);
                } else present(fb, renderer.draw(app.view()));
                initial = false;
            }
            svcSleepThread(12'000'000);
        }
#endif
    }
    if (curlReady) curl_global_cleanup();
#if !defined(QDNX_BOREALIS)
    if (R_SUCCEEDED(socketResult)) socketExit();
    framebufferClose(&fb);
#endif
    if (pl) plExit();
    return result;
}
