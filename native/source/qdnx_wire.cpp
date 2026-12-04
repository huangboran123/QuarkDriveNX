#include "qdnx_wire.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <limits>

#include "util.hpp"
#if defined(QDNX_HLS)
#include "qdnx_hls.hpp"
#endif
#define JSON_NOEXCEPTION
#include "nlohmann/json.hpp"

namespace qdnx {
namespace {

using Json = nlohmann::json;
constexpr int CasOk = 2'000'000;
constexpr int CasWaiting = 50'004'001;
constexpr int CasExpired = 50'004'002;
constexpr std::string_view Scan = "https://su.quark.cn/4_eMHBJ";
constexpr std::string_view DownloadApiPath = "/1/clouddrive/file/download";
#if defined(QDNX_PC_DOWNLOAD)
constexpr std::string_view DownloadApiHost = "drive-pc.quark.cn";
#else
constexpr std::string_view DownloadApiHost = "drive.quark.cn";
#endif
const Json Null;

bool digit(char c) { return c >= '0' && c <= '9'; }
bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool alnum(char c) { return digit(c) || letter(c); }
char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 'a' - 'A') : c; }
bool starts(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }
bool suffix(std::string_view s, std::string_view base) {
    return s == base || (s.size() > base.size() + 1 && s[s.size() - base.size() - 1] == '.' &&
                         s.substr(s.size() - base.size()) == base);
}

std::string_view pathOf(std::string_view url) {
    const auto p = url.find_first_of("/?", 8);
    if (p == std::string_view::npos || url[p] != '/') return "/";
    const auto q = url.find('?', p);
    return url.substr(p, q == std::string_view::npos ? q : q - p);
}

// Limit nesting as well as HTTP body size; these endpoints have shallow envelopes.
Json parse(std::string_view text) {
    unsigned depth = 0;
    bool inString = false, slash = false;
    for (const char ch : text) {
        if (inString) {
            if (slash) slash = false;
            else if (ch == '\\') slash = true;
            else if (ch == '"') inString = false;
        } else if (ch == '"') inString = true;
        else if (ch == '[' || ch == '{') { if (++depth > 32) return {}; }
        else if (ch == ']' || ch == '}') { if (depth == 0) return {}; --depth; }
    }
    return Json::parse(text.begin(), text.end(), nullptr, false);
}

const Json& key(const Json& obj, const char* k) {
    if (!obj.is_object()) return Null;
    const auto it = obj.find(k);
    return it == obj.end() ? Null : *it;
}

std::string string(const Json& field, std::size_t limit) {
    if (!field.is_string()) return {};
    const auto& s = field.get_ref<const std::string&>();
    if (s.size() > limit || s.find('\0') != std::string::npos) return {};
    return s;
}

std::optional<std::int64_t> signedNumber(const Json& field) {
    if (field.is_number_unsigned()) {
        auto n = field.get<std::uint64_t>();
        if (n > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))
            return std::nullopt;
        return static_cast<std::int64_t>(n);
    }
    if (field.is_number_integer()) return field.get<std::int64_t>();
    return std::nullopt;
}

std::optional<std::uint64_t> magnitude(const Json& field) {
    if (field.is_string()) return number(field.get_ref<const std::string&>());
    if (field.is_number_unsigned()) return field.get<std::uint64_t>();
    const auto n = signedNumber(field);
    if (n && *n >= 0) return static_cast<std::uint64_t>(*n);
    return std::nullopt;
}

bool boolean(const Json& field) { return field.is_boolean() && field.get<bool>(); }

std::string challengeField(const Json& obj, const char* field) {
    auto value = string(key(key(key(obj, "data"), "members"), field), 512);
    if (!std::all_of(value.begin(), value.end(), [](unsigned char c) { return c > 32 && c < 127; }))
        return {};
    return value;
}

Problem checkDrive(const Json& obj) {
    if (!obj.is_object()) return {Error::Format};
    const auto code = signedNumber(key(obj, "code"));
    const auto status = signedNumber(key(obj, "status"));
    if (status == 401 || code == 401) return {Error::Expired, 0, code.value_or(401)};
    if (status == 403 || status == 429 || code == 403 || code == 429)
        return {Error::Restricted, 0, code.value_or(status.value_or(0))};
    if ((status && *status >= 400) || (code && *code != 0))
        return {Error::Service, 0, code && *code ? *code : status.value_or(0)};
    if ((!code && !status) || (!key(obj, "code").is_null() && !code) ||
        (!key(obj, "status").is_null() && !status)) return {Error::Format};
    return {};
}

std::string_view trimmed(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
    return s;
}

bool startsLower(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() &&
           std::equal(prefix.begin(), prefix.end(), s.begin(), [](char a, char b) { return a == lower(b); });
}

char upper(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; }

std::string upperCopy(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), upper);
    return out;
}

bool containsLower(std::string_view hay, std::string_view needle) {
    if (needle.empty() || hay.size() < needle.size()) return false;
    for (std::size_t i = 0; i + needle.size() <= hay.size(); ++i) {
        if (std::equal(needle.begin(), needle.end(), hay.begin() + static_cast<std::ptrdiff_t>(i),
                       [](char a, char b) { return a == lower(b); })) return true;
    }
    return false;
}

std::string extractAvatarUrl(const Json& data) {
    if (!data.is_object()) return {};
    static constexpr const char* Keys[] = {
        "avatarUri", "avatarUrl", "avatar_uri", "avatar_url", "avatar", "head_img_url", "headImgUrl"
    };
    for (const char* k : Keys) {
        auto raw = string(key(data, k), 2048);
        if (raw.empty()) continue;
        auto url = normalizeAvatarUrl(raw);
        if (!url.empty()) return url;
    }
    return {};
}

std::string extractAccountTag(const Json& data) {
    if (!data.is_object()) return {};
    static constexpr const char* IdKeys[] = {"uid", "account_id", "accountId", "ucid", "user_id", "member_id"};
    for (const char* k : IdKeys) {
        const auto& field = key(data, k);
        auto id = string(field, 128);
        if (id.empty()) if (const auto num = magnitude(field)) id = std::to_string(*num);
        if (cloud::validId(id)) return id.size() > 4 ? "•••• " + id.substr(id.size() - 4) : "••••";
    }
    static constexpr const char* PhoneKeys[] = {"phone", "mobile", "mask_mobile", "masked_phone"};
    for (const char* k : PhoneKeys) {
        const auto raw = string(key(data, k), 32);
        const auto clean = trimmed(raw);
        if (clean.size() < 7 || clean.size() > 24) continue;
        unsigned stars = 0;
        std::string digits;
        bool valid = true;
        for (const char ch : clean) {
            if (digit(ch)) digits.push_back(ch);
            else if (ch == '*') ++stars;
            else if (ch != '-' && ch != '+' && ch != ' ') { valid = false; break; }
        }
        if (!valid || digits.size() < 4) continue;
        if (stars >= 3) return std::string(clean);
        return "•••• " + digits.substr(digits.size() - 4);
    }
    return {};
}

