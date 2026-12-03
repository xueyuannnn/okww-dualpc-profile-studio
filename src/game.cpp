#include "core.h"
#include <algorithm>
#include <shlobj.h>
#include <sstream>
#include <winsqlite/winsqlite3.h>
namespace studio {
Database::Database(const fs::path &path, bool writable) {
    sqlite3 *db = nullptr;
    int e = sqlite3_open_v2(utf8(path.wstring()).c_str(), &db,
                            writable ? SQLITE_OPEN_READWRITE : SQLITE_OPEN_READONLY, nullptr);
    if (e != SQLITE_OK) {
        std::string s = db ? sqlite3_errmsg(db) : "unavailable";
        if (db)
            sqlite3_close(db);
        throw std::runtime_error("无法打开游戏数据库: " + s);
    }
    db_ = db;
    sqlite3_busy_timeout(db, 1500);
}
Database::~Database() {
    if (db_)
        sqlite3_close((sqlite3 *)db_);
}
void Database::exec(const std::string &sql) {
    char *error = nullptr;
    int e = sqlite3_exec((sqlite3 *)db_, sql.c_str(), nullptr, nullptr, &error);
    std::string message = error ? error : "";
    if (error)
        sqlite3_free(error);
    require(e == SQLITE_OK, "数据库事务失败: " + message);
}
std::optional<std::string> Database::get(const std::string &key) {
    sqlite3_stmt *p = nullptr;
    int e =
        sqlite3_prepare_v2((sqlite3 *)db_, "SELECT Value FROM LocalStorage WHERE Key=?1", -1, &p, nullptr);
    require(e == SQLITE_OK, "无法识别 LocalStorage 数据库结构");
    sqlite3_bind_text(p, 1, key.c_str(), -1, SQLITE_TRANSIENT);
    e = sqlite3_step(p);
    if (e == SQLITE_DONE) {
        sqlite3_finalize(p);
        return std::nullopt;
    }
    if (e != SQLITE_ROW) {
        sqlite3_finalize(p);
        throw std::runtime_error("游戏数据库正在使用或读取失败");
    }
    auto text = sqlite3_column_text(p, 0);
    std::string value = text ? (const char *)text : "";
    e = sqlite3_step(p);
    sqlite3_finalize(p);
    require(e == SQLITE_DONE, "发现重复游戏配置键，已停止修改");
    return value;
}
void Database::set(const std::string &key, const std::string &value) {
    exec("BEGIN IMMEDIATE");
    sqlite3_stmt *p = nullptr;
    try {
        require(sqlite3_prepare_v2((sqlite3 *)db_, "UPDATE LocalStorage SET Value=?1 WHERE Key=?2", -1, &p,
                                   nullptr) == SQLITE_OK,
                "无法准备数据库写入");
        sqlite3_bind_text(p, 1, value.c_str(), (int)value.size(), SQLITE_TRANSIENT);
        sqlite3_bind_text(p, 2, key.c_str(), -1, SQLITE_TRANSIENT);
        int e = sqlite3_step(p);
        sqlite3_finalize(p);
        p = nullptr;
        require(e == SQLITE_DONE && sqlite3_changes((sqlite3 *)db_) == 1,
                "游戏配置已变化，拒绝新增或覆盖未知条目");
        exec("COMMIT");
    } catch (...) {
        if (p)
            sqlite3_finalize(p);
        sqlite3_exec((sqlite3 *)db_, "ROLLBACK", nullptr, nullptr, nullptr);
        throw;
    }
}
void Database::backup(const fs::path &path) {
    sqlite3 *dest = nullptr;
    require(sqlite3_open_v2(utf8(path.wstring()).c_str(), &dest, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                            nullptr) == SQLITE_OK,
            "无法创建完整游戏数据库备份");
    sqlite3_backup *b = sqlite3_backup_init(dest, "main", (sqlite3 *)db_, "main");
    if (!b) {
        sqlite3_close(dest);
        throw std::runtime_error("无法初始化一致性数据库备份");
    }
    int e = sqlite3_backup_step(b, -1);
    int f = sqlite3_backup_finish(b);
    sqlite3_close(dest);
    require(e == SQLITE_DONE && f == SQLITE_OK, "游戏数据库备份失败，尚未修改设置");
}
fs::path findGameSaved(const fs::path &selected) {
    if (selected.empty())
        return {};
    fs::path base = fs::absolute(selected);
    if (fs::is_regular_file(base))
        base = base.parent_path();
    for (int i = 0; i < 5 && !base.empty(); i++, base = base.parent_path()) {
        for (auto suffix : {L"", L"Client\\Saved", L"Saved", L"Wuthering Waves Game\\Client\\Saved",
                            L"鸣潮 Game\\Client\\Saved", L"Game\\Client\\Saved"}) {
            auto p = base / suffix;
            if (fs::is_regular_file(p / L"LocalStorage" / L"LocalStorage.db"))
                return fs::weakly_canonical(p);
        }
        if (base == base.root_path())
            break;
    }
    return {};
}
static fs::path scanReg(HKEY hive, const std::wstring &path, int depth) {
    if (depth < 0)
        return {};
    HKEY h = nullptr;
    if (RegOpenKeyExW(hive, path.c_str(), 0, KEY_READ, &h) != 0)
        return {};
    for (auto name : {L"SingleLauncherInstallPath", L"InstallPath", L"GamePath", L"InstallLocation"}) {
        wchar_t value[4096] = {};
        DWORD n = sizeof(value);
        if (RegGetValueW(h, nullptr, name, RRF_RT_REG_SZ, nullptr, value, &n) == 0) {
            auto p = findGameSaved(value);
            if (!p.empty()) {
                RegCloseKey(h);
                return p;
            }
        }
    }
    for (DWORD i = 0;; i++) {
        wchar_t sub[256];
        DWORD n = 256;
        if (RegEnumKeyExW(h, i, sub, &n, nullptr, nullptr, nullptr, nullptr) != 0)
            break;
        auto r = scanReg(hive, path + L"\\" + sub, depth - 1);
        if (!r.empty()) {
            RegCloseKey(h);
            return r;
        }
    }
    RegCloseKey(h);
    return {};
}
fs::path detectGame() {
    for (auto &path : {L"Software\\kurogame\\KRLauncher", L"Software\\Wuthering Waves"}) {
        auto r = scanReg(HKEY_CURRENT_USER, path, 3);
        if (!r.empty())
            return r;
    }
    PWSTR programFiles = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &programFiles))) {
        fs::path folder(programFiles);
        CoTaskMemFree(programFiles);
        auto r = findGameSaved(folder / L"Wuthering Waves");
        if (!r.empty())
            return r;
    }
    for (auto root : {L"C:\\Wuthering Waves", L"D:\\Wuthering Waves", L"D:\\Games\\Wuthering Waves",
                      L"E:\\Games\\Wuthering Waves", L"D:\\鸣潮"}) {
        auto r = findGameSaved(root);
        if (!r.empty())
            return r;
    }
    return {};
}
static std::string trim(std::string s) {
    auto a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
static std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
    return s;
}
static std::string iniText(const std::string &input) {
    if (input.rfind("\xff\xfe", 0) == 0) {
        require(input.size() % 2 == 0, "UTF-16 配置文件损坏");
        std::wstring w((input.size() - 2) / 2, 0);
        memcpy(w.data(), input.data() + 2, input.size() - 2);
        return utf8(w);
    }
    auto text = input.rfind("\xef\xbb\xbf", 0) == 0 ? input.substr(3) : input;
    if (!text.empty())
        wide(text);
    return text;
}
std::string patchIni(const std::string &input, const std::string &section,
                     const std::vector<std::pair<std::string, std::string>> &values) {
    bool unicode = input.rfind("\xff\xfe", 0) == 0;
    bool bom = input.rfind("\xef\xbb\xbf", 0) == 0;
    std::vector<std::string> lines;
    std::istringstream stream(iniText(input));
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        lines.push_back(line);
    }
    size_t start = lines.size(), end = lines.size();
    for (size_t i = 0; i < lines.size(); i++)
        if (lower(trim(lines[i])) == lower("[" + section + "]")) {
            require(start == lines.size(), "存在重复游戏 INI 节，停止自动修改");
            start = i;
            for (size_t n = i + 1; n < lines.size(); n++)
                if (trim(lines[n]).rfind("[", 0) == 0) {
                    end = n;
                    break;
                }
        }
    if (start == lines.size()) {
        lines.push_back("[" + section + "]");
        start = lines.size() - 1;
        end = lines.size();
    }
    for (auto &v : values) {
        bool found = false;
        for (size_t i = start + 1; i < end; i++) {
            auto s = trim(lines[i]);
            auto at = s.find('=');
            if (at != std::string::npos && lower(trim(s.substr(0, at))) == lower(v.first)) {
                lines[i] = v.first + "=" + v.second;
                found = true;
            }
        }
        if (!found) {
            lines.insert(lines.begin() + end, v.first + "=" + v.second);
            end++;
        }
    }
    std::string result;
    for (auto &l : lines)
        result += l + "\r\n";
    if (unicode) {
        auto w = wide(result);
        return std::string("\xff\xfe", 2) + std::string((const char *)w.data(), w.size() * 2);
    }
    return (bom ? "\xef\xbb\xbf" : "") + result;
}
static const char *gameSection = "/Script/Engine.GameUserSettings";
static const char *filterStatus =
    "游戏全局滤镜 · 预设无法从本地配置核实。请在鸣潮「设置 → 图像 → 图像显示模式」选择「全局滤镜」，打开「全局滤镜设置」选择「默认」。";
