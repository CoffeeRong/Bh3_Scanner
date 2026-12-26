// Store（账号库）测试：schema v2 往返、v1→v2 迁移、.bak 备份、渠道分支校验、
// 去重键、0.4.x 旧位置迁移。全部 DPAPI 往返 + 合成数据，不碰真实账号库。
// 注意：每个 Store 都显式 setLegacyPath 到不存在的测试路径，绝不触碰真实
// %LOCALAPPDATA% 旧库。
#include "account/store.hpp"
#include "account_vault.hpp"
#include "data_dir.hpp"
#include "test_temp.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cstdio>
#include <cstdlib>
#include <exception>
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
            return 1;                                                                     \
        }                                                                                 \
    } while (0)

using scanner::account::Account;
using scanner::account::Channel;
using scanner::account::Store;

std::filesystem::path scratch;

Account official(const std::string& uid = "10001") {
    Account account;
    account.id = "11111111-2222-3333-4444-555555555555";
    account.uid = uid;
    account.mid = "mid-" + uid;
    account.stoken = "stoken-" + uid;
    account.nickname = "official-" + uid;
    account.createdAt = 1000;
    account.lastLoginAt = 1000;
    return account;
}

Account bilibili(const std::string& uid = "90001") {
    Account account;
    account.id = "99999999-8888-7777-6666-555555555555";
    account.uid = uid;
    account.channel = Channel::Bilibili;
    account.accessKey = "access-key-" + uid;
    account.nickname = "bili-" + uid;
    account.createdAt = 1000;
    account.lastLoginAt = 1000;
    return account;
}

// store_tests 专用断言宏：QJsonObject 返回函数里不能 return 1，用退出代替。
#define CHECK_EXIT(x)                                                                     \
    do {                                                                                  \
        if (!(x)) {                                                                       \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x);             \
            std::fflush(stderr);                                                          \
            std::exit(1);                                                                 \
        }                                                                                 \
    } while (0)

QJsonObject readDecryptedJson(const std::filesystem::path& path) {
    const auto blob = scanner::loadEncrypted(path);
    CHECK_EXIT(static_cast<bool>(blob));
    const QJsonDocument document = QJsonDocument::fromJson(
        QByteArray(reinterpret_cast<const char*>(blob.bytes.data()),
                   static_cast<int>(blob.bytes.size())));
    CHECK_EXIT(document.isObject());
    return document.object();
}

std::vector<unsigned char> toJsonBytes(const QJsonObject& object) {
    const QByteArray bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    return std::vector<unsigned char>(bytes.begin(), bytes.end());
}

} // namespace