bool isTruthyIdentityValue(const Json& val) {
    if (val.is_boolean()) return val.get<bool>();
    if (const auto n = signedNumber(val)) return *n > 0;
    if (val.is_string()) {
        const auto u = upperCopy(trimmed(val.get_ref<const std::string&>()));
        return !u.empty() && u != "0" && u != "FALSE" && u != "NONE" && u != "UNPAID" && u != "EXPIRED";
    }
    if (val.is_object()) {
        const auto& active = key(val, "active");
        if (active.is_boolean() && !active.get<bool>()) return false;
        const auto& valid = key(val, "valid");
        if (valid.is_boolean() && !valid.get<bool>()) return false;
        if (const auto st = signedNumber(key(val, "status")); st && *st == 0) return false;
        return !val.empty();
    }
    return false;
}

bool has88Vip(const Json& data) {
    if (!data.is_object()) return false;
    if (boolean(key(data, "vip88_new")) || boolean(key(data, "is_88vip")) || boolean(key(data, "vip88"))) return true;
    const auto& id = key(data, "identity");
    if (id.is_string()) return containsLower(id.get_ref<const std::string&>(), "88vip");
    if (id.is_array()) {
        for (const auto& item : id) {
            if (item.is_string() && containsLower(item.get_ref<const std::string&>(), "88vip")) return true;
            if (item.is_object()) {
                const auto name = string(key(item, "type"), 64) + " " + string(key(item, "name"), 64) + " " +
                                  string(key(item, "identity"), 64) + " " + string(key(item, "code"), 64);
                if (containsLower(name, "88vip") && isTruthyIdentityValue(item)) return true;
            }
        }
    } else if (id.is_object()) {
        for (auto it = id.begin(); it != id.end(); ++it) {
            if (containsLower(it.key(), "88vip") && isTruthyIdentityValue(it.value())) return true;
        }
        const auto name = string(key(id, "type"), 64) + " " + string(key(id, "name"), 64);
        if (containsLower(name, "88vip") && isTruthyIdentityValue(id)) return true;
    }
    return false;
}

unsigned extractMemberLevel(const Json& data) {
    if (!data.is_object()) return 0;
    static constexpr const char* Keys[] = {"svip_level", "vip_level", "member_level", "level"};
    for (const char* k : Keys) {
        if (const auto lv = magnitude(key(data, k)); lv && *lv >= 1 && *lv <= 99) return static_cast<unsigned>(*lv);
    }
    static constexpr const char* Nested[] = {"cap_growth", "member_growth", "growth"};
    for (const char* p : Nested) {
        const auto& sub = key(data, p);
        if (!sub.is_object()) continue;
        if (const auto lv = magnitude(key(sub, "level")); lv && *lv >= 1 && *lv <= 99) return static_cast<unsigned>(*lv);
    }
    return 0;
}

std::string formatExpiryDate(std::uint64_t rawTs) {
    if (!rawTs) return {};
    const std::uint64_t sec = rawTs >= 100'000'000'000ULL ? rawTs / 1000ULL : rawTs;
    // Accept reasonable Unix timestamps between 2020-01-01 and 2099-12-31.
    if (sec < 1'577'836'800ULL || sec > 4'102'444'799ULL) return {};
    const std::int64_t days = static_cast<std::int64_t>((sec + 8ULL * 3600ULL) / 86400ULL);
    const std::int64_t z = days + 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp + (mp < 10 ? 3 : -9);
    if (m <= 2) ++y;
    char buf[40]{};
    std::snprintf(buf, sizeof(buf), "有效期至 %04lld-%02u-%02u", static_cast<long long>(y), m, d);
    return buf;
}

std::string extractExpiry(const Json& data, MemberTier tier) {
    if (!data.is_object() || tier == MemberTier::Normal) return {};
    const bool superTier = tier == MemberTier::SuperVip || tier == MemberTier::SuperVipPlus;
    static constexpr const char* SuperKeys[] = {"super_vip_exp_at", "svip_exp_at", "exp_at", "vip_exp_at", "expire_at"};
    static constexpr const char* VipKeys[] = {"exp_at", "vip_exp_at", "super_vip_exp_at", "expire_at"};
    const auto* keys = superTier ? SuperKeys : VipKeys;
    const std::size_t count = superTier ? 5 : 4;
    for (std::size_t i = 0; i < count; ++i) {
        if (const auto ts = magnitude(key(data, keys[i])); ts && *ts > 0) {
            auto formatted = formatExpiryDate(*ts);
            if (!formatted.empty()) return formatted;
        }
    }
    return {};
}

void classifyMembership(Profile& profile, const Json& data) {
    auto type = upperCopy(trimmed(profile.membership));
    if (type.empty()) {
        const auto& status = key(data, "member_status");
        if (status.is_object()) {
            if (upperCopy(string(key(status, "Z_VIP"), 32)) == "PAID") type = "Z_VIP";
            else if (upperCopy(string(key(status, "SUPER_VIP"), 32)) == "PAID") type = "SUPER_VIP";
            else if (upperCopy(string(key(status, "VIP"), 32)) == "PAID") type = "VIP";
        }
    }
    if (type == "Z_VIP" || type == "SUPER_VIP_PLUS" || type == "SVIP_PLUS" || type == "SVIP+") {
        profile.memberTier = MemberTier::SuperVipPlus;
        profile.memberTitle = "SVIP+ 超级会员";
        profile.memberBadge = "SVIP+";
    } else if (type == "SUPER_VIP" || type == "SVIP") {
        profile.memberTier = MemberTier::SuperVip;
        profile.memberTitle = "SVIP 超级会员";
        profile.memberBadge = "SVIP";
    } else if (type == "EXP_SVIP" || type == "TRIAL_SVIP") {
        profile.memberTier = MemberTier::SuperVip;
        profile.memberTitle = "体验超级会员";
        profile.memberBadge = "体验 SVIP";
    } else if (type == "VIP") {
        profile.memberTier = MemberTier::Vip;
        profile.memberTitle = "VIP 会员";
        profile.memberBadge = "VIP";
    } else if (type == "EXP_VIP" || type == "TRIAL_VIP") {
        profile.memberTier = MemberTier::Vip;
        profile.memberTitle = "体验会员";
        profile.memberBadge = "体验 VIP";
    } else if (type == "NORMAL" || type == "FREE" || type == "NONE") {
        profile.memberTier = MemberTier::Normal;
        profile.memberTitle = "普通用户";
        profile.memberBadge.clear();
    } else if (!type.empty()) {
        profile.memberTier = MemberTier::Unknown;
        profile.memberTitle = profile.membership;
        profile.memberBadge = type.size() <= 16 ? type : type.substr(0, 16);
    }
    profile.vip88 = has88Vip(data);
    profile.memberLevel = extractMemberLevel(data);
    profile.memberExpiry = extractExpiry(data, profile.memberTier);
}

}