static std::string hdrStatus(const std::string &content) {
    std::istringstream lines(iniText(content));
    std::string line, value;
    bool inSection = false, seen = false;
    while (std::getline(lines, line)) {
        line = lower(trim(line));
        if (line.empty())
            continue;
        if (line.front() == '[') {
            inSection = line == "[" + lower(gameSection) + "]";
            continue;
        }
        auto at = line.find('=');
        if (inSection && at != std::string::npos && trim(line.substr(0, at)) == "busehdrdisplayoutput") {
            value = trim(line.substr(at + 1));
            seen = true;
        }
    }
    const char *state = !seen ? "尚无记录" :
                        (value == "false" || value == "0") ? "已关闭" :
                        (value == "true" || value == "1") ? "已开启" : "当前值无法识别";
    return std::string("游戏 HDR 输出（GameUserSettings.ini）· ") + state;
}
struct GameSwitch {
    const char *scalar;
    const char *legacy;
    const char *label;
};
static const GameSwitch gameSwitches[] = {
    {"NvidiaSuperSamplingEnable", "KeyNvidiaSuperSamplingEnable", "DLSS 超分辨率"},
    {"NvidiaSuperSamplingFrameGenerate", "KeyNvidiaSuperSamplingFrameGenerate", "DLSS 帧生成"},
};
static std::string switchStatus(const GameSwitch &setting, const std::string &raw, const char *schema) {
    const char *state = raw == "0" ? "已关闭" : raw == "1" ? "已开启" : "编码未知，请在游戏内核对";
    return std::string(setting.label) + "（" + schema + "）· " + state;
}
template <class F>
static void graphicsSwitches(Database &db, Json &legacy, std::vector<std::string> &notes, F planScalar) {
    for (const auto &setting : gameSwitches) {
        auto scalar = db.get(setting.scalar);
        bool hasLegacy = legacy.contains(setting.legacy);
        if (hasLegacy) {
            auto &v = legacy.at(setting.legacy);
            std::string raw = v.is_number_integer() ? v.dump() : "";
            notes.push_back(switchStatus(setting, raw, "画质配置"));
            if (raw == "0" || raw == "1")
                v = 0;
        }
        if (scalar) {
            notes.push_back(switchStatus(setting, *scalar, "独立设置"));
            if (*scalar == "0" || *scalar == "1")
                planScalar(setting.scalar, *scalar, "0", std::string("游戏设置 · 关闭") + setting.label);
        }
        if (!scalar && !hasLegacy)
            notes.push_back(std::string(setting.label) + " · 未找到已适配的设置项，请在游戏内核对。");
    }
    // The menu exposes two movement toggles; the storage-to-menu mapping is not verified.
    auto numericState = [&](const char *key) {
        auto raw = db.get(key);
        if (!raw)
            return std::string("未记录");
        return *raw == "0" || *raw == "1" ? *raw : std::string("编码未知");
    };
    notes.push_back("自动奔跑 · AutoRun=" + numericState("AutoRun") + "，AutoSprint=" + numericState("AutoSprint") +
                    "。请在「设置 → 控制」核对「自动疾跑」与「疾跑维持」均已关闭。");
}
std::vector<std::string> gameGraphicsStatus(const fs::path &saved) {
    std::vector<std::string> status;
    if (saved.empty())
        return {"未找到鸣潮配置目录，无法读取游戏图形设置。", filterStatus};
    try {
        Database db(saved / L"LocalStorage" / L"LocalStorage.db");
        auto original = db.get("GameQualitySetting");
        Json legacy = original ? Json::parse(*original) : Json::object();
        require(legacy.is_object(), "无法识别 GameQualitySetting 结构");
        graphicsSwitches(db, legacy, status, [](const auto &...) {});
    } catch (const std::exception &e) {
        status.push_back(std::string("读取游戏 DLSS / 自动奔跑配置失败 · ") + e.what());
    }
    try {
        auto ini = saved / L"Config" / L"WindowsNoEditor" / L"GameUserSettings.ini";
        status.push_back(hdrStatus(fs::exists(ini) ? readFile(ini) : ""));
    } catch (const std::exception &e) {
        status.push_back(std::string("游戏 HDR 输出配置读取失败 · ") + e.what());
    }
    status.push_back(filterStatus);
    return status;
}
std::vector<Operation> gamePlan(const fs::path &saved, int width, int height, int fps,
                                std::vector<std::string> &notes) {
    require(width >= 1280 && height >= 720 && width * 9 == height * 16,
            "游戏画面必须为至少 1280×720 的 16:9");
    require(fps == 60 || fps == 120, "只支持游戏内 60 / 120 FPS 预设");
    fs::path path = saved / L"LocalStorage" / L"LocalStorage.db";
    Database db(path);
    std::vector<Operation> ops;
    auto add = [&](const std::string &key, const std::string &before, const std::string &value,
                   const std::string &label) {
        Operation op;
        op.label = label;
        op.kind = "db";
        op.target = {{"path", utf8(path.wstring())}, {"key", key}};
        op.before = {{"exists", true}, {"value", before}};
        op.after = {{"exists", true}, {"value", value}};
        ops.push_back(op);
    };
    int displayFields = 0;
    auto legacy = db.get("GameQualitySetting");
    Json j = legacy ? Json::parse(*legacy) : Json::object();
    require(j.is_object(), "不支持的 GameQualitySetting 结构");
    Json initial = j;
    graphicsSwitches(db, j, notes, add);
    if (legacy) {
        auto change = [&](const std::string &k, int value, bool screen) {
            if (j.contains(k)) {
                require(j[k].is_number_integer(), "游戏配置类型已改变：" + k);
                j[k] = value;
                if (screen)
                    displayFields++;
            }
        };
        change("KeyPcResolutionWidth", width, true);
        change("KeyPcResolutionHeight", height, true);
        change("KeyPcWindowMode", 0, true);
        change("KeyPcVsync", 0, false);
        change("KeyMotionBlur", 0, false);
        if (j.contains("KeyCustomFrameRate")) {
            require(j["KeyCustomFrameRate"].is_number_integer(), "无法识别游戏帧率配置");
            int current = j["KeyCustomFrameRate"];
            require((current >= 1 && current <= 3) || current == 30 || current == 60 || current == 120,
                    "发现未知帧率编码，停止修改");
            j["KeyCustomFrameRate"] = current <= 3 ? (fps == 120 ? 3 : 2) : fps;
        }
        add("GameQualitySetting", *legacy, j == initial ? *legacy : j.dump(), "游戏画面 · 已识别的 JSON 配置");
    }
    for (auto &rule : std::vector<std::pair<std::string, int>>{{"PcWindowMode", 0},
                                                               {"PcResolutionWidth", width},
                                                               {"PcResolutionHeight", height},
                                                               {"PcVsync", 0},
                                                               {"MotionBlur", 0},
                                                               {"CustomFrameRate", fps == 120 ? 3 : 2}}) {
        auto value = db.get(rule.first);
        if (!value)
            continue;
        try {
            size_t used = 0;
            int n = std::stoi(*value, &used);
            require(used == value->size(), "bad encoding");
            if (rule.first == "CustomFrameRate")
                require(n >= 1 && n <= 3, "unknown frame encoding");
        } catch (...) {
            throw std::runtime_error("发现未识别的游戏设置编码：" + rule.first);
        }
        add(rule.first, *value, std::to_string(rule.second), "游戏画面 · " + rule.first);
        if (rule.first == "PcWindowMode" || rule.first == "PcResolutionWidth" ||
            rule.first == "PcResolutionHeight")
            displayFields++;
    }
    require(
        displayFields > 0,
        "当前游戏数据库没有受支持的显示设置键。请先启动游戏并保存一次画面设置；若仍失败，需要适配该版本。");
    fs::path ini = saved / L"Config" / L"WindowsNoEditor" / L"GameUserSettings.ini";
    bool existed = fs::exists(ini);
    std::string content = existed ? readFile(ini) : "";
    notes.push_back(hdrStatus(content) + "，应用目标为关闭。");
    notes.push_back(filterStatus);
    auto out = patchIni(content, gameSection,
                        {{"ResolutionSizeX", std::to_string(width)},
                         {"ResolutionSizeY", std::to_string(height)},
                         {"LastUserConfirmedResolutionSizeX", std::to_string(width)},
                         {"LastUserConfirmedResolutionSizeY", std::to_string(height)},
                         {"FullscreenMode", "1"},
                         {"LastConfirmedFullscreenMode", "1"},
                         {"PreferredFullscreenMode", "1"},
                         {"bUseDesktopResolutionForFullscreen", "True"},
                         {"bUseVSync", "False"},
                         {"bUseHDRDisplayOutput", "False"},
                         {"FrameRateLimit", std::to_string(fps) + ".000000"}});
    Operation f;
    f.kind = "file";
    f.label = "游戏 INI · 关闭 HDR 输出、无边框全屏与 16:9 尺寸";
    f.target = {{"path", utf8(ini.wstring())}};
    f.before = existed ? Json({{"exists", true}, {"bytes", hex(content.data(), content.size())}})
                       : Json({{"exists", false}});
    f.after = {{"exists", true}, {"bytes", hex(out.data(), out.size())}};
    ops.push_back(f);
    notes.push_back("已请求无边框全屏、关闭垂直同步/动态模糊和 " + std::to_string(fps) +
                    " FPS；游戏新版本可能重写设置，启动后需核对实际画面。");
    notes.push_back("数据库按已存在的设置键恢复，不回退其他游戏数据；完整数据库另存为一致性备份。");
    return ops;
}
} // namespace studio
