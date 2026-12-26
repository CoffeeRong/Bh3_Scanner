// DispatchProvider 测试：优先级（手动 > 缓存 > 社区）、缓存过期、版本键两段/三段兼容、
// 预取 dispatch 与 oa_token 现取两条社区路径、社区源关闭时的失败文案。
// MockTransport，无网络；缓存文件写测试临时目录。
#include "bilibili/dispatch.hpp"

#include "net/http.hpp"
#include "test_temp.hpp"

#include <QJsonDocument>
#include <QJsonObject>

#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

#define CHECK(x)                                                                          \
    do {                                                                                  \
        if (!(x)) {                                                                       \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);             \
            std::fflush(stderr);                                                          \
            std::exit(1);                                                                 \
        }                                                                                 \
    } while (0)

class ScriptedTransport final : public scanner::net::Transport {
public:
    scanner::net::Response send(const scanner::net::Request& request) override {
        calls.push_back(request.url);
        if (responses.empty()) {
            scanner::net::Response empty;
            empty.error = "no scripted response";
            return empty;
        }
        const scanner::net::Response response = responses.front();
        responses.erase(responses.begin());
        return response;
    }

    std::vector<std::string> calls;
    std::vector<scanner::net::Response> responses;
};

scanner::net::Response jsonResponse(const QJsonObject& body) {
    scanner::net::Response response;
    response.status = 200;
    response.body = QJsonDocument(body).toJson(QJsonDocument::Compact).toStdString();
    return response;
}

QJsonObject jsonOf(const char* text) {
    return QJsonDocument::fromJson(QByteArray(text)).object();
}

// 社区源 A（SRA）响应：**顶层字段**，无 retcode/data 包络（真实形状，2026-11-28 实测）。
scanner::net::Response sraResponse(const char* version) {
    return jsonResponse(QJsonObject{
        {"version", QString::fromUtf8(version)},
        {"versionName", QString::fromUtf8("测试版本")},
        {"startTime", "2026-11-26T06:00:00"},
    });
}

// 社区源 B（version.json）响应：同样顶层字段（app_info / sources / oa_versions）。
scanner::net::Response oaVersionsResponse(const QJsonObject& oaVersions) {
    return jsonResponse(QJsonObject{
        {"app_info", QJsonObject{{"version", "1.0.1"}}},
        {"oa_versions", oaVersions},
    });
}

QJsonObject entry(const char* oaToken, const char* dispatch) {
    return QJsonObject{{"oa_token", QString::fromUtf8(oaToken)},
                       {"dispatch", QString::fromUtf8(dispatch)}};
}

} // namespace

