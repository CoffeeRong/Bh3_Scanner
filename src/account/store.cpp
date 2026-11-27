#include "account/store.hpp"

#include "account_vault.hpp"
#include "dpapi.hpp"
#include "util/random.hpp"
#include "util/secret.hpp"
#include "util/text.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QString>

#include <algorithm>
#include <chrono>
#include <map>
#include <span>
#include <system_error>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shlobj.h>

namespace scanner::account {
namespace {
constexpr int kSchema = 1;
constexpr std::size_t kMaxAccounts = 200;
constexpr std::size_t kMaxDocumentBytes = 4 * 1024 * 1024;

bool validAccountId(std::string_view id) {
    if (id.size() != 36) return false;
    for (std::size_t i = 0; i < id.size(); ++i) {
        const char c = id[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!std::isxdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    return true;
}

std::int64_t toTimestamp(const QJsonValue& value) {
    if (!value.isDouble()) return 0;
    const double number = value.toDouble();
    if (!(number > 0) || number > 4102444800.0) return 0; // year 2100
    return static_cast<std::int64_t>(number);
}

bool parseAccount(const QJsonObject& object, Account& out, std::string& error) {
    out.uid = text::trim(object.value("uid").toString().toStdString(), 32);
    out.mid = text::trim(object.value("mid").toString().toStdString(), 128);
    out.stoken = text::trim(object.value("stoken").toString().toStdString(), 4096);
    if (!text::isDigits(out.uid, 20)) { error = "账号标识无效"; return false; }
    if (out.mid.empty() || !text::isPrintableSecret(out.mid, 128)) { error = "账号凭据不完整"; return false; }
    if (!text::isPrintableSecret(out.stoken)) { error = "账号凭据不完整"; return false; }
    out.id = text::trim(object.value("id").toString().toStdString(), 64);
    if (!validAccountId(out.id)) out.id = random::uuidV4();
    if (out.id.empty()) { error = "无法生成账号标识"; return false; }
    out.nickname = text::sanitize(object.value("nickname").toString().toStdString(), 64);
    out.note = text::sanitize(object.value("note").toString().toStdString(), 120);
    const std::string channel = object.value("channel").toString().toStdString();
    out.channel = channel == "bilibili" ? Channel::Bilibili : Channel::Official;
    out.createdAt = toTimestamp(object.value("created_at"));
    out.lastLoginAt = toTimestamp(object.value("last_login_at"));
    if (out.createdAt == 0) out.createdAt = text::nowSeconds();
    return true;
}
} // namespace

std::filesystem::path Store::defaultPath(std::string& error) {
    // Escape hatch: security software sometimes blocks unknown executables from
    // creating directories under AppData (火绒, observed 2026-11-28). Pointing
    // BH3_VAULT_DIR at any writable directory moves the vault there.
    char vaultOverride[MAX_PATH] = {};
    const DWORD overrideLength =
        GetEnvironmentVariableA("BH3_VAULT_DIR", vaultOverride, sizeof(vaultOverride));
    if (overrideLength > 0 && overrideLength < sizeof(vaultOverride)) {
        std::filesystem::path base(vaultOverride);
        if (base.is_relative()) {
            error = "BH3_VAULT_DIR 必须是绝对路径";
            return {};
        }
        std::error_code ec;
        create_directories(base, ec);
        if (ec) {
            error = "无法创建 BH3_VAULT_DIR 指定的目录";
            return {};
        }
        return base / L"accounts.dat";
    }

    PWSTR raw = nullptr;
    const HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr, &raw);
    if (FAILED(hr) || !raw) {
        if (raw) CoTaskMemFree(raw);
        error = "无法定位本地应用数据目录";
        return {};
    }
    std::filesystem::path base(raw);
    CoTaskMemFree(raw);
    return base / L"Bh3_Scanner" / L"accounts.dat";
}

Store::Store(std::filesystem::path file) : file_(std::move(file)) {}

StoreResult Store::load() {
    StoreResult result;
    std::error_code ec;
    if (!std::filesystem::exists(file_, ec)) {
        if (ec) {
            result.error = "无法访问账号数据文件";
            return result;
        }
        result.ok = true;
        result.missing = true;
        return result;
    }
    DpapiResult encrypted = loadEncrypted(file_);
    if (!encrypted) {
        result.damaged = true;
        result.error = "无法解密账号数据（Win32 " + std::to_string(encrypted.error) + "）";
        return result;
    }
    if (encrypted.bytes.size() > kMaxDocumentBytes) {
        clearSensitive(encrypted.bytes);
        result.damaged = true;
        result.error = "账号数据超出预期大小";
        return result;
    }
    const QByteArray json(reinterpret_cast<const char*>(encrypted.bytes.data()),
                          static_cast<int>(encrypted.bytes.size()));
    clearSensitive(encrypted.bytes);
    QJsonParseError parse{};
    const QJsonDocument document = QJsonDocument::fromJson(json, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) {
        result.damaged = true;
        result.error = "账号数据格式损坏";
        return result;
    }
    const QJsonObject root = document.object();
    if (root.value("schema").toInt(-1) != kSchema) {
        result.damaged = true;
        result.error = "账号数据版本不受支持";
        return result;
    }
    const QJsonValue list = root.value("accounts");
    if (!list.isArray()) {
        result.damaged = true;
        result.error = "账号数据缺少列表";
        return result;
    }
    std::map<std::string, bool> seen;
    const QJsonArray array = list.toArray();
    if (array.size() > static_cast<int>(kMaxAccounts)) {
        result.damaged = true;
        result.error = "账号数量超出上限";
        return result;
    }
    for (const QJsonValue& item : array) {
        if (!item.isObject()) continue;
        Account account;
        std::string error;
        if (!parseAccount(item.toObject(), account, error)) {
            result.damaged = true;
            result.error = error;
            secret::clear(account.stoken);
            return result;
        }
        const std::string key = account.uid + "|" + std::to_string(static_cast<int>(account.channel));
        if (!seen.emplace(key, true).second) {
            secret::clear(account.stoken); // duplicate entry, keep the first
            continue;
        }
        result.accounts.push_back(std::move(account));
    }
    result.ok = true;
    return result;
}

bool Store::save(const std::vector<Account>& accounts, std::string& error) const {
    if (accounts.size() > kMaxAccounts) {
        error = "账号数量超出上限";
        return false;
    }
    QJsonArray list;
    for (const Account& account : accounts) {
        QJsonObject item;
        item.insert("id", QString::fromStdString(account.id));
        item.insert("uid", QString::fromStdString(account.uid));
        item.insert("mid", QString::fromStdString(account.mid));
        item.insert("stoken", QString::fromStdString(account.stoken));
        item.insert("nickname", QString::fromStdString(account.nickname));
        item.insert("note", QString::fromStdString(account.note));
        item.insert("channel", QString::fromStdString(
                                  account.channel == Channel::Bilibili ? "bilibili" : "official"));
        item.insert("created_at", static_cast<double>(account.createdAt));
        item.insert("last_login_at", static_cast<double>(account.lastLoginAt));
        list.append(item);
    }
    QJsonObject root;
    root.insert("schema", kSchema);
    root.insert("accounts", list);
    const QByteArray json = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (json.size() > static_cast<int>(kMaxDocumentBytes)) {
        error = "账号数据过大";
        return false;
    }

    std::error_code ec;
    if (!file_.parent_path().empty()) {
        std::filesystem::create_directories(file_.parent_path(), ec);
        if (ec) {
            error = "无法创建账号数据目录";
            return false;
        }
    }
    const auto* bytes = reinterpret_cast<const unsigned char*>(json.constData());
    const VaultResult written =
        saveEncrypted(file_, std::span<const unsigned char>(bytes, static_cast<std::size_t>(json.size())));
    if (!written) {
        error = "保存账号数据失败（Win32 " + std::to_string(written.error) + "）";
        return false;
    }
    return true;
}

std::filesystem::path Store::quarantine() const {
    const auto stamp = std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count();
    std::filesystem::path target = file_;
    target += L".corrupt-" + std::to_wstring(stamp);
    std::error_code ec;
    std::filesystem::rename(file_, target, ec);
    if (ec) return {};
    return target;
}
} // namespace scanner::account
