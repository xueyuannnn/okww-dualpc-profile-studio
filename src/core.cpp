#include "core.h"
#include <bcrypt.h>
#include <fstream>
#include <iomanip>
#include <sddl.h>
#include <set>
#include <shlobj.h>
#include <sstream>
namespace studio {
void require(bool value, const std::string &message) {
    if (!value)
        throw std::runtime_error(message);
}
std::string utf8(const std::wstring &s) {
    if (s.empty())
        return {};
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0, nullptr,
                                nullptr);
    require(n > 0, "Invalid Unicode");
    std::string r(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), n, nullptr, nullptr);
    return r;
}
std::wstring wide(const std::string &s) {
    if (s.empty())
        return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    require(n > 0, "Invalid UTF-8");
    std::wstring r(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), n);
    return r;
}
std::wstring errorText(DWORD e) {
    wchar_t *p = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                       FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, e, 0, (wchar_t *)&p, 0, nullptr);
    std::wstring s = p ? p : L"Unknown error";
    if (p)
        LocalFree(p);
    return s + L" (" + std::to_wstring(e) + L")";
}
std::string readFile(const fs::path &path) {
    std::ifstream f(path, std::ios::binary);
    require(bool(f), "无法读取文件: " + utf8(path.wstring()));
    std::string s((std::istreambuf_iterator<char>(f)), {});
    require(s.size() <= 64 * 1024 * 1024, "配置/备份文件超过 64 MiB 上限");
    return s;
}
void atomicWrite(const fs::path &path, const std::string &data) {
    fs::create_directories(path.parent_path());
    auto temp = path;
    temp += L".writing";
    HANDLE h =
        CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    require(h != INVALID_HANDLE_VALUE, "无法创建临时文件: " + utf8(errorText()));
    DWORD n = 0;
    bool ok =
        WriteFile(h, data.data(), (DWORD)data.size(), &n, nullptr) && n == data.size() && FlushFileBuffers(h);
    auto e = GetLastError();
    CloseHandle(h);
    require(ok, "写入备份失败: " + utf8(errorText(e)));
    require(MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0,
            "无法提交文件: " + utf8(errorText()));
}
std::string hex(const void *data, size_t size) {
    const char *c = "0123456789abcdef";
    std::string r;
    r.reserve(size * 2);
    auto p = (const unsigned char *)data;
    for (size_t i = 0; i < size; i++) {
        r += c[p[i] >> 4];
        r += c[p[i] & 15];
    }
    return r;
}
std::vector<unsigned char> unhex(const std::string &s) {
    require(s.size() % 2 == 0, "备份二进制格式损坏");
    std::vector<unsigned char> r(s.size() / 2);
    auto digit = [](char c) {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        throw std::runtime_error("备份十六进制格式损坏");
    };
    for (size_t i = 0; i < r.size(); i++)
        r[i] = (unsigned char)((digit(s[2 * i]) << 4) | digit(s[2 * i + 1]));
    return r;
}
std::string sha256(const std::string &s) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    require(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0,
            "SHA256 unavailable");
    unsigned char hash[32];
    auto result = BCryptHash(alg, nullptr, 0, (PUCHAR)s.data(), (ULONG)s.size(), hash, sizeof(hash));
    BCryptCloseAlgorithmProvider(alg, 0);
    require(result >= 0, "SHA256 failed");
    return hex(hash, 32);
}
std::string timestamp() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    char b[64];
    sprintf_s(b, "%04u-%02u-%02u_%02u-%02u-%02u-%03u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
              t.wSecond, t.wMilliseconds);
    return b;
}
fs::path dataDirectory() {
    PWSTR p = nullptr;
    require(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p)),
            "LocalAppData unavailable");
    fs::path r = fs::path(p) / L"OKWWProfileStudio";
    CoTaskMemFree(p);
    return r;
}
std::string identity() {
    wchar_t computer[256];
    DWORD n = 256;
    require(GetComputerNameW(computer, &n) != 0, "Computer identity unavailable");
    HANDLE token = nullptr;
    require(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) != 0, "User token unavailable");
    DWORD bytes = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &bytes);
    std::vector<unsigned char> buffer(bytes);
    bool ok = GetTokenInformation(token, TokenUser, buffer.data(), bytes, &bytes) != 0;
    CloseHandle(token);
    require(ok, "User SID unavailable");
    LPWSTR sid = nullptr;
    require(ConvertSidToStringSidW(((TOKEN_USER *)buffer.data())->User.Sid, &sid) != 0,
            "SID conversion failed");
    std::string result = utf8(computer) + "/" + utf8(sid);
    LocalFree(sid);
    wchar_t guid[256] = {};
    DWORD guidBytes = sizeof(guid);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography", L"MachineGuid",
                     RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, guid, &guidBytes) == ERROR_SUCCESS)
        result += "/" + utf8(guid);
    return sha256(result);
}
static Json loadJournal(const fs::path &path) {
    Json envelope = Json::parse(readFile(path));
    require(envelope.at("checksum") == sha256(envelope.at("payload").dump()),
            "备份校验失败，已停止恢复。请保留原文件。");
    return envelope.at("payload");
}
void Session::save() {
    Json envelope = {{"checksum", sha256(journal_.dump())}, {"payload", journal_}};
    atomicWrite(root_ / L"active.json", envelope.dump(2));
}
bool Session::active() const {
    if (!fs::exists(root_ / L"active.json"))
        return false;
    auto j = loadJournal(root_ / L"active.json");
    return j.at("status") != "restored";
}
Json Session::summary() const {
    if (!fs::exists(root_ / L"active.json"))
        return Json::object();
    return loadJournal(root_ / L"active.json");
}
static Operation decode(const Json &j) {
    Operation o;
    o.label = j.at("label");
    o.kind = j.at("kind");
    o.target = j.at("target");
    o.before = j.at("before");
    o.after = j.at("after");
    return o;
}
void Session::apply(std::vector<Operation> ops, const std::string &scenario,
                    std::function<void(const std::string &)> log, std::function<void()> protection) {
    require(!active(), "已有未恢复的配置。请先恢复，原备份不会被覆盖。");
    require(!ops.empty(), "没有可应用的设置，请先选择配置项目。");
    journal_ = {{"version", 1},
                {"owner", system_.owner()},
                {"id", timestamp() + "-" + std::to_string(GetCurrentProcessId())},
                {"scenario", scenario},
                {"status", "preparing"},
                {"displayConfirmed", false},
                {"operations", Json::array()}};
    for (auto &o : ops) {
        if (dynamic_cast<WindowsSystem *>(&system_) && o.before != o.after) {
            if (o.kind == "file" && o.target.value("okww", false))
                require(!okwwRunning(wide(o.target.at("path"))), "应用前请先退出 OKWW（包括托盘）。");
            if (o.kind == "db" || o.kind == "display" ||
                (o.kind == "file" && fs::path(wide(o.target.at("path"))).filename() == L"GameUserSettings.ini"))
                require(!gameRunning(), "写入游戏设置或切换显示前请先退出鸣潮。");
        }
        auto current = system_.read(o);
        require(o.before.is_null() || o.before == current,
                "预览后配置已发生变化，请重新预览：" + o.label);
        o.before = current;
        journal_["operations"].push_back({{"label", o.label},
                                          {"kind", o.kind},
                                          {"target", o.target},
                                          {"before", o.before},
                                          {"after", o.after},
                                          {"state", "pending"}});
    }
    save(); // Complete journal is durably committed before any setting is written.
    std::set<std::wstring> backed;
    for (auto &o : ops)
        if (o.kind == "db" && dynamic_cast<WindowsSystem *>(&system_) != nullptr) {
            auto p = wide(o.target.at("path"));
            if (backed.insert(p).second) {
                fs::path out = root_ / L"history" / wide(journal_["id"]) /
                               (L"LocalStorage-" + std::to_wstring(backed.size()) + L".db");
                fs::create_directories(out.parent_path());
                Database db(p);
                db.backup(out);
            }
        }
    journal_["status"] = "applying";
    save();
    try {
        if (protection)
            protection();
        for (size_t i = 0; i < ops.size(); i++) {
            auto &entry = journal_["operations"][i];
            if (ops[i].before == ops[i].after) {
                entry["state"] = "unchanged";
                save();
                continue;
            }
            require(system_.read(ops[i]) == ops[i].before,
                    "检测到设置在备份后被其他程序修改：" + ops[i].label);
            entry["state"] = "writing";
            save();
            if (log)
                log("正在应用 · " + ops[i].label);
            system_.write(ops[i], ops[i].after);
            entry["applied"] = system_.read(ops[i]);
            // Non-display writes must round-trip exactly; display requests resolve into a fresh CCD snapshot.
            require(ops[i].kind == "display" || entry["applied"] == ops[i].after,
                    "设置回读不一致：" + ops[i].label);
            entry["state"] = "done";
            save();
        }
        journal_["status"] = "active";
        save();
        if (log)
            log("配置完成 · 原设置已备份");
    } catch (const std::exception &e) {
        std::string reason = e.what();
        if (log)
            log("应用中断，正在撤销 · " + reason);
        restore(log, true);
        throw std::runtime_error(reason);
    }
}
bool Session::restore(std::function<void(const std::string &)> log, bool recovery) {
    require(fs::exists(root_ / L"active.json"), "没有找到配置备份");
    journal_ = loadJournal(root_ / L"active.json");
    require(journal_.at("version") == 1, "不支持的备份版本");
    require(journal_.at("owner") == system_.owner(),
            "此备份属于另一台电脑或另一个 Windows 用户，不能在这里恢复。");
    if (journal_.at("status") == "restored")
        return true;
    if (!recovery && dynamic_cast<WindowsSystem *>(&system_) != nullptr) {
        for (auto &entry : journal_.at("operations")) {
            if (entry.at("state") == "unchanged" || entry.at("state") == "restored" ||
                entry.at("state") == "pending") continue;
            if (entry.at("kind") == "db")
                require(!gameRunning(), "请先退出鸣潮，再恢复游戏设置；本次尚未写入任何恢复项目。");
            if (entry.at("kind") == "file" && entry.at("target").value("okww", false))
                require(!okwwRunning(wide(entry.at("target").at("path"))),
                        "请先退出 OKWW（包括托盘）再恢复；本次尚未写入任何恢复项目。");
        }
    }
    journal_["status"] = "restoring";
    save();
    bool success = true;
    for (auto it = journal_["operations"].rbegin(); it != journal_["operations"].rend(); ++it) {
        auto &entry = *it;
        std::string state = entry.at("state");
        if (state == "pending" || state == "restored" || state == "unchanged")
            continue;
        try {
            Operation o = decode(entry);
            Json current = system_.read(o);
            if (current != o.before) {
                Json expected = entry.value("applied", o.after);
                // A process crash may occur during a multi-part native API write. Recovery retries only that
                // in-flight item.
                require(current == expected || (recovery && state == "writing"),
                        "恢复冲突：该项目被其他程序改动，请查看日志。 " + o.label);
                if (log)
                    log("正在恢复 · " + o.label);
                system_.write(o, o.before);
                require(system_.read(o) == o.before || o.kind == "display", "恢复回读不一致：" + o.label);
            }
            entry["state"] = "restored";
            entry.erase("error");
            save();
        } catch (const std::exception &e) {
            entry["error"] = e.what();
            success = false;
            if (log)
                log(e.what());
            save();
        }
    }
    journal_["status"] = success ? "restored" : "restore-incomplete";
    save();
    if (success) {
        auto archived = root_ / L"history" / wide(journal_.at("id")) / L"session.json";
        atomicWrite(archived, readFile(root_ / L"active.json"));
        if (log)
            log("原设置已恢复 · 历史备份已保留");
    }
    return success;
}
void Session::confirmDisplay() {
    journal_ = loadJournal(root_ / L"active.json");
    require(journal_["status"] == "active", "配置尚未完成");
    journal_["displayConfirmed"] = true;
    save();
}
Json MemorySystem::read(const Operation &op) {
    std::string k = op.kind + op.target.dump();
    if (!state.contains(k))
        state[k] = op.before;
    return state[k];
}
void MemorySystem::write(const Operation &op, const Json &value) {
    writes++;
    if (writes == failAt)
        throw std::runtime_error("injected write failure");
    state[op.kind + op.target.dump()] = value;
}
} // namespace studio