int run() {
    using scanner::bilibili::Client;
    using scanner::bilibili::DispatchOptions;
    using scanner::bilibili::DispatchProvider;

    std::filesystem::path dir;
    try {
        dir = test_support::makeScratchDir(L"dispatch");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
    const auto cacheFile = dir / L"channel_meta.json";
    const std::int64_t now = 1'800'000'000;

    // 1. 手动 dispatch 最高优先，且不触网。
    {
        ScriptedTransport transport;
        Client client(transport);
        DispatchOptions options;
        options.manualDispatch = R"({"manual":true})";
        DispatchProvider provider(client, cacheFile, options);
        std::string source;
        const auto result = provider.resolve(now, &source);
        CHECK(result.ok());
        CHECK(result.value == R"({"manual":true})");
        CHECK(source == "手动指定");
        CHECK(transport.calls.empty());
    }

    // 2. 社区源：SRA 版本 → version.json 命中该版本预取 dispatch → 写缓存。
    {
        ScriptedTransport transport;
        Client client(transport);
        transport.responses.push_back(sraResponse("9.2"));
        transport.responses.push_back(oaVersionsResponse(QJsonObject{
            {"9.2", entry("oa-92", R"({"region":"prefetch"})")},
        }));
        DispatchProvider provider(client, cacheFile, DispatchOptions{});
        std::string source;
        const auto result = provider.resolve(now, &source);
        CHECK(result.ok());
        CHECK(result.value == R"({"region":"prefetch"})");
        CHECK(source.find("9.2") != std::string::npos);
        CHECK(transport.calls.size() == 2);
        CHECK(transport.calls[0].find("starrailassistant") != std::string::npos);
        CHECK(transport.calls[1].find("version.json") != std::string::npos);
    }

    // 3. 缓存命中：不触网，直接用上次结果。
    {
        ScriptedTransport transport;
        Client client(transport);
        DispatchProvider provider(client, cacheFile, DispatchOptions{});
        std::string source;
        const auto result = provider.resolve(now + 60, &source);
        CHECK(result.ok());
        CHECK(result.value == R"({"region":"prefetch"})");
        CHECK(source.find("本地缓存") != std::string::npos);
        CHECK(transport.calls.empty());
    }

    // 4. 缓存过期 + 社区源关闭 → 明确失败（可行动文案）。
    {
        ScriptedTransport transport;
        Client client(transport);
        DispatchOptions options;
        options.allowCommunity = false;
        DispatchProvider provider(client, cacheFile, options);
        const auto result = provider.resolve(now + 24 * 3600 * 30);
        CHECK(!result.ok());
        CHECK(result.error.message.find("社区数据源") != std::string::npos);
        CHECK(transport.calls.empty());
    }

    // 5. 两段/三段版本键兼容：SRA 给 "9.2"，version.json 只有 "9.2.0"。
    {
        const auto cacheFile2 = dir / L"channel_meta_2.json";
        ScriptedTransport transport;
        Client client(transport);
        transport.responses.push_back(sraResponse("9.2"));
        transport.responses.push_back(oaVersionsResponse(QJsonObject{
            {"9.2.0", entry("oa-920", R"({"region":"three-seg"})")},
        }));
        DispatchProvider provider(client, cacheFile2, DispatchOptions{});
        const auto result = provider.resolve(now);
        CHECK(result.ok());
        CHECK(result.value == R"({"region":"three-seg"})");
    }

    // 6. version.json 只有 oa_token → 调 E4 query_gameserver 现取。
    {
        const auto cacheFile3 = dir / L"channel_meta_3.json";
        ScriptedTransport transport;
        Client client(transport);
        transport.responses.push_back(sraResponse("9.3"));
        transport.responses.push_back(oaVersionsResponse(QJsonObject{
            {"9.3", entry("oa-93", "")},
        }));
        scanner::net::Response online;
        online.status = 200;
        online.body = R"({"region_list":[{"name":"bb01"}]})";
        transport.responses.push_back(online);
        DispatchProvider provider(client, cacheFile3, DispatchOptions{});
        const auto result = provider.resolve(now);
        CHECK(result.ok());
        CHECK(result.value == R"({"region_list":[{"name":"bb01"}]})");
        CHECK(transport.calls.size() == 3);
        CHECK(transport.calls[2].find("query_gameserver") != std::string::npos);
        CHECK(transport.calls[2].find("9.3_gf_android_bilibili") != std::string::npos);
        CHECK(transport.calls[2].find("token=oa-93") != std::string::npos);
    }

    // 7. SRA 失败但手动版本可用 → 继续走 version.json。
    {
        const auto cacheFile4 = dir / L"channel_meta_4.json";
        ScriptedTransport transport;
        Client client(transport);
        transport.responses.push_back(oaVersionsResponse(QJsonObject{
            {"9.4", entry("oa-94", R"({"region":"manual-version"})")},
        }));
        DispatchOptions options;
        options.manualVersion = "9.4";
        DispatchProvider provider(client, cacheFile4, options);
        const auto result = provider.resolve(now);
        CHECK(result.ok());
        CHECK(result.value == R"({"region":"manual-version"})");
        CHECK(transport.calls.size() == 1); // 未请求 SRA
    }

    // 8. 社区源无该版本且无缓存 → 失败并提示手动填写。
    {
        const auto cacheFile5 = dir / L"channel_meta_5.json";
        ScriptedTransport transport;
        Client client(transport);
        transport.responses.push_back(sraResponse("9.9"));
        transport.responses.push_back(oaVersionsResponse(QJsonObject{
            {"9.1", entry("oa-91", R"({"region":"old"})")},
        }));
        DispatchProvider provider(client, cacheFile5, DispatchOptions{});
        const auto result = provider.resolve(now);
        CHECK(!result.ok());
        CHECK(result.error.message.find("手动指定") != std::string::npos ||
              result.error.message.find("oa_token") != std::string::npos);
    }

    // 9. SRA 响应异常（版本号含非法字符）→ 协议错误，不进入后续步骤。
    {
        const auto cacheFile6 = dir / L"channel_meta_6.json";
        ScriptedTransport transport;
        Client client(transport);
        transport.responses.push_back(sraResponse("9.2.x/../evil"));
        DispatchProvider provider(client, cacheFile6, DispatchOptions{});
        const auto result = provider.resolve(now);
        CHECK(!result.ok());
        CHECK(result.error.message.find("版本") != std::string::npos);
    }

    // 9b. 防回归：米哈游式 retcode/data 包络**不是**社区源的真实形状。
    // 若有人把解析改回 decode()，这里会失败（真机曾因这个假设报"版本号异常"）。
    {
        const auto cacheFile7b = dir / L"channel_meta_7b.json";
        ScriptedTransport transport;
        Client client(transport);
        transport.responses.push_back(jsonResponse(QJsonObject{
            {"retcode", 0}, {"data", QJsonObject{{"version", "9.2"}}}}));
        DispatchProvider provider(client, cacheFile7b, DispatchOptions{});
        const auto result = provider.resolve(now); // 取不到顶层 version → 失败
        CHECK(!result.ok());
    }

    // 10. 过期缓存作为最后兜底（社区源无该版本时）。
    {
        const auto cacheFile7 = dir / L"channel_meta_7.json";
        {
            ScriptedTransport seedTransport;
            Client seedClient(seedTransport);
            seedTransport.responses.push_back(sraResponse("9.5"));
            seedTransport.responses.push_back(oaVersionsResponse(QJsonObject{
                {"9.5", entry("oa-95", R"({"region":"cached-then-stale"})")},
            }));
            DispatchProvider seedProvider(seedClient, cacheFile7, DispatchOptions{});
            CHECK(seedProvider.resolve(now).ok());
        }
        ScriptedTransport transport;
        Client client(transport);
        transport.responses.push_back(sraResponse("9.6"));
        transport.responses.push_back(oaVersionsResponse(QJsonObject{
            {"9.0", entry("oa-90", R"({"region":"other"})")},
        }));
        DispatchProvider provider(client, cacheFile7, DispatchOptions{});
        std::string source;
        const auto result = provider.resolve(now + 7 * 3600, &source); // 已过 6h TTL
        CHECK(result.ok());
        CHECK(result.value == R"({"region":"cached-then-stale"})");
        CHECK(source.find("已过期") != std::string::npos);
    }

    // 手动参数必须优先于未过期的旧缓存。关闭社区源时只访问指定版本的分发接口。
    {
        const auto manualCache = dir / L"manual.json";
        ScriptedTransport transport;
        Client client(transport);
        DispatchOptions options;
        options.allowCommunity = false;
        options.manualVersion = "9.2";
        options.manualOaToken = "first";
        for (const std::string region : {"first", "changed-version", "changed-token"}) {
            if (region == "changed-version") options.manualVersion = "9.3";
            if (region == "changed-token") options.manualOaToken = "second";
            const auto response = jsonResponse(QJsonObject{{"region", QString::fromStdString(region)}});
            transport.responses.push_back(response);
            DispatchProvider provider(client, manualCache, options);
            std::string source;
            const auto fresh = provider.resolve(now, &source);
            CHECK(fresh.ok() && fresh.value == response.body);
            CHECK(source.find("手动指定") != std::string::npos);
            CHECK(transport.calls.size() == 1);
            CHECK(transport.calls.front().find("query_gameserver") != std::string::npos);
            CHECK(transport.calls.front().find(options.manualVersion) != std::string::npos);
            CHECK(transport.calls.front().find("token=" + options.manualOaToken) != std::string::npos);
            transport.calls.clear();
            const auto hit = provider.resolve(now + 1);
            CHECK(hit.ok() && hit.value == fresh.value && transport.calls.empty());
        }
        options.manualVersion = "9.4";
        options.manualOaToken.clear();
        CHECK(!DispatchProvider(client, manualCache, options).resolve(now).ok());
        CHECK(transport.calls.empty());
        options.allowCommunity = true;
        transport.responses.push_back(oaVersionsResponse(QJsonObject{
            {"9.3", entry("other", R"({"region":"other"})")},
        }));
        CHECK(!DispatchProvider(client, manualCache, options).resolve(now).ok());
        CHECK(transport.calls.size() == 1);
    }

    test_support::removeScratchDir(dir);
    std::puts("Dispatch tests passed");
    return 0;
}

int main() {
    try {
        return run();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL (exception): %s\n", error.what());
        return 1;
    }
}
