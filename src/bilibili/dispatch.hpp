#pragma once
// B 服登录所需的 dispatch 与版本数据（设计 §4.3 / D-4）。
// 优先级：手动指定 → 本地缓存（未过期）→ 社区源（SRA 版本 + version.json）。
// 社区源可关闭（设置项），关闭后仅手动/缓存可用——版本跟踪断档时由用户兜底。
#include "bilibili/client.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace scanner::bilibili {

struct DispatchOptions {
    // 手动指定 dispatch 原文：最高优先级，命中则不触网（排查/断网时的兜底）。
    std::string manualDispatch;
    // 手动版本号（空 = 自动从 SRA 取）。
    std::string manualVersion;
    // 手动 oa_token（与 manualVersion 配合；version.json 缺该版本时使用）。
    std::string manualOaToken;
    bool allowCommunity = true;
    // 缓存有效期：社区数据一天内基本稳定，默认 6 小时。0 = 永不过期（仅手动场景）。
    int cacheTtlSeconds = 6 * 60 * 60;
};

class DispatchProvider {
public:
    DispatchProvider(Client& client, std::filesystem::path cacheFile,
                     DispatchOptions options = {});

    // 解析 dispatch；source 非空时写入来源说明（"手动指定"/"本地缓存"/"社区源 9.2"等），
    // 供活动日志与设置页诊断。失败返回中文可行动文案。
    mihoyo::Result<std::string> resolve(std::int64_t now, std::string* source = nullptr);

    const DispatchOptions& options() const { return options_; }
    void setOptions(DispatchOptions options) { options_ = std::move(options); }
    const std::filesystem::path& cachePath() const { return cacheFile_; }

private:
    struct Cache {
        std::string version;
        std::string oaToken;
        std::string dispatch;
        std::int64_t updatedAt = 0;
    };
    bool loadCache(Cache& cache) const;
    void saveCache(const Cache& cache) const;

    Client& client_;
    std::filesystem::path cacheFile_;
    DispatchOptions options_;
};

} // namespace scanner::bilibili