std::optional<std::uint64_t> number(std::string_view text) {
    if (text.empty() || text.size() > 20) return std::nullopt;
    std::uint64_t value = 0;
    const auto r = std::from_chars(text.data(), text.data() + text.size(), value);
    if (r.ec != std::errc{} || r.ptr != text.data() + text.size()) return std::nullopt;
    return value;
}

std::string escape(std::string_view value) {
    constexpr char hex[] = "0123456789ABCDEF";
    std::string result;
    result.reserve(value.size());
    for (const unsigned char c : value) {
        if (alnum(static_cast<char>(c)) || c == '-' || c == '_' || c == '.' || c == '~') result += char(c);
        else { result += '%'; result += hex[c >> 4]; result += hex[c & 15]; }
    }
    return result;
}

std::string jsonEntry(std::string_view id) {
    if (!cloud::validId(id)) return {};
    return "{\"fids\":[\"" + std::string(id) + "\"]}";
}

std::string fileDownloadApiUrl() {
    std::string url = "https://";
    url += DownloadApiHost;
    url += DownloadApiPath;
    return url;
}

std::string driveApiBaseUrl() {
    std::string url = "https://";
    url += DownloadApiHost;
    return url;
}

std::string hostOf(std::string_view url) {
    if (!starts(url, "https://") || url.size() > 8192 ||
        !std::all_of(url.begin(), url.end(), [](unsigned char c) {
            return c > 32 && c < 127 && c != '\\' && c != '#' && c != '"';
        })) return {};
    url.remove_prefix(8);
    auto authority = url.substr(0, url.find_first_of("/?"));
    if (authority.size() > 4 && authority.substr(authority.size() - 4) == ":443")
        authority.remove_suffix(4);
    if (authority.empty() || authority.size() > 253 || authority.back() == '.') return {};
    auto rest = authority;
    while (!rest.empty()) {
        const auto dot = rest.find('.');
        const auto label = rest.substr(0, dot);
        if (label.empty() || label.size() > 63 || !alnum(label.front()) || !alnum(label.back()) ||
            !std::all_of(label.begin(), label.end(), [](char c) { return alnum(c) || c == '-'; }))
            return {};
        if (dot == std::string_view::npos) break;
        rest.remove_prefix(dot + 1);
    }
    std::string host(authority);
    std::transform(host.begin(), host.end(), host.begin(), lower);
    return host;
}

std::string sortQueryValue(FileSort sort) {
    const char* dir = sort.order == SortOrder::Asc ? "asc" : "desc";
    switch (sort.field) {
    case SortField::UpdatedAt: return std::string("file_type:asc,updated_at:") + dir;
    case SortField::Name: return std::string("file_type:asc,file_name:") + dir;
    case SortField::Size: return std::string("file_type:asc,size:") + dir;
    case SortField::Type: return std::string("category:") + dir + ",updated_at:" + dir;
    }
    return std::string("file_type:asc,updated_at:") + dir;
}

std::string formatDurationHms(std::uint64_t seconds) {
    const auto clamped = std::min<std::uint64_t>(seconds, 359999ULL);
    const unsigned h = static_cast<unsigned>(clamped / 3600ULL);
    const unsigned m = static_cast<unsigned>((clamped / 60ULL) % 60ULL);
    const unsigned s = static_cast<unsigned>(clamped % 60ULL);
    char buf[24]{};
    std::snprintf(buf, sizeof(buf), "%02u:%02u:%02u", h, m, s);
    return buf;
}

std::string buildMixListBody(std::uint64_t viewAtFromMs, unsigned size) {
    Json body = {
        {"scene", "recent_view"},
        {"cat", "video"},
        {"sort", "view_at:desc"},
        {"merge_rules", Json::array({"series_id"})},
        {"support_series_source", "save_as,save_to,backup,wx,qq,group_saveas,saveas_album"},
        {"fetch_series_info", 1},
        {"fetch_pdir_name", 1},
        {"size", std::clamp(size, 1U, 30U)},
        {"view_at_from", viewAtFromMs}
    };
    return body.dump();
}

std::string buildRecentListBody(unsigned itemSize) {
    Json body = {
        {"item_size", std::clamp(itemSize, 1U, 50U)},
        {"read_changelog", 0},
        {"fetch_content_tag", 1},
        {"_fetch_total", 1},
        {"fetch_pdir_name", 1},
        {"scene", "home_sub_page"},
        {"file_source", "ex_offline_video"},
        {"ex_source", "SAVE_SHARE"},
        {"merge_batch_name", "SERIES"},
        {"merge_global_group_name", "SERIES_PLAY"},
        {"support_series_source", "save_as,save_to,saveas_group,saveas_album,wx,qq,backup,unarchive"},
        {"support_source_list", "RECYCLE_RECOVER_FILE,DEEP_RECYCLE_RECOVER_FILE"}
    };
    return body.dump();
}

std::string buildClearRecentVideosBody(std::uint64_t nowMs) {
    Json body = {
        {"module", "recent_view"},
        {"actions", Json::array({
            Json{
                {"config_entry", "pc_video_tab_recent_view_timestamp"},
                {"config_data", nowMs}
            }
        })}
    };
    return body.dump();
}

std::string buildRemoveRecentGroupsBody(std::string_view recordId) {
    if (recordId.empty() || recordId.size() > 160) return {};
    for (const unsigned char c : recordId) {
        if (c < 33 || c >= 127) return {};
    }
    Json body = {
        {"record_ids", Json::array({std::string(recordId)})},
        {"file_source", "ex_offline_video"},
        {"scene", "home_sub_page"},
        {"ex_source", "SAVE_SHARE"},
        {"support_source_list", "RECYCLE_RECOVER_FILE,DEEP_RECYCLE_RECOVER_FILE"}
    };
    return body.dump();
}

