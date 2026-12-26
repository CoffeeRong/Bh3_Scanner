#include "account/store.hpp"

#include "account_vault.hpp"
#include "data_dir.hpp"
#include "dpapi.hpp"
#include "util/random.hpp"
#include "util/secret.hpp"
#include "util/text.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QString>

#include <cctype>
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
constexpr int kSchema = 2;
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

// path → UTF-8（与 data_dir::pathFromUtf8 互逆；日志/调试用）。
std::string pathToUtf8(const std::filesystem::path& path) {
    const auto native = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(native.c_str()), native.size());
}

std::int64_t toTimestamp(const QJsonValue& value) {
    if (!value.isDouble()) return 0;
    const double number = value.toDouble();
    if (!(number > 0) || number > 4102444800.0) return 0; // year 2100
    return static_cast<std::int64_t>(number);
}

bool parseAccount(const QJsonObject& object, Account& out, std::string& error) {
    out.uid = text::trim(object.value("uid").toString().toStdString(), 32);
    if (!text::isDigits(out.uid, 20)) { error = "账号标识无效"; return false; }
    const std::string channel = object.value("channel").toString().toStdString();
    out.channel = channel == "bilibili" ? Channel::Bilibili : Channel::Official;
    if (out.channel == Channel::Bilibili) {
        // B 服：access_key 是唯一长期凭据；官服字段必须为空（fail-closed）。
        out.mid = text::trim(object.value("mid").toString().toStdString(), 128);
        out.stoken = text::trim(object.value("stoken").toString().toStdString(), 4096);
        out.accessKey = text::trim(object.value("access_key").toString().toStdString(), 128);
        out.openIdCache = text::trim(object.value("open_id_cache").toString().toStdString(), 128);
        out.comboIdCache = text::trim(object.value("combo_id_cache").toString().toStdString(), 128);
        out.verifiedAt = toTimestamp(object.value("verified_at"));
        if (!out.mid.empty() || !out.stoken.empty()) {
            error = "B 服账号不应包含官服凭据";
            return false;
        }
        if (out.accessKey.empty() || !text::isPrintableSecret(out.accessKey)) {
            error = "B 服账号凭据不完整";
            return false;
        }
    } else {
        // 官服：mid/stoken 必需；v2 起官服条目携带 B 服字段视为损坏（fail-closed）。
        out.mid = text::trim(object.value("mid").toString().toStdString(), 128);
        out.stoken = text::trim(object.value("stoken").toString().toStdString(), 4096);
        if (object.contains("access_key") &&
            !text::trim(object.value("access_key").toString().toStdString(), 128).empty()) {
            error = "官服账号不应包含 B 服凭据";
            return false;
        }
        if (out.mid.empty() || !text::isPrintableSecret(out.mid, 128)) { error = "账号凭据不完整"; return false; }
        if (!text::isPrintableSecret(out.stoken)) { error = "账号凭据不完整"; return false; }
    }
    out.id = text::trim(object.value("id").toString().toStdString(), 64);
    if (!validAccountId(out.id)) out.id = random::uuidV4();
    if (out.id.empty()) { error = "无法生成账号标识"; return false; }
    out.nickname = text::sanitize(object.value("nickname").toString().toStdString(), 64);
    out.note = text::sanitize(object.value("note").toString().toStdString(), 120);
    out.createdAt = toTimestamp(object.value("created_at"));
    out.lastLoginAt = toTimestamp(object.value("last_login_at"));
    if (out.createdAt == 0) out.createdAt = text::nowSeconds();
    return true;
}
} // namespace

std::filesystem::path Store::pathForDataDir(const data_dir::Result& dataDir, std::string& error) {
    error.clear();
    // 只在新版环境变量未生效时兼容 0.4.x 的独立账号库设置。
    if (dataDir.source != data_dir::Source::EnvOverride) {
        const auto legacy = qEnvironmentVariable("BH3_VAULT_DIR").toStdString();
        if (!legacy.empty()) {
            if (!data_dir::isValidOverride(legacy)) {
                error = "BH3_VAULT_DIR 必须是盘符绝对路径，不接受 UNC 或设备路径";
                return {};
            }
            if (!data_dir::defaultProbe(legacy)) {
                error = "BH3_VAULT_DIR 指定的目录不可写";
                return {};
            }
            return data_dir::pathFromUtf8(legacy) / L"accounts.dat";
        }
    }
    if (dataDir.directory.empty()) {
        error = "无法创建数据目录（三层位置均不可写）";
        return {};
    }
    return data_dir::pathFromUtf8(dataDir.directory) / L"accounts.dat";
}

// 命令行自检没有 QApplication，使用系统路径并复用桌面程序的目录选择规则。
std::filesystem::path Store::defaultPath(std::string& error) {
    data_dir::Options options;
    options.envValue = qEnvironmentVariable("BH3_DATA_DIR").toStdString();

    std::wstring exePath(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));
    if (length > 0 && length < exePath.size()) {
        exePath.resize(length);
        options.exeDir = pathToUtf8(std::filesystem::path(exePath).parent_path());
    }

    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &raw)) && raw) {
        options.appDataBase = pathToUtf8(raw);
    }
    CoTaskMemFree(raw);
    return pathForDataDir(data_dir::resolve(options), error);
}

void Store::setLegacyPath(const std::filesystem::path& path) {
    legacyPath_ = path;
}

Store::Store(std::filesystem::path file) : file_(std::move(file)) {}

