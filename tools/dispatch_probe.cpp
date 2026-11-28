// dispatch 解析探活（手动诊断，不进 ctest）：用真实网络确认社区数据源仍可解析。
// 2026-11-28 真机曾因把响应当成米哈游式 {retcode,data} 包络而报"版本号异常"，
// 本工具用来在社区源结构变化时第一时间发现。
// 不携带任何账号数据；只打印版本号与 dispatch 长度。
#include "bilibili/client.hpp"
#include "bilibili/dispatch.hpp"
#include "net/http.hpp"
#include "util/text.hpp"

#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    scanner::net::WinHttpTransport transport;
    scanner::bilibili::Client client(transport);

    int failures = 0;

    std::cout << "1) SRA 版本号\n";
    const auto version = client.fetchSraGameVersion();
    if (version.ok()) {
        std::cout << "   [通过] version = " << version.value << "\n";
    } else {
        std::cout << "   [失败] " << version.error.message << "\n";
        ++failures;
    }

    std::cout << "2) version.json 的 oa_versions\n";
    const auto oaVersions = client.fetchOaVersions();
    if (oaVersions.ok()) {
        std::cout << "   [通过] 收录 " << oaVersions.value.size() << " 个版本";
        std::cout << "，最高: ";
        std::string highest;
        for (const auto& [key, entry] : oaVersions.value) {
            (void)entry;
            if (key > highest) highest = key;
        }
        std::cout << highest << "\n";
        const auto hit = oaVersions.value.find(highest);
        if (hit != oaVersions.value.end()) {
            std::cout << "   oa_token " << (hit->second.oaToken.empty() ? "缺失" : "有")
                      << "，预取 dispatch "
                      << (hit->second.dispatch.empty() ? "缺失" : "有")
                      << "（" << hit->second.dispatch.size() << " 字节）\n";
        }
    } else {
        std::cout << "   [失败] " << oaVersions.error.message << "\n";
        ++failures;
    }

    // 3) 完整解析（走缓存文件；用 --fresh 可强制忽略旧缓存）。
    const auto cacheFile = std::filesystem::temp_directory_path() / L"bh3_dispatch_probe.json";
    const bool fresh = argc > 1 && std::string(argv[1]) == "--fresh";
    if (fresh) {
        std::error_code ec;
        std::filesystem::remove(cacheFile, ec);
    }
    scanner::bilibili::DispatchOptions options;
    options.cacheTtlSeconds = fresh ? 0 : 6 * 60 * 60;
    scanner::bilibili::DispatchProvider provider(client, cacheFile, options);
    std::cout << "3) 完整解析（缓存 " << cacheFile.string() << "）\n";
    std::string source;
    const auto dispatch = provider.resolve(scanner::text::nowSeconds(), &source);
    if (dispatch.ok()) {
        std::cout << "   [通过] 来源: " << source << "，dispatch " << dispatch.value.size()
                  << " 字节\n";
    } else {
        std::cout << "   [失败] " << dispatch.error.message << "\n";
        ++failures;
    }

    if (failures == 0) {
        std::cout << "dispatch_probe 全部通过\n";
        return 0;
    }
    std::cout << "dispatch_probe 有 " << failures << " 项失败\n";
    return 1;
}