std::string buildBehaviorReportBody(const BehaviorReport& report) {
    if (!cloud::validId(report.fid)) return {};
    const char* source = "OPEN_FILE";
    bool withViewAction = false;
    switch (report.kind) {
    case BehaviorEvent::OpenFile: source = "OPEN_FILE"; break;
    case BehaviorEvent::ViewPic: source = "VIEW_PIC"; break;
    case BehaviorEvent::ViewFile: source = "VIEW_FILE"; withViewAction = true; break;
    case BehaviorEvent::PlayVideo: source = "PLAY"; break;
    case BehaviorEvent::PlayAudio: source = "PLAY_AUDIO"; break;
    }
    Json body = {
        {"source", source},
        {"targets", Json::array({report.fid})}
    };
    if (withViewAction) body["action_type"] = 2;
    Json extra = Json::object();
    if (report.playProgressSec) extra["play_progress"] = *report.playProgressSec;
    if (report.docProgress && *report.docProgress > 0) extra["doc_progress"] = *report.docProgress;
    if (!extra.empty()) body["extra"] = std::move(extra);
    return body.dump();
}

std::string formatModifiedTime(std::uint64_t rawTs) {
    if (!rawTs) return {};
    const std::uint64_t sec = rawTs >= 100'000'000'000ULL ? rawTs / 1000ULL : rawTs;
    if (sec < 946'684'800ULL || sec > 4'102'444'799ULL) return {};
    const std::uint64_t cst = sec + 8ULL * 3600ULL;
    const std::int64_t days = static_cast<std::int64_t>(cst / 86400ULL);
    const unsigned sod = static_cast<unsigned>(cst % 86400ULL);
    const unsigned hour = sod / 3600U;
    const unsigned minute = (sod % 3600U) / 60U;
    const std::int64_t z = days + 719468;
    const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp + (mp < 10 ? 3 : -9);
    if (m <= 2) ++y;
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04lld/%02u/%02u %02u:%02u",
                  static_cast<long long>(y), m, d, hour, minute);
    return buf;
}

std::string normalizeAvatarUrl(std::string_view raw) {
    raw = trimmed(raw);
    if (raw.empty() || raw.size() > 4096) return {};
    std::string url;
    if (startsLower(raw, "https://")) url = "https://" + std::string(raw.substr(8));
    else if (startsLower(raw, "http://")) url = "https://" + std::string(raw.substr(7));
    else if (starts(raw, "//")) url = "https:" + std::string(raw);
    else return {};
    return routeAllows(Route::Avatar, url) ? url : std::string{};
}

bool mediaCookies(std::string_view url) {
    const auto host = hostOf(url);
    return suffix(host, "quark.cn");
}

bool routeAllows(Route route, std::string_view url) {
    const auto host = hostOf(url);
    if (host.empty()) return false;
    const auto path = pathOf(url);
    switch (route) {
    case Route::Cas:
        return host == "uop.quark.cn" && (path == "/cas/ajax/getTokenForQrcodeLogin" ||
                                          path == "/cas/ajax/getServiceTicketByQrcodeToken");
    case Route::Account: return host == "pan.quark.cn" && path == "/account/info";
    case Route::Drive: {
        if (path == DownloadApiPath) return host == DownloadApiHost;
        const bool isOfficialDriveHost = (host == "drive.quark.cn" || host == "drive-pc.quark.cn");
        if (isOfficialDriveHost &&
            (path == "/1/clouddrive/file/mix_list" ||
             path == "/1/clouddrive/customize_setting" ||
             path == "/1/clouddrive/customize_setting/change" ||
             path == "/1/clouddrive/behavior/recent/list" ||
             path == "/1/clouddrive/behavior/recent/remove_groups" ||
             path == "/1/clouddrive/behavior/event/report" ||
             path == "/1/clouddrive/file/info/list" ||
             path == "/1/clouddrive/file/info")) {
            return true;
        }
        return host == "drive.quark.cn" &&
               (path == "/1/clouddrive/file/sort" ||
#if defined(QDNX_HLS)
                path == "/1/clouddrive/file/v2/play" ||
#endif
                path == "/1/clouddrive/member");
    }
    case Route::Media:
        return suffix(host, "quark.cn") || suffix(host, "quarkcloud.cn") ||
               suffix(host, "uc.cn") || suffix(host, "aliyuncs.com");
    case Route::Avatar:
        return suffix(host, "quark.cn") || suffix(host, "quarkcloud.cn") || suffix(host, "myquark.cn") ||
               suffix(host, "uc.cn") || suffix(host, "uczzd.cn") || suffix(host, "ucweb.com") ||
               suffix(host, "sm.cn") ||
               suffix(host, "alicdn.com") || suffix(host, "aliyuncs.com") ||
               suffix(host, "taobaocdn.com") || suffix(host, "qlogo.cn") || suffix(host, "sinaimg.cn");
    }
    return false;
}

std::string redirectTo(Route route, std::string_view prior, std::string_view target) {
    target = trimmed(target);
    if (target.empty()) return {};
    if (route != Route::Media && route != Route::Avatar) return {};
    std::string url;
    if (starts(target, "https://")) url.assign(target);
    else if (route == Route::Avatar && startsLower(target, "http://")) url = "https://" + std::string(target.substr(7));
    else if (starts(target, "//")) url = "https:" + std::string(target);
    else if (target.front() == '/') url = "https://" + hostOf(prior) + std::string(target);
    if (!routeAllows(route, url)) return {};
    return url;
}

