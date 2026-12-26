#include "bilibili/dispatch.hpp"

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <fstream>
#include <sstream>
#include <vector>
#include <utility>

namespace scanner::bilibili {

// 错误模型与 B 服客户端一致（mihoyo::ApiError）。
using mihoyo::ApiError;

namespace {

constexpr std::size_t kMaxCacheBytes = 512 * 1024;

// 版本键的候选形态：原样、补 ".0"、去末尾 ".0"。社区源是两段式（9.2），
// 上游 oa_versions 是三段式（9.1.0），U6 未取证前两种都试。
std::vector<std::string> versionCandidates(const std::string& version) {
    std::vector<std::string> out{version};
    if (version.find('.') != std::string::npos) {
        out.push_back(version + ".0");
        if (version.size() > 2 && version.compare(version.size() - 2, 2, ".0") == 0) {
            out.push_back(version.substr(0, version.size() - 2));
        }
    }
    return out;
}

} // namespace

DispatchProvider::DispatchProvider(Client& client, std::filesystem::path cacheFile,
                                   DispatchOptions options)
    : client_(client), cacheFile_(std::move(cacheFile)), options_(std::move(options)) {}

bool DispatchProvider::loadCache(Cache& cache) const {
    if (cacheFile_.empty()) return false;
    std::error_code ec;
    const auto size = std::filesystem::file_size(cacheFile_, ec);
    if (ec || size == 0 || size > kMaxCacheBytes) return false;
    std::ifstream file(cacheFile_, std::ios::binary);
    if (!file) return false;
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const QJsonDocument document =
        QJsonDocument::fromJson(QByteArray::fromStdString(text));
    if (!document.isObject()) return false;
    const QJsonObject root = document.object();
    cache.version = root.value("version").toString().toStdString();
    cache.oaToken = root.value("oa_token").toString().toStdString();
    cache.dispatch = root.value("dispatch").toString().toStdString();
    cache.updatedAt = root.value("updated_at").toInteger();
    return !cache.dispatch.empty() && cache.updatedAt > 0;
}

void DispatchProvider::saveCache(const Cache& cache) const {
    if (cacheFile_.empty()) return;
    std::error_code ec;
    if (!cacheFile_.parent_path().empty()) {
        std::filesystem::create_directories(cacheFile_.parent_path(), ec);
        if (ec) return; // 缓存写失败不影响本次登录（只是下次要重新取）
    }
    QJsonObject root;
    root.insert("version", QString::fromStdString(cache.version));
    root.insert("oa_token", QString::fromStdString(cache.oaToken));
    root.insert("dispatch", QString::fromStdString(cache.dispatch));
    root.insert("updated_at", static_cast<double>(cache.updatedAt));
    QSaveFile file(QString::fromStdWString(cacheFile_.wstring()));
    if (!file.open(QIODevice::WriteOnly)) return;
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (file.write(bytes) == bytes.size()) file.commit();
}

mihoyo::Result<std::string> DispatchProvider::resolve(std::int64_t now, std::string* source) {
    const auto setSource = [source](std::string text) {
        if (source) *source = std::move(text);
    };

    // 1. 手动指定 dispatch：最高优先，不触网。
    if (!options_.manualDispatch.empty()) {
        setSource("手动指定");
        return mihoyo::Result<std::string>::success(options_.manualDispatch);
    }

    // 2. 本地缓存（未过期）。0 表示永不过期——仅当用户显式选择手动模式时使用。
    Cache cache;
    // 切换版本或更换 oa_token 后，旧缓存不再适用，也不可作为过期兜底。
    const bool cached = loadCache(cache) &&
        (options_.manualVersion.empty() || cache.version == options_.manualVersion) &&
        (options_.manualOaToken.empty() || cache.oaToken == options_.manualOaToken);
    const bool cacheFresh =
        cached && (options_.cacheTtlSeconds <= 0 ||
                   (now >= cache.updatedAt &&
                    now - cache.updatedAt <= static_cast<std::int64_t>(options_.cacheTtlSeconds)));
    if (cacheFresh) {
        setSource("本地缓存（版本 " + cache.version + "）");
        return mihoyo::Result<std::string>::success(cache.dispatch);
    }

    const bool manualQuery = !options_.manualVersion.empty() && !options_.manualOaToken.empty();
    if (!options_.allowCommunity && !manualQuery) {
        return mihoyo::Result<std::string>::failure(
            ApiError{ApiError::Kind::Server, 0,
                     "未取得 B 服登录分发信息，且已禁用社区数据源；"
                     "请填写版本与 oa_token、指定 dispatch 或重新启用社区数据源"});
    }

    // 3. 社区源 A：当前游戏版本（手动版本优先）。
    std::string version = options_.manualVersion;
    if (version.empty()) {
        const auto fetched = client_.fetchSraGameVersion();
        if (!fetched.ok()) {
            return mihoyo::Result<std::string>::failure(
                ApiError{fetched.error.kind, fetched.error.retcode,
                         fetched.error.message.empty()
                             ? "无法获取崩坏3当前版本号"
                             : "无法获取崩坏3当前版本号：" + fetched.error.message});
        }
        version = fetched.value;
    }

    // 4. 社区源 B：按版本查 oa_token / 预取 dispatch。
    std::string oaToken = options_.manualOaToken;
    std::string prefetchedDispatch;
    if (oaToken.empty()) {
        const auto versions = client_.fetchOaVersions();
        if (versions.ok()) {
            for (const std::string& candidate : versionCandidates(version)) {
                const auto it = versions.value.find(candidate);
                if (it == versions.value.end()) continue;
                oaToken = it->second.oaToken;
                prefetchedDispatch = it->second.dispatch;
                break;
            }
        }
        // 取不到就靠手动 oa_token 或直接失败（见下）。
    }

    // 4a. 上游已预取该版本 dispatch：直接可用，无需 E4。
    if (!prefetchedDispatch.empty()) {
        Cache fresh;
        fresh.version = version;
        fresh.oaToken = oaToken;
        fresh.dispatch = prefetchedDispatch;
        fresh.updatedAt = now;
        saveCache(fresh);
        setSource("社区源（版本 " + version + "，预取）");
        return mihoyo::Result<std::string>::success(std::move(prefetchedDispatch));
    }

    // 4b. 只有 oa_token：调 E4 query_gameserver 现取。
    if (!oaToken.empty()) {
        const auto dispatch = client_.queryDispatch(version, oaToken);
        if (!dispatch.ok()) {
            return mihoyo::Result<std::string>::failure(
                ApiError{dispatch.error.kind, dispatch.error.retcode,
                         dispatch.error.message.empty()
                             ? "获取 B 服登录分发信息失败"
                             : "获取 B 服登录分发信息失败：" + dispatch.error.message});
        }
        Cache fresh;
        fresh.version = version;
        fresh.oaToken = oaToken;
        fresh.dispatch = dispatch.value;
        fresh.updatedAt = now;
        saveCache(fresh);
        setSource((manualQuery ? "手动指定（版本 " : "社区源（版本 ") + version + "，在线获取）");
        return dispatch;
    }

    // 4c. 缓存过期且社区源无该版本：把过期缓存当兜底（总比直接失败更可能成功）。
    if (cached) {
        setSource("本地缓存（已过期，版本 " + cache.version + "）");
        return mihoyo::Result<std::string>::success(cache.dispatch);
    }
    return mihoyo::Result<std::string>::failure(
        ApiError{ApiError::Kind::Server, 0,
                 "社区数据源没有版本 " + version +
                     " 的分发信息；请在设置中填写该版本的 oa_token 或手动指定 dispatch"});
}

} // namespace scanner::bilibili