int run() {
    using namespace scanner;
    try {
        scratch = test_support::makeScratchDir(L"store");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }

    // 1. 官服账号 v2 往返：字段一致、access_key 不落官服条目、schema 为 2。
    {
        Store store(scratch / L"v2-official.dat");
        store.setLegacyPath(scratch / L"missing-legacy-a.dat");
        const std::vector<Account> accounts{official()};
        std::string error;
        CHECK(store.save(accounts, error));
        const auto result = store.load();
        CHECK(result.ok && !result.missing && !result.damaged);
        CHECK(result.accounts.size() == 1);
        CHECK(result.accounts[0].stoken == "stoken-10001");
        CHECK(result.accounts[0].mid == "mid-10001");
        CHECK(result.accounts[0].accessKey.empty());
        const QJsonObject root = readDecryptedJson(scratch / L"v2-official.dat");
        CHECK(root.value("schema").toInt() == 2);
        CHECK(!root.value("accounts").toArray().at(0).toObject().contains("access_key"));
    }

    // 2. v1 → v2：0.4.x 文件（schema:1）读入 → 再存即升为 schema 2。
    {
        const std::filesystem::path path = scratch / L"v1.dat";
        QJsonObject item{{"id", "11111111-2222-3333-4444-555555555555"},
                         {"uid", "10002"},
                         {"mid", "mid-10002"},
                         {"stoken", "stoken-10002"},
                         {"channel", "official"},
                         {"created_at", 1000.0}};
        QJsonArray array;
        array.append(item);
        CHECK(saveEncrypted(path, toJsonBytes(QJsonObject{{"schema", 1}, {"accounts", array}})));

        Store store(path);
        store.setLegacyPath(scratch / L"missing-legacy-b.dat");
        const auto result = store.load();
        CHECK(result.ok && result.accounts.size() == 1);
        CHECK(result.accounts[0].stoken == "stoken-10002");

        std::string error;
        CHECK(store.save(result.accounts, error));
        CHECK(readDecryptedJson(path).value("schema").toInt() == 2);
    }

    // 3. .bak：第二次保存前备份上一份（仅一代）。
    {
        const std::filesystem::path path = scratch / L"bak.dat";
        const std::filesystem::path backup = scratch / L"bak.dat.bak";
        Store store(path);
        store.setLegacyPath(scratch / L"missing-legacy-c.dat");
        std::string error;
        CHECK(store.save({official()}, error));
        CHECK(!std::filesystem::exists(backup)); // 首次保存前无文件可备份
        CHECK(store.save({official("10009")}, error));
        CHECK(std::filesystem::exists(backup));
        const QJsonObject backupRoot = readDecryptedJson(backup);
        CHECK(backupRoot.value("accounts").toArray().at(0).toObject().value("uid").toString() ==
              "10001");
    }

    // 4. B 服账号 v2 往返：access_key 落盘、官服字段不落 B 服条目。
    {
        const std::filesystem::path path = scratch / L"v2-bili.dat";
        Store store(path);
        store.setLegacyPath(scratch / L"missing-legacy-d.dat");
        std::string error;
        CHECK(store.save({bilibili()}, error));
        const auto result = store.load();
        CHECK(result.ok && result.accounts.size() == 1);
        CHECK(result.accounts[0].channel == Channel::Bilibili);
        CHECK(result.accounts[0].accessKey == "access-key-90001");
        CHECK(result.accounts[0].stoken.empty() && result.accounts[0].mid.empty());
        const QJsonObject item =
            readDecryptedJson(path).value("accounts").toArray().at(0).toObject();
        CHECK(item.contains("access_key") && item.contains("open_id_cache"));
        CHECK(!item.contains("mid") && !item.contains("stoken"));
    }

    // 5. 渠道分支校验（load 阶段 fail-closed）：
    //    5a. B 服缺 access_key（save 可产生）→ 拒绝；
    //    5b. B 服带 stoken / 5c. 官服带 access_key（save 按渠道选择性写盘，串味
    //        只能来自手工构造的文件）→ 拒绝。
    {
        Account noKey = bilibili();
        noKey.accessKey.clear();
        {
            const std::filesystem::path path = scratch / L"invalid-0";
            Store store(path);
            store.setLegacyPath(scratch / L"missing-legacy-e.dat");
            std::string error;
            CHECK(store.save({noKey}, error));
            const auto result = store.load();
            CHECK(result.damaged);
            CHECK(result.error.find("凭据不完整") != std::string::npos);
            std::filesystem::remove(path);
        }
        // 5b：B 服条目携带 stoken（手工构造 schema-2 文件）。
        {
            QJsonObject item{{"id", "99999999-8888-7777-6666-555555555555"},
                             {"uid", "90001"},
                             {"channel", "bilibili"},
                             {"access_key", "access-key-90001"},
                             {"stoken", "stoken-leak"}};
            QJsonArray array;
            array.append(item);
            const std::filesystem::path path = scratch / L"invalid-1";
            CHECK(saveEncrypted(path, toJsonBytes(QJsonObject{{"schema", 2}, {"accounts", array}})));
            Store store(path);
            store.setLegacyPath(scratch / L"missing-legacy-g.dat");
            const auto result = store.load();
            CHECK(result.damaged);
            CHECK(result.error.find("不应包含官服凭据") != std::string::npos);
            std::filesystem::remove(path);
        }
        // 5c：官服条目携带 access_key（手工构造 schema-2 文件）。
        {
            QJsonObject item{{"id", "11111111-2222-3333-4444-555555555555"},
                             {"uid", "10003"},
                             {"channel", "official"},
                             {"mid", "mid-10003"},
                             {"stoken", "stoken-10003"},
                             {"access_key", "access-key-leak"}};
            QJsonArray array;
            array.append(item);
            const std::filesystem::path path = scratch / L"invalid-2";
            CHECK(saveEncrypted(path, toJsonBytes(QJsonObject{{"schema", 2}, {"accounts", array}})));
            Store store(path);
            store.setLegacyPath(scratch / L"missing-legacy-h.dat");
            const auto result = store.load();
            CHECK(result.damaged);
            CHECK(result.error.find("不应包含 B 服凭据") != std::string::npos);
            std::filesystem::remove(path);
        }
    }

    // 6. 去重键 uid + channel：同 uid 不同渠道共存，完全重复保留第一份。
    {
        const std::filesystem::path path = scratch / L"dedup.dat";
        Store store(path);
        store.setLegacyPath(scratch / L"missing-legacy-f.dat");
        std::string error;
        CHECK(store.save({official("10001"), bilibili("10001"), official("10001")}, error));
        const auto result = store.load();
        CHECK(result.ok && result.accounts.size() == 2);
        CHECK(result.accounts[0].channel == Channel::Official);
        CHECK(result.accounts[1].channel == Channel::Bilibili);
    }

    // 7. 0.4.x 旧位置迁移：新位置无文件 + 旧位置有 → 复制、加载成功后清退旧文件
    //    与空目录（不留残渣）。
    {
        const std::filesystem::path legacyDir = scratch / L"legacy-dir";
        std::filesystem::create_directories(legacyDir);
        const std::filesystem::path legacy = legacyDir / L"accounts.dat";
        QJsonObject item{{"id", "11111111-2222-3333-4444-555555555555"},
                         {"uid", "10002"},
                         {"mid", "m-legacy"},
                         {"stoken", "s-legacy"},
                         {"channel", "official"},
                         {"created_at", 1000.0}};
        QJsonArray array;
        array.append(item);
        CHECK(saveEncrypted(legacy, toJsonBytes(QJsonObject{{"schema", 1}, {"accounts", array}})));

        const std::filesystem::path path = scratch / L"migrated.dat";
        Store store(path);
        store.setLegacyPath(legacy);
        const auto result = store.load();
        CHECK(result.ok && result.accounts.size() == 1);
        CHECK(result.accounts[0].stoken == "s-legacy");
        CHECK(!std::filesystem::exists(legacy));
        CHECK(!std::filesystem::exists(legacyDir)); // 空目录一并清退
    }

    // 8. 已有便携库与旧库内容不同时，保留两个文件；同一文件的路径别名也不能删。
    {
        const auto path = scratch / L"portable.dat";
        const auto legacy = scratch / L"independent.dat";
        Store store(path);
        std::string error;
        CHECK(store.save({official("10004")}, error));
        CHECK(Store(legacy).save({bilibili("90004")}, error));
        store.setLegacyPath(legacy);
        const auto current = store.load();
        CHECK(current.ok && current.accounts.size() == 1 && current.accounts[0].uid == "10004");
        const auto previous = Store(legacy).load();
        CHECK(previous.ok && previous.accounts.size() == 1 && previous.accounts[0].uid == "90004");

        store.setLegacyPath(scratch / L"." / L"portable.dat");
        CHECK(store.load().ok);
        CHECK(std::filesystem::exists(path));
    }

    // 9. 目标父目录不存在使复制失败，不能把失败伪装成首次启动的空库。
    {
        const auto legacy = scratch / L"copy-source.dat";
        std::string error;
        CHECK(Store(legacy).save({official()}, error));
        Store store(scratch / L"missing-dir" / L"new.dat");
        store.setLegacyPath(legacy);
        const auto result = store.load();
        CHECK(!result.ok && !result.missing && !result.damaged && !result.error.empty());
        CHECK(std::filesystem::exists(legacy));
    }

    // 10. 复制成功但内容不可用时保留迁移源。高版本库不能按损坏隔离。
    for (int schema : {2, 3}) {
        const auto legacy = scratch / (L"legacy-v" + std::to_wstring(schema));
        const auto path = scratch / (L"copied-v" + std::to_wstring(schema));
        const QJsonObject root{{"schema", schema}, {"accounts", QJsonArray{false}}};
        CHECK(saveEncrypted(legacy, toJsonBytes(root)));
        Store store(path);
        store.setLegacyPath(legacy);
        const auto result = store.load();
        CHECK(!result.ok && !result.missing && !result.error.empty());
        CHECK(result.damaged == (schema == 2));
        CHECK(std::filesystem::exists(legacy) && std::filesystem::exists(path));
    }

    // 11. 另一个进程占用文件不代表内容损坏。
    {
        const auto path = scratch / L"locked.dat";
        Store store(path);
        std::string error;
        CHECK(store.save({official()}, error));
        UniqueHandle lock(CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                                      FILE_ATTRIBUTE_NORMAL, nullptr));
        CHECK(lock.valid());
        const auto result = store.load();
        CHECK(!result.ok && !result.damaged && !result.missing);
        CHECK(lock.close() && store.load().ok);
    }

    // 12. 只修改当前测试进程环境。自检入口和桌面入口应选择同一目录。
    {
        const auto data = scratch / L"数据目录";
        const auto legacy = scratch / L"兼容目录";
        CHECK(_wputenv_s(L"BH3_VAULT_DIR", legacy.c_str()) == 0);
        CHECK(_wputenv_s(L"BH3_DATA_DIR", data.c_str()) == 0);
        data_dir::Options options;
        options.envValue = test_support::utf8(data.wstring());
        const auto selected = data_dir::resolve(options);
        std::string error;
        CHECK(Store::pathForDataDir(selected, error) == data / L"accounts.dat");
        CHECK(Store::defaultPath(error) == data / L"accounts.dat");
        CHECK(error.empty() && !std::filesystem::exists(legacy));

        options.envValue = "relative";
        options.exeDir = test_support::utf8(scratch.wstring());
        const auto fallback = data_dir::resolve(options);
        CHECK(fallback.source == data_dir::Source::ExeData);
        CHECK(Store::pathForDataDir(fallback, error) == legacy / L"accounts.dat");
        CHECK(error.empty());

        CHECK(_wputenv_s(L"BH3_VAULT_DIR", L"//server/share") == 0);
        CHECK(Store::pathForDataDir(fallback, error).empty() && !error.empty());
        CHECK(_wputenv_s(L"BH3_VAULT_DIR", L"") == 0);
        CHECK(Store::pathForDataDir(fallback, error) == scratch / L"data" / L"accounts.dat");
        CHECK(error.empty());
        CHECK(Store::pathForDataDir({}, error).empty() && !error.empty());
    }

    test_support::removeScratchDir(scratch);
    std::puts("Store tests passed (synthetic data only)");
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