bool isRedirect(long status) {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

ResultOf<QrChallenge> readQr(std::string_view body) {
    const auto obj = parse(body);
    if (!obj.is_object()) return {{}, {Error::Format}};
    const auto code = signedNumber(key(obj, "status"));
    if (code != CasOk) return {{}, {Error::Service, 0, code.value_or(0)}};
    auto token = challengeField(obj, "token");
    if (token.empty()) return {{}, {Error::Format}};
    auto url = std::string(Scan) + "?token=" + escape(token) +
        "&client_id=532&ssb=weblogin&uc_param_str=&uc_biz_str=" +
        escape("S:custom|OPT:SAREA@0|OPT:IMMERSIVE@1|OPT:BACK_BTN_STYLE@0");
    return {{std::move(token), std::move(url)}, {}};
}

ResultOf<Poll> readPoll(std::string_view body) {
    const auto obj = parse(body);
    if (!obj.is_object()) return {{}, {Error::Format}};
    const auto top = signedNumber(key(obj, "status"));
    const auto code = top ? top : signedNumber(key(key(obj, "data"), "status"));
    if (code == CasWaiting) return {};
    if (code == CasExpired) return {{}, {Error::Expired}};
    if (code != CasOk) return {{}, {Error::Service, 0, code.value_or(0)}};
    auto ticket = challengeField(obj, "service_ticket");
    if (ticket.empty()) return {{}, {Error::Format}};
    return {{Poll::State::Confirmed, std::move(ticket)}, {}};
}

Problem readAccount(std::string_view body) {
    const auto obj = parse(body);
    if (!obj.is_object()) return {Error::Format};
    const auto& success = key(obj, "success");
    const auto code = signedNumber(key(obj, "code"));
    const auto status = signedNumber(key(obj, "status"));
    if (code == 401 || status == 401) return {Error::Expired, 0, 401};
    if ((success.is_boolean() && !success.get<bool>()) || (status && *status >= 400))
        return {Error::Service, 0, code && *code ? *code : status.value_or(0)};
    return {};
}

ResultOf<Profile> readMember(std::string_view body) {
    const auto obj = parse(body);
    if (const auto error = checkDrive(obj)) return {{}, error};
    const auto& data = key(obj, "data");
    if (!data.is_object()) return {{}, {Error::Format}};
    Profile profile;
    profile.nickname = string(key(data, "nickname"), 256);
    profile.membership = string(key(data, "member_type"), 64);
    classifyMembership(profile, data);
    profile.accountTag = extractAccountTag(data);
    profile.avatarUrl = extractAvatarUrl(data);
    profile.used = magnitude(key(data, "use_capacity"));
    profile.capacity = magnitude(key(data, "total_capacity"));
    return {std::move(profile), {}};
}

AccountInfo readAccountInfo(std::string_view body) {
    const auto obj = parse(body);
    if (!obj.is_object() || (key(obj, "success").is_boolean() && !boolean(key(obj, "success")))) return {};
    if (const auto code = signedNumber(key(obj, "code")); code && *code != 0) return {};
    const auto& data = key(obj, "data");
    if (!data.is_object()) return {};
    AccountInfo info;
    info.nickname = string(key(data, "nickname"), 256);
    info.accountTag = extractAccountTag(data);
    info.avatarUrl = extractAvatarUrl(data);
    return info;
}

std::string readNickname(std::string_view body) {
    return readAccountInfo(body).nickname;
}

ResultOf<Page> readPage(std::string_view body, unsigned page) {
    if (!page) return {{}, {Error::Format}};
    const auto obj = parse(body);
    if (const auto error = checkDrive(obj)) return {{}, error};
    const auto& list = key(key(obj, "data"), "list");
    if (!list.is_array() || list.size() > PageSize) return {{}, {Error::Format}};
    Page result;
    result.number = page;
    result.total = magnitude(key(key(obj, "metadata"), "_total"));
    result.entries.reserve(list.size());
    for (const auto& item : list) {
        auto id = string(key(item, "fid"), 128);
        auto name = string(key(item, "file_name"), 1024);
        const auto& dir = key(item, "dir");
        const auto& file = key(item, "file");
        if (!cloud::validId(id) || name.empty() || (!dir.is_boolean() && !file.is_boolean()))
            return {{}, {Error::Format}};
        const bool folder = boolean(dir) || (file.is_boolean() && !boolean(file));
        auto updated = magnitude(key(item, "updated_at"));
        if (!updated) updated = magnitude(key(item, "l_updated_at"));
        if (!updated) updated = magnitude(key(item, "created_at"));
        std::string thumb;
        if (!folder) {
            static constexpr const char* ThumbKeys[] = {"big_thumbnail", "preview_url", "thumbnail", "quick_preview_url"};
            for (const char* k : ThumbKeys) {
                auto rawThumb = string(key(item, k), 4096);
                if (rawThumb.empty()) continue;
                thumb = normalizeAvatarUrl(rawThumb);
                if (!thumb.empty()) {
                    if (starts(thumb, "https://img-p-") && thumb.find("pr=") == std::string::npos) {
                        thumb += (thumb.find('?') == std::string::npos ? "?pr=ucpro&fr=pc" : "&pr=ucpro&fr=pc");
                    }
                    break;
                }
            }
        }
        result.entries.push_back({std::move(id), std::move(name), magnitude(key(item, "size")), folder, updated, std::move(thumb)});
    }
    const auto visited = (static_cast<std::uint64_t>(page) - 1) * PageSize + list.size();
    result.hasNext = !list.empty() && (result.total ? visited < *result.total : list.size() == PageSize);
    return {std::move(result), {}};
}

ResultOf<Download> readDownload(std::string_view body, std::string_view entryId) {
    const auto obj = parse(body);
    if (const auto error = checkDrive(obj)) return {{}, error};
    const auto& list = key(obj, "data");
    if (!list.is_array() || list.size() != 1) return {{}, {Error::Format}};
    const auto& item = list.front();
    if (string(key(item, "fid"), 128) != entryId) return {{}, {Error::Changed}};
    auto url = string(key(item, "download_url"), 8192);
    if (!routeAllows(Route::Media, url)) return {{}, {Error::Link}};
    return {{std::move(url), magnitude(key(item, "size"))}, {}};
}

Problem readDriveStatus(std::string_view body) {
    const auto obj = parse(body);
    return checkDrive(obj);
}

ResultOf<std::uint64_t> readRecentClearTime(std::string_view body, std::uint64_t* serverNowMs) {
    const auto obj = parse(body);
    if (const auto error = checkDrive(obj)) return {{}, error};
    if (serverNowMs) {
        if (const auto ts = magnitude(key(obj, "timestamp")); ts && *ts > 0) {
            *serverNowMs = *ts < 100'000'000'000ULL ? *ts * 1000ULL : *ts;
        }
    }
    const auto& entries = key(key(key(obj, "data"), "recent_view"), "config_entries");
    if (!entries.is_array()) return {0ULL, {}};
    for (const auto& entry : entries) {
        if (string(key(entry, "config_entry"), 128) == "pc_video_tab_recent_view_timestamp") {
            const auto v = magnitude(key(entry, "config_data")).value_or(0ULL);
            return {v, {}};
        }
    }
    return {0ULL, {}};
}

namespace {

std::string pickCoverUrl(const Json& item) {
    static constexpr const char* Keys[] = {"big_thumbnail", "preview_url", "thumbnail", "quick_preview_url"};
    for (const char* k : Keys) {
        auto raw = string(key(item, k), 4096);
        if (raw.empty()) continue;
        auto url = normalizeAvatarUrl(raw);
        if (url.empty()) continue;
        // Official Quark PC appends pr=ucpro&fr=pc to https://img-p-*.drive.quark.cn thumbnail URLs.
        if (starts(url, "https://img-p-") && url.find("pr=") == std::string::npos) {
            url += (url.find('?') == std::string::npos ? "?pr=ucpro&fr=pc" : "&pr=ucpro&fr=pc");
        }
        return url;
    }
    return {};
}

std::uint64_t readPlayProgress(const Json& item) {
    const auto& extra = key(item, "event_extra");
    if (const auto p = magnitude(key(extra, "play_progress")); p && *p > 0) return *p;
    const auto& last = key(item, "last_play_info");
    if (const auto p = magnitude(key(last, "time")); p && *p > 0) return *p;
    if (const auto p = magnitude(key(last, "play_progress")); p && *p > 0) return *p;
    return 0;
}

std::uint64_t readDurationSec(const Json& item) {
    if (const auto d = magnitude(key(item, "duration")); d && *d > 0) return *d;
    const auto& vi = key(item, "video_info");
    if (const auto d = magnitude(key(vi, "duration")); d && *d > 0) return *d;
    return 0;
}

std::uint64_t toMillisTs(std::uint64_t raw) {
    if (!raw) return 0;
    return raw < 100'000'000'000ULL ? raw * 1000ULL : raw;
}

bool parseEntryCore(const Json& file, Entry& out) {
    auto id = string(key(file, "fid"), 128);
    auto name = string(key(file, "file_name"), 1024);
    if (!cloud::validId(id) || name.empty()) return false;
    const auto& dir = key(file, "dir");
    const auto& fileFlag = key(file, "file");
    const auto fileType = signedNumber(key(file, "file_type"));
    bool folder = false;
    if (dir.is_boolean()) folder = boolean(dir);
    else if (fileFlag.is_boolean()) folder = !boolean(fileFlag);
    else if (fileType) folder = (*fileType == 0);
    auto updated = magnitude(key(file, "updated_at"));
    if (!updated) updated = magnitude(key(file, "l_updated_at"));
    if (!updated) updated = magnitude(key(file, "created_at"));
    out = {std::move(id), std::move(name), magnitude(key(file, "size")), folder, updated,
           folder ? std::string{} : pickCoverUrl(file)};
    return true;
}

} // namespace

ResultOf<std::vector<RecentVideoItem>> readRecentVideos(std::string_view body) {
    const auto obj = parse(body);
    if (const auto error = checkDrive(obj)) return {{}, error};
    const auto& data = key(obj, "data");
    const auto& list = key(data, "list");
    if (!list.is_array()) return {{}, {Error::Format}};
    std::vector<RecentVideoItem> out;
    out.reserve(std::min<std::size_t>(list.size(), 30));
    for (const auto& wrapper : list) {
        if (out.size() >= 30) break;
        const auto& files = key(wrapper, "files");
        const Json& file = (files.is_array() && !files.empty() && files.front().is_object()) ? files.front() : wrapper;
        RecentVideoItem item;
        if (!parseEntryCore(file, item.entry) || item.entry.folder) continue;
        item.pdirFid = string(key(file, "pdir_fid"), 128);
        item.pdirName = string(key(file, "pdir_name"), 256);
        if (item.pdirName.empty()) item.pdirName = string(key(wrapper, "pdir_name"), 256);
        const auto& series = key(wrapper, "series_info").is_object() ? key(wrapper, "series_info") : key(file, "series_info");
        if (series.is_object()) {
            item.seriesName = string(key(series, "series_name"), 256);
            item.isSeries = !item.seriesName.empty();
        }
        item.durationSec = readDurationSec(file);
        item.playProgressSec = readPlayProgress(file);
        if (!item.playProgressSec) item.playProgressSec = readPlayProgress(wrapper);
        const auto& extra = key(file, "event_extra");
        item.isOpen = boolean(key(extra, "is_open")) || item.playProgressSec > 0;
        const auto vw = magnitude(key(file, "video_width")).value_or(0);
        const auto vh = magnitude(key(file, "video_height")).value_or(0);
        item.portrait = vh > vw && vw > 0;
        auto viewTs = magnitude(key(file, "view_at"));
        if (!viewTs) viewTs = magnitude(key(wrapper, "view_at"));
        if (!viewTs) viewTs = magnitude(key(file, "operated_at"));
        if (!viewTs) viewTs = item.entry.updatedAt;
        item.viewAt = toMillisTs(viewTs.value_or(0));
        out.push_back(std::move(item));
    }
    return {std::move(out), {}};
}

ResultOf<std::vector<RecentOpenItem>> readRecentOpened(std::string_view body) {
    const auto obj = parse(body);
    if (const auto error = checkDrive(obj)) return {{}, error};
    const auto& list = key(key(obj, "data"), "list");
    if (!list.is_array()) return {{}, {Error::Format}};
    std::vector<RecentOpenItem> out;
    out.reserve(std::min<std::size_t>(list.size(), 40));
    for (const auto& record : list) {
        if (out.size() >= 40) break;
        const auto& files = key(record, "files");
        if (!files.is_array() || files.empty() || !files.front().is_object()) continue;
        const auto& file = files.front();
        RecentOpenItem item;
        if (!parseEntryCore(file, item.entry)) continue;
        const bool dup = std::any_of(out.begin(), out.end(), [&](const RecentOpenItem& prev) {
            return prev.entry.id == item.entry.id;
        });
        if (dup) continue;
        item.recordId = string(key(record, "record_id"), 160);
        if (item.recordId.empty()) {
            if (const auto rid = magnitude(key(record, "record_id"))) item.recordId = std::to_string(*rid);
        }
        item.pdirFid = string(key(file, "pdir_fid"), 128);
        item.pdirName = string(key(file, "pdir_name"), 256);
        const auto& series = key(record, "series_info").is_object() ? key(record, "series_info") : key(file, "series_info");
        if (series.is_object()) item.seriesName = string(key(series, "series_name"), 256);
        item.sourceLabel = string(key(key(record, "titles"), "short_title"), 128);
        item.category = static_cast<int>(signedNumber(key(file, "category")).value_or(0));
        item.durationSec = readDurationSec(file);
        item.playProgressSec = readPlayProgress(file);
        const auto& extra = key(file, "event_extra");
        if (const auto dp = magnitude(key(extra, "doc_progress")); dp && *dp <= 100000ULL)
            item.docProgress = static_cast<unsigned>(*dp);
        item.isOpen = boolean(key(extra, "is_open")) || item.playProgressSec > 0 || item.docProgress > 0;
        auto ts = magnitude(key(record, "max_tm"));
        if (!ts) ts = magnitude(key(record, "event_tm"));
        if (!ts) ts = magnitude(key(file, "operated_at"));
        if (!ts) ts = item.entry.updatedAt;
        item.eventTime = toMillisTs(ts.value_or(0));
        out.push_back(std::move(item));
    }
    return {std::move(out), {}};
}

ResultOf<std::vector<FileRefreshInfo>> readFileInfoList(std::string_view body) {
    const auto obj = parse(body);
    if (const auto error = checkDrive(obj)) return {{}, error};
    const auto& data = key(obj, "data");
    std::vector<FileRefreshInfo> out;
    auto pushOne = [&](const Json& item) {
        if (!item.is_object()) return;
        auto fid = string(key(item, "fid"), 128);
        if (!cloud::validId(fid)) return;
        FileRefreshInfo info;
        info.fid = std::move(fid);
        info.name = string(key(item, "file_name"), 1024);
        info.pdirFid = string(key(item, "pdir_fid"), 128);
        info.pdirName = string(key(item, "pdir_name"), 256);
        info.thumbnail = pickCoverUrl(item);
        info.size = magnitude(key(item, "size"));
        info.updatedAt = magnitude(key(item, "updated_at"));
        if (!info.updatedAt) info.updatedAt = magnitude(key(item, "l_updated_at"));
        info.durationSec = readDurationSec(item);
        info.playProgressSec = readPlayProgress(item);
        const auto& extra = key(item, "event_extra");
        if (const auto dp = magnitude(key(extra, "doc_progress")); dp && *dp <= 100000ULL)
            info.docProgress = static_cast<unsigned>(*dp);
        info.isOpen = boolean(key(extra, "is_open")) || info.playProgressSec > 0 || info.docProgress > 0;
        out.push_back(std::move(info));
    };
    if (data.is_array()) {
        out.reserve(std::min<std::size_t>(data.size(), 50));
        for (const auto& item : data) {
            if (out.size() >= 50) break;
            pushOne(item);
        }
        return {std::move(out), {}};
    }
    if (data.is_object()) {
        const auto& list = key(data, "list");
        if (list.is_array()) {
            out.reserve(std::min<std::size_t>(list.size(), 50));
            for (const auto& item : list) {
                if (out.size() >= 50) break;
                pushOne(item);
            }
            return {std::move(out), {}};
        }
        pushOne(data);
        return {std::move(out), {}};
    }
    return {{}, {Error::Format}};
}

#if defined(QDNX_HLS)
ResultOf<std::vector<HlsOffer>> readHlsOffers(std::string_view body, std::string_view fid) {
    const auto obj = parse(body);
    if (const auto problem = checkDrive(obj)) return {{}, problem};
    const auto& data = key(obj, "data");
    const auto& list = key(data, "video_list");
    if (!list.is_array() || list.size() > 32) return {{}, {Error::Format}};
    const auto fidMatches = [fid](const Json& value) {
        const auto& field = key(value, "fid");
        return field.is_null() || (field.is_string() && field.get_ref<const std::string&>() == fid);
    };
    if (!fidMatches(data)) return {{}, {Error::Changed}};
    const auto permitted = [](const Json& value) {
        for (const auto* name : {"success", "playable", "can_play", "authorized"}) {
            const auto& state = key(value, name);
            if (state.is_boolean() && !boolean(state)) return false;
        }
        for (const auto* name : {"is_preview", "is_trial", "is_locked"}) {
            if (boolean(key(value, name))) return false;
        }
        const auto tier = [](std::string_view s) { return s == "svip" ? 3 : s == "vip" ? 2 : s == "normal" ? 1 : 0; };
        const auto need = tier(string(key(value, "right"), 16));
        const auto have = tier(string(key(value, "member_right"), 16));
        if (need && have && have < need) return false;
        return true;
    };
    if (!permitted(obj) || !permitted(data)) return {};
    std::vector<HlsOffer> offers;
    std::array<unsigned, 2> seen{};
    for (const auto& item : list) {
        const auto grade = string(key(item, "resolution"), 16);
        if (grade != "high" && grade != "super") continue;
        ++seen[grade == "high" ? 0 : 1];
        const auto& video = key(item, "video_info");
        if (!fidMatches(item) || !fidMatches(video) || !permitted(item) ||
            !permitted(video) || !boolean(key(video, "finish"))) continue;
        const auto format = string(key(video, "format"), 16);
        const auto codec = string(key(video, "codec"), 16);
        if (format != "m3u8" || codec != "h264") continue;
        const auto width = magnitude(key(video, "width")).value_or(0);
        const auto height = magnitude(key(video, "height")).value_or(0);
        if (width < 16 || height < 16 || width > 1920 || height > 1920 || width * height > 1920 * 1080)
            continue;
        HlsAddress url(string(key(video, "url"), 8192));
        if (!hlsMediaUrl(url.value)) continue;
        offers.push_back({{grade == "high" ? HlsGrade::High : HlsGrade::Super,
                           static_cast<int>(width), static_cast<int>(height)}, std::move(url)});
    }
    offers.erase(std::remove_if(offers.begin(), offers.end(), [&](const HlsOffer& offer) {
        return seen[offer.quality.grade == HlsGrade::High ? 0 : 1] != 1;
    }), offers.end());
    std::sort(offers.begin(), offers.end(), [](const auto& a, const auto& b) {
        if (a.quality.height != b.quality.height) return a.quality.height < b.quality.height;
        return a.quality.width > b.quality.width;
    });
    return {std::move(offers), {}};
}
#endif

ResultOf<Slice> checkSlice(const HttpHeaders& h, std::uint64_t total, std::uint64_t offset,
                           std::uint64_t through, std::string_view previousEtag) {
    if (h.invalid || (!h.encoding.empty() &&
        (h.encoding.size() != 8 || !startsLower(h.encoding, "identity"))) ||
        (!previousEtag.empty() && h.etag != previousEtag)) return {{}, {Error::Changed}};
    auto type = trimmed(h.type);
    const bool errorLike = startsLower(type, "text/html") || startsLower(type, "application/json") ||
                           startsLower(type, "application/xml") || startsLower(type, "text/xml");
    const auto tag = (!h.etag.empty() && h.etag.front() == '"' && h.etag.back() == '"') ? h.etag : "";
    if (h.status == 200) {
        if (offset || !h.range.empty() || (h.length && *h.length != total) ||
            (errorLike && !startsLower(trimmed(h.disposition), "attachment")))
            return {{}, {Error::Changed}};
        return {{total, tag}, {}};
    }
    if (h.status != 206) {
        const auto error = httpProblem(Route::Media, h.status);
        return {{}, error ? error : Problem{Error::Changed}};
    }
    auto range = trimmed(h.range);
    if (!total || !starts(range, "bytes ")) return {{}, {Error::Changed}};
    range.remove_prefix(6);
    const auto dash = range.find('-'), slash = range.find('/');
    if (dash == std::string_view::npos || slash == std::string_view::npos || slash <= dash)
        return {{}, {Error::Changed}};
    const auto begin = number(range.substr(0, dash));
    const auto end = number(range.substr(dash + 1, slash - dash - 1));
    const auto size = number(range.substr(slash + 1));
    if (!begin || !end || !size || *begin != offset || *end < *begin || *end != through ||
        *end >= total || *size != total) return {{}, {Error::Changed}};
    const auto length = *end - *begin + 1;
    if (h.length && *h.length != length) return {{}, {Error::Changed}};
    return {{length, tag}, {}};
}

Problem httpProblem(Route route, long status) {
    if (route == Route::Drive && status == 401) return {Error::Expired, status};
    if (status == 403 || status == 429 || status == 451) return {Error::Restricted, status};
    if (route == Route::Media && (status == 412 || status == 416)) return {Error::Changed, status};
    if (status >= 200 && status < 300) return {};
    return {Error::Http, status};
}

std::string explain(Problem problem) {
    const auto nx = [code = problem.service](std::string text) {
        if (code != 0) {
            char hex[11]{};
            std::snprintf(hex, sizeof(hex), "0x%08lX", static_cast<unsigned long>(static_cast<std::uint32_t>(code)));
            text += std::string("（NX ") + hex + "）";
        }
        return text;
    };
    std::string result;
    switch (problem.kind) {
    case Error::None: return {};
    case Error::Cancelled: return "操作已取消";
    case Error::Network: return "无法连接夸克，请检查 Switch 网络";
    case Error::Timeout: return "连接超时，请稍后重试";
    case Error::Tls: return "无法验证 HTTPS，请检查系统时间与网络";
    case Error::Http: result = "服务暂时不可用"; break;
    case Error::Format: return "服务响应格式不受支持";
    case Error::Service: result = "服务未接受请求"; break;
    case Error::Restricted: result = "服务限制了本次请求，请稍后重试或在官方客户端确认权限"; break;
    case Error::Expired: return "二维码或会话已过期，请重新扫码";
    case Error::Link: return "下载地址不在支持的 HTTPS 范围内";
    case Error::Changed: return "文件内容或长度校验失败，请刷新后重新下载";
    case Error::TooLarge: return "首版仅支持小于 4 GiB 的单个文件";
    case Error::NoSpace: return "SD 卡空间不足，或无法查询可用空间";
    case Error::Write: return nx("无法在 SD 卡上完整保存文件");
    case Error::Startup: return "无法初始化本机组件";
    case Error::SocketStartup: return nx("本机 Socket 服务初始化失败");
    case Error::HttpStartup:
        return problem.service ? "HTTP 组件初始化失败（curl " + std::to_string(problem.service) + "）" :
                                 "HTTP 组件初始化失败";
    case Error::ThreadCreate: return nx("无法创建后台工作线程");
    case Error::ThreadStart: return nx("无法启动后台工作线程");
    case Error::QrImage: return "无法绘制登录二维码，请重新获取";
    case Error::NoRange: return "网盘未允许分段读取，无法在线播放或读取此文件（HTTP 200）";
    case Error::PreviewLimit: return "超出预览的体积或尺寸上限，可改用下载";
    case Error::PreviewFormat: return "文件格式无效或不在此版本的预览范围内";
    case Error::PdfFormat: return "无法打开此 PDF，文件可能已损坏或格式不受支持";
    case Error::PdfPassword: return "此 PDF 需要打开密码，本版暂不支持输入密码";
    case Error::PdfLimit: return "当前 PDF 页超出预览资源上限，可返回后手动下载";
    case Error::OfficeFormat: return "无法预览此 Office 文件，文档可能已损坏或使用了不支持的格式";
    case Error::OfficeProtected: return "不支持预览加密文档或旧版 Office 二进制格式";
    case Error::OfficeLimit: return "此文档超出预览资源上限，可返回后手动下载";
    case Error::TextEncoding: return "文本预览需要有效的 UTF-8";
    case Error::VideoPixels: return "原片分辨率超出当前解码模式的像素上限；调整显示尺寸无效";
    case Error::NoVideoTrack: return "没有可播放的视频轨；文件可能只有音频或视频编码不受支持";
    case Error::VideoOutput: return "音画输出初始化失败；硬解实验版可切回软解重试";
    case Error::PlaybackLoading: return "播放等待超时；按 − 查看诊断";
    case Error::VideoFirstFrame: return "文件已载入，但未输出首帧；按 − 查看诊断";
    case Error::Player: case Error::VideoFormat: case Error::VideoCodec: {
        const char* text = problem.kind == Error::VideoFormat ? "无法识别视频容器，或文件已损坏" :
                           problem.kind == Error::VideoCodec ? "没有可解码的音视频轨道，或超出软解能力" :
                           "播放器无法打开此文件";
        return problem.service ? std::string(text) + "（mpv " + std::to_string(problem.service) + "）" : text;
    }
    case Error::Vault: return "无法读取或更新加密登录记录，请检查 SD 卡";
    case Error::VaultPassword: return "解锁密码不正确，或登录记录已损坏";
    case Error::VaultSession: return "当前会话未能保存，请重新扫码后再试";
    }
    if (problem.http) result += "（HTTP " + std::to_string(problem.http) + "）";
    if (problem.service) result += "（代码 " + std::to_string(problem.service) + "）";
    return result;
}

void forget(std::string& secret) {
    auto* bytes = static_cast<volatile char*>(secret.data());
    for (std::size_t i = 0; i < secret.size(); ++i) bytes[i] = 0;
    secret.clear();
}

}