StoreResult Store::load() {
    StoreResult result;
    std::error_code ec;
    const bool fileExists = std::filesystem::exists(file_, ec);
    if (ec) {
        result.error = "无法访问账号数据文件";
        return result;
    }

    // 两处可能是独立的账号库。目标存在时不访问旧库，复制失败不能当空库启动。
    if (!fileExists) {
        if (legacyPath_.empty() || legacyPath_ == file_ || !std::filesystem::exists(legacyPath_, ec)) {
            if (ec) {
                result.error = "无法访问旧账号库";
            } else {
                result.ok = true;
                result.missing = true;
            }
            return result;
        }
        if (!std::filesystem::copy_file(legacyPath_, file_, std::filesystem::copy_options::none, ec)) {
            result.error = "无法迁移旧账号库，已保留原文件";
            return result;
        }
    }

    DpapiResult encrypted = loadEncrypted(file_);
    if (!encrypted) {
        // 文件占用、权限不足等读取失败不能作为损坏隔离的依据。
        // CryptUnprotectData also returns ERROR_INVALID_PARAMETER for a truncated blob.
        result.damaged = encrypted.error == ERROR_INVALID_DATA ||
                         encrypted.error == ERROR_INVALID_PARAMETER;
        result.error = "无法读取或解密账号数据（Win32 " + std::to_string(encrypted.error) + "）";
        return result;
    }
    if (encrypted.bytes.size() > kMaxDocumentBytes) {
        clearSensitive(encrypted.bytes);
        result.damaged = true;
        result.error = "账号数据超出预期大小";
        return result;
    }
    QByteArray json(reinterpret_cast<const char*>(encrypted.bytes.data()),
                    static_cast<int>(encrypted.bytes.size()));
    clearSensitive(encrypted.bytes);
    QJsonParseError parse{};
    const QJsonDocument document = QJsonDocument::fromJson(json, &parse);
    // 整改 §9.1 #7：解密后的 JSON 缓冲区（含凭据明文）解析完即覆写。
    if (!json.isEmpty()) SecureZeroMemory(json.data(), static_cast<std::size_t>(json.size()));
    if (parse.error != QJsonParseError::NoError || !document.isObject()) {
        result.damaged = true;
        result.error = "账号数据格式损坏";
        return result;
    }
    const QJsonObject root = document.object();
    // schema 1（0.4.x，全官服）与 2（B 服字段）都可读；写入时统一升为 2。
    const auto schema = root.value("schema").toInteger(-1);
    if (schema > kSchema) {
        result.error = "账号数据版本较新，请升级程序";
        return result;
    }
    if (schema != 1 && schema != 2) {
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
        if (!item.isObject()) {
            result.damaged = true;
            result.error = "账号条目格式错误";
            return result;
        }
        Account account;
        std::string error;
        if (!parseAccount(item.toObject(), account, error)) {
            result.damaged = true;
            result.error = error;
            secret::clear(account.stoken);
            secret::clear(account.accessKey);
            return result;
        }
        const std::string key = account.uid + "|" + std::to_string(static_cast<int>(account.channel));
        if (!seen.emplace(key, true).second) {
            secret::clear(account.stoken); // duplicate entry, keep the first
            secret::clear(account.accessKey);
            continue;
        }
        result.accounts.push_back(std::move(account));
    }
    result.ok = true;
    // 仅清理本次复制并完整验证过的迁移源。以后启动时无法证明两处数据仍然一致。
    if (!fileExists) {
        if (std::filesystem::remove(legacyPath_, ec)) {
            std::filesystem::remove(legacyPath_.parent_path(), ec); // 仅删除空目录
        } else if (ec) {
            result.legacyCleanup = "账号库迁移成功，旧文件未能删除，请核对后手动清理。";
        }
    }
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
        item.insert("nickname", QString::fromStdString(account.nickname));
        item.insert("note", QString::fromStdString(account.note));
        item.insert("channel", QString::fromStdString(
                                  account.channel == Channel::Bilibili ? "bilibili" : "official"));
        item.insert("created_at", static_cast<double>(account.createdAt));
        item.insert("last_login_at", static_cast<double>(account.lastLoginAt));
        if (account.channel == Channel::Bilibili) {
            item.insert("access_key", QString::fromStdString(account.accessKey));
            item.insert("open_id_cache", QString::fromStdString(account.openIdCache));
            item.insert("combo_id_cache", QString::fromStdString(account.comboIdCache));
            item.insert("verified_at", static_cast<double>(account.verifiedAt));
        } else {
            item.insert("mid", QString::fromStdString(account.mid));
            item.insert("stoken", QString::fromStdString(account.stoken));
        }
        list.append(item);
    }
    QJsonObject root;
    root.insert("schema", kSchema);
    root.insert("accounts", list);
    QByteArray json = QJsonDocument(root).toJson(QJsonDocument::Compact);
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

    // D-6：覆盖前把当前文件留一份 .bak（仅一代）。复制失败不阻塞保存——
    // 宁可没有备份也不能让旧账号在新写入失败时丢两份。
    std::error_code backupEc;
    if (std::filesystem::exists(file_, backupEc)) {
        std::filesystem::path backup = file_;
        backup += L".bak";
        std::filesystem::copy_file(file_, backup,
                                   std::filesystem::copy_options::overwrite_existing, backupEc);
    }

    const auto* bytes = reinterpret_cast<const unsigned char*>(json.constData());
    const VaultResult written =
        saveEncrypted(file_, std::span<const unsigned char>(bytes, static_cast<std::size_t>(json.size())));
    // 整改 §9.1 #7：序列化缓冲区（含 stoken/access_key 明文）写盘后覆写再释放。
    if (!json.isEmpty()) SecureZeroMemory(json.data(), static_cast<std::size_t>(json.size()));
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
