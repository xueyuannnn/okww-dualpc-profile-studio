#include <sdkddkver.h>
#ifdef NTDDI_WIN11_GA
#undef NTDDI_VERSION
#define NTDDI_VERSION NTDDI_WIN11_GA
#endif
#include "core.h"
#include <algorithm>
#include <powrprof.h>
#include <set>
#include <tlhelp32.h>
#include <winreg.h>
namespace studio {
template <class T> static Json packed(const T &v) {
    return hex(&v, sizeof(v));
}
template <class T> static T unpacked(const Json &j) {
    auto b = unhex(j.get<std::string>());
    require(b.size() == sizeof(T), "备份结构大小不匹配");
    T r{};
    memcpy(&r, b.data(), sizeof(T));
    return r;
}
static void wincheck(BOOL ok, const char *action) {
    require(ok != 0, std::string(action) + ": " + utf8(errorText()));
}
struct Ccd {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
};
static Ccd ccd() {
    for (int i = 0; i < 5; i++) {
        UINT p = 0, m = 0;
        LONG e = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &p, &m);
        require(e == ERROR_SUCCESS, "显示拓扑不可用（远程会话请使用副机/远程方案）: " + utf8(errorText(e)));
        Ccd c;
        c.paths.resize(p);
        c.modes.resize(m);
        e = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &p, c.paths.data(), &m, c.modes.data(), nullptr);
        if (e == ERROR_INSUFFICIENT_BUFFER)
            continue;
        require(e == 0, "读取显示拓扑失败: " + utf8(errorText(e)));
        c.paths.resize(p);
        c.modes.resize(m);
        return c;
    }
    throw std::runtime_error("显示器连接状态持续变化，请稍后重试");
}
static std::wstring sourceName(const DISPLAYCONFIG_PATH_INFO &p) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME n{};
    n.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    n.header.size = sizeof(n);
    n.header.adapterId = p.sourceInfo.adapterId;
    n.header.id = p.sourceInfo.id;
    require(DisplayConfigGetDeviceInfo(&n.header) == 0, "无法匹配显示设备");
    return n.viewGdiDeviceName;
}
static Json readDisplay() {
    auto c = ccd();
    return {{"paths", hex(c.paths.data(), c.paths.size() * sizeof(c.paths[0]))},
            {"modes", hex(c.modes.data(), c.modes.size() * sizeof(c.modes[0]))}};
}
static Ccd decodeCcd(const Json &j) {
    auto p = unhex(j.at("paths")), m = unhex(j.at("modes"));
    require(!p.empty() && p.size() % sizeof(DISPLAYCONFIG_PATH_INFO) == 0 &&
                m.size() % sizeof(DISPLAYCONFIG_MODE_INFO) == 0,
            "显示备份格式不匹配");
    Ccd c;
    c.paths.resize(p.size() / sizeof(c.paths[0]));
    c.modes.resize(m.size() / sizeof(c.modes[0]));
    memcpy(c.paths.data(), p.data(), p.size());
    memcpy(c.modes.data(), m.data(), m.size());
    return c;
}
static void writeDisplay(const Operation &op, const Json &j) {
    require(!GetSystemMetrics(SM_REMOTESESSION), "远程桌面会话不能切换实体输出，请在游戏主机本地运行");
    Ccd c;
    if (j.contains("request")) {
        c = ccd();
        std::wstring device = wide(op.target.at("device"));
        std::vector<DISPLAYCONFIG_PATH_INFO> selected;
        for (auto &p : c.paths)
            if (sourceName(p) == device)
                selected.push_back(p);
        require(selected.size() == 1,
                "选择的输出处于克隆拓扑或已断开。请先在 Windows 显示设置中选择扩展或单屏。");
        auto &p = selected[0];
        require(p.sourceInfo.modeInfoIdx < c.modes.size(), "显示源模式无效");
        auto &source = c.modes[p.sourceInfo.modeInfoIdx].sourceMode;
        source.width = j.at("width");
        source.height = j.at("height");
        source.pixelFormat = DISPLAYCONFIG_PIXELFORMAT_32BPP;
        if (j.at("single").get<bool>()) {
            source.position = {0, 0};
            c.paths = selected;
        }
        for (auto &path : c.paths)
            if (sourceName(path) == device) {
                path.targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
                path.targetInfo.refreshRate = {(UINT)j.at("hz").get<int>(), 1};
                path.targetInfo.scanLineOrdering = DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE;
                path.targetInfo.scaling = DISPLAYCONFIG_SCALING_ASPECTRATIOCENTEREDMAX;
            }
    } else
        c = decodeCcd(j);
    UINT flags = SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES;
    LONG e = SetDisplayConfig((UINT)c.paths.size(), c.paths.data(), (UINT)c.modes.size(), c.modes.data(),
                              flags | SDC_VALIDATE);
    require(e == 0, "驱动不接受等比显示方案，未应用: " + utf8(errorText(e)));
    e = SetDisplayConfig((UINT)c.paths.size(), c.paths.data(), (UINT)c.modes.size(), c.modes.data(),
                         flags | SDC_APPLY | SDC_SAVE_TO_DATABASE);
    require(e == 0, "显示配置失败: " + utf8(errorText(e)));
    if (j.contains("request")) {
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        wincheck(EnumDisplaySettingsExW(wide(op.target.at("device")).c_str(), ENUM_CURRENT_SETTINGS, &dm, 0),
                 "显示模式回读失败");
        require(dm.dmPelsWidth == j.at("width") && dm.dmPelsHeight == j.at("height") &&
                    abs((int)dm.dmDisplayFrequency - j.at("hz").get<int>()) <= 1,
                "驱动回退到了不同分辨率/刷新率，正在恢复原设置");
        auto actual = ccd();
        int count = 0;
        for (auto &p : actual.paths)
            if (sourceName(p) == wide(op.target.at("device"))) {
                count++;
                require(p.targetInfo.scaling == DISPLAYCONFIG_SCALING_ASPECTRATIOCENTEREDMAX ||
                            p.targetInfo.scaling == DISPLAYCONFIG_SCALING_IDENTITY ||
                            p.targetInfo.scaling == DISPLAYCONFIG_SCALING_CENTERED,
                        "驱动未确认等比缩放，正在恢复原设置");
            }
        require(count == 1, "输出拓扑回读不一致");
        if (j.at("single").get<bool>())
            require(actual.paths.size() == 1, "驱动未按请求切换为单一输出");
    } else {
        const auto expected = decodeCcd(j);
        const auto actual = ccd();
        require(expected.paths.size() == actual.paths.size(),
                "显示拓扑恢复后与备份不同，请重新连接原显示器后重试");
        for (const auto &p : expected.paths) {
            auto it = std::find_if(actual.paths.begin(), actual.paths.end(), [&](const auto &q) {
                return p.targetInfo.adapterId.HighPart == q.targetInfo.adapterId.HighPart &&
                       p.targetInfo.adapterId.LowPart == q.targetInfo.adapterId.LowPart &&
                       p.targetInfo.id == q.targetInfo.id;
            });
            require(it != actual.paths.end(), "恢复后未找到原显示目标");
            require(p.sourceInfo.modeInfoIdx < expected.modes.size() &&
                        it->sourceInfo.modeInfoIdx < actual.modes.size(),
                    "恢复后无法核对源模式");
            const auto &a = expected.modes[p.sourceInfo.modeInfoIdx].sourceMode;
            const auto &b = actual.modes[it->sourceInfo.modeInfoIdx].sourceMode;
            require(a.width == b.width && a.height == b.height && a.position.x == b.position.x &&
                        a.position.y == b.position.y && p.targetInfo.rotation == it->targetInfo.rotation,
                    "驱动没有恢复原分辨率、排列或旋转");
            double oldHz = p.targetInfo.refreshRate.Denominator ? (double)p.targetInfo.refreshRate.Numerator /
                                                                      p.targetInfo.refreshRate.Denominator
                                                                : 0;
            double newHz =
                it->targetInfo.refreshRate.Denominator
                    ? (double)it->targetInfo.refreshRate.Numerator / it->targetInfo.refreshRate.Denominator
                    : 0;
            require(abs(oldHz - newHz) <= 1, "驱动没有恢复原刷新率");
        }
    }
}
static Json readMouse() {
    int m[3] = {}, speed = 0, trails = 0;
    wincheck(SystemParametersInfoW(SPI_GETMOUSE, 0, m, 0), "读取鼠标加速度失败");
    wincheck(SystemParametersInfoW(SPI_GETMOUSESPEED, 0, &speed, 0), "读取鼠标速度失败");
    wincheck(SystemParametersInfoW(SPI_GETMOUSETRAILS, 0, &trails, 0), "读取鼠标轨迹失败");
    return {{"accel", {m[0], m[1], m[2]}}, {"speed", speed}, {"trails", trails}};
}
static void writeMouse(const Json &j) {
    int m[3] = {j.at("accel")[0], j.at("accel")[1], j.at("accel")[2]};
    UINT f = SPIF_UPDATEINIFILE | SPIF_SENDCHANGE;
    wincheck(SystemParametersInfoW(SPI_SETMOUSE, 0, m, f), "设置鼠标加速度失败");
    wincheck(SystemParametersInfoW(SPI_SETMOUSESPEED, 0, (PVOID)(INT_PTR)j.at("speed").get<int>(), f),
             "设置鼠标速度失败");
    wincheck(SystemParametersInfoW(SPI_SETMOUSETRAILS, j.at("trails"), nullptr, f), "设置鼠标轨迹失败");
}
static Json readKeys() {
    STICKYKEYS s{sizeof(s), 0};
    FILTERKEYS f{sizeof(f), 0, 0, 0, 0, 0};
    TOGGLEKEYS t{sizeof(t), 0};
    wincheck(SystemParametersInfoW(SPI_GETSTICKYKEYS, sizeof(s), &s, 0), "读取粘滞键失败");
    wincheck(SystemParametersInfoW(SPI_GETFILTERKEYS, sizeof(f), &f, 0), "读取筛选键失败");
    wincheck(SystemParametersInfoW(SPI_GETTOGGLEKEYS, sizeof(t), &t, 0), "读取切换键失败");
    return {{"sticky", packed(s)}, {"filter", packed(f)}, {"toggle", packed(t)}};
}
static Json desiredKeys(Json j) {
    auto s = unpacked<STICKYKEYS>(j.at("sticky"));
    auto f = unpacked<FILTERKEYS>(j.at("filter"));
    auto t = unpacked<TOGGLEKEYS>(j.at("toggle"));
    s.dwFlags &= ~(SKF_HOTKEYACTIVE | SKF_CONFIRMHOTKEY);
    f.dwFlags &= ~(FKF_HOTKEYACTIVE | FKF_CONFIRMHOTKEY);
    t.dwFlags &= ~(TKF_HOTKEYACTIVE | TKF_CONFIRMHOTKEY);
    j["sticky"] = packed(s);
    j["filter"] = packed(f);
    j["toggle"] = packed(t);
    return j;
}
static void writeKeys(const Json &j) {
    auto s = unpacked<STICKYKEYS>(j.at("sticky"));
    auto f = unpacked<FILTERKEYS>(j.at("filter"));
    auto t = unpacked<TOGGLEKEYS>(j.at("toggle"));
    UINT flags = SPIF_UPDATEINIFILE | SPIF_SENDCHANGE;
    wincheck(SystemParametersInfoW(SPI_SETSTICKYKEYS, sizeof(s), &s, flags), "设置粘滞键失败");
    wincheck(SystemParametersInfoW(SPI_SETFILTERKEYS, sizeof(f), &f, flags), "设置筛选键失败");
    wincheck(SystemParametersInfoW(SPI_SETTOGGLEKEYS, sizeof(t), &t, flags), "设置切换键失败");
}
static GUID activeScheme() {
    GUID *p = nullptr;
    DWORD e = PowerGetActiveScheme(nullptr, &p);
    require(e == 0, "读取电源计划失败: " + utf8(errorText(e)));
    GUID g = *p;
    LocalFree(p);
    return g;
}
static Json readPower(const Operation &o) {
    GUID g = o.target.contains("scheme") ? unpacked<GUID>(o.target.at("scheme")) : activeScheme();
    DWORD video = 0, sleep = 0;
    DWORD e = PowerReadACValueIndex(nullptr, &g, &GUID_VIDEO_SUBGROUP, &GUID_VIDEO_POWERDOWN_TIMEOUT, &video);
    require(e == 0, "读取交流电息屏时间失败");
    e = PowerReadACValueIndex(nullptr, &g, &GUID_SLEEP_SUBGROUP, &GUID_STANDBY_TIMEOUT, &sleep);
    require(e == 0, "读取交流电睡眠时间失败");
    return {{"scheme", packed(g)}, {"videoAC", video}, {"sleepAC", sleep}};
}
static void writePower(const Json &j) {
    GUID g = unpacked<GUID>(j.at("scheme"));
    require(PowerWriteACValueIndex(nullptr, &g, &GUID_VIDEO_SUBGROUP, &GUID_VIDEO_POWERDOWN_TIMEOUT,
                                   j.at("videoAC")) == 0,
            "修改交流电息屏时间失败");
    require(PowerWriteACValueIndex(nullptr, &g, &GUID_SLEEP_SUBGROUP, &GUID_STANDBY_TIMEOUT,
                                   j.at("sleepAC")) == 0,
            "修改交流电睡眠时间失败");
    if (IsEqualGUID(activeScheme(), g))
        require(PowerSetActiveScheme(nullptr, &g) == 0, "应用电源计划失败");
}
static DISPLAYCONFIG_DEVICE_INFO_HEADER hdrHeader(const Operation &o, DISPLAYCONFIG_DEVICE_INFO_TYPE type,
                                                  UINT size) {
    DISPLAYCONFIG_DEVICE_INFO_HEADER h{};
    h.type = type;
    h.size = size;
    h.adapterId.HighPart = o.target.at("high");
    h.adapterId.LowPart = o.target.at("low");
    h.id = o.target.at("id");
    return h;
}
static Json readHdr(const Operation &o) {
#ifdef NTDDI_WIN11_GA
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 current{};
    current.header = hdrHeader(o, DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2, sizeof(current));
    LONG status = DisplayConfigGetDeviceInfo(&current.header);
    if (status == ERROR_SUCCESS)
        return {{"enabled", bool(current.highDynamicRangeUserEnabled)}, {"supported", bool(current.highDynamicRangeSupported)}};
    require(status == ERROR_INVALID_PARAMETER || status == ERROR_NOT_SUPPORTED || status == ERROR_CALL_NOT_IMPLEMENTED,
            "读取显示器 HDR 开关失败：" + utf8(errorText(status)));
#endif
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO info{};
    info.header = hdrHeader(o, DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, sizeof(info));
    LONG e = DisplayConfigGetDeviceInfo(&info.header);
    require(e == 0, "读取 HDR 状态失败: " + utf8(errorText(e)));
    return {{"enabled", bool(info.advancedColorEnabled)}, {"supported", bool(info.advancedColorSupported)}};
}
static void writeHdr(const Operation &o, const Json &j) {
#ifdef NTDDI_WIN11_GA
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2 current{};
    current.header = hdrHeader(o, DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO_2, sizeof(current));
    LONG status = DisplayConfigGetDeviceInfo(&current.header);
    if (status == ERROR_SUCCESS) {
        DISPLAYCONFIG_SET_HDR_STATE setting{};
        setting.header = hdrHeader(o, DISPLAYCONFIG_DEVICE_INFO_SET_HDR_STATE, sizeof(setting));
        setting.enableHdr = j.at("enabled").get<bool>();
        LONG error = DisplayConfigSetDeviceInfo(&setting.header);
        require(error == ERROR_SUCCESS, "切换显示器 HDR 失败：" + utf8(errorText(error)));
        return;
    }
    require(status == ERROR_INVALID_PARAMETER || status == ERROR_NOT_SUPPORTED || status == ERROR_CALL_NOT_IMPLEMENTED,
            "读取显示器 HDR 开关失败：" + utf8(errorText(status)));
#endif
    DISPLAYCONFIG_SET_ADVANCED_COLOR_STATE s{};
    s.header = hdrHeader(o, DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE, sizeof(s));
    s.enableAdvancedColor = j.at("enabled").get<bool>();
    LONG e = DisplayConfigSetDeviceInfo(&s.header);
    require(e == 0, "切换 HDR 失败: " + utf8(errorText(e)));
}
static void validateReg(const Operation &o) {
    auto p = o.target.at("path").get<std::string>();
    require(p == "Software\\Microsoft\\Windows\\CurrentVersion\\GameDVR" || p == "System\\GameConfigStore" ||
                p.rfind("Software\\OKWWProfileStudio\\Tests\\", 0) == 0,
            "此注册表路径不在配置工具的允许范围内");
}
static Json readReg(const Operation &o) {
    validateReg(o);
    HKEY h = nullptr;
    LONG e = RegOpenKeyExW(HKEY_CURRENT_USER, wide(o.target.at("path")).c_str(), 0, KEY_QUERY_VALUE, &h);
    if (e == ERROR_FILE_NOT_FOUND)
        return {{"exists", false}};
    require(e == 0, "无法读取注册表");
    DWORD type = 0, n = 0;
    e = RegQueryValueExW(h, wide(o.target.at("name")).c_str(), nullptr, &type, nullptr, &n);
    if (e == ERROR_FILE_NOT_FOUND) {
        RegCloseKey(h);
        return {{"exists", false}};
    }
    if (e != 0 || n > 1024 * 1024) {
        RegCloseKey(h);
        throw std::runtime_error("注册表内容不可读取");
    }
    std::vector<unsigned char> b(n);
    e = RegQueryValueExW(h, wide(o.target.at("name")).c_str(), nullptr, &type, b.data(), &n);
    RegCloseKey(h);
    require(e == 0, "读取注册表失败");
    return {{"exists", true}, {"type", type}, {"data", hex(b.data(), n)}};
}
static void writeReg(const Operation &o, const Json &j) {
    validateReg(o);
    HKEY h = nullptr;
    auto key = wide(o.target.at("path")), name = wide(o.target.at("name"));
    if (!j.at("exists").get<bool>()) {
        LONG e = RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_SET_VALUE, &h);
        if (e == ERROR_FILE_NOT_FOUND)
            return;
        require(e == 0, "无法打开注册表");
        e = RegDeleteValueW(h, name.c_str());
        RegCloseKey(h);
        require(e == 0 || e == ERROR_FILE_NOT_FOUND, "删除新增配置值失败");
        return;
    }
    require(RegCreateKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &h,
                            nullptr) == 0,
            "创建注册表键失败");
    auto b = unhex(j.at("data"));
    LONG e = RegSetValueExW(h, name.c_str(), 0, j.at("type"), b.data(), (DWORD)b.size());
    RegCloseKey(h);
    require(e == 0, "写入注册表失败");
}
Json WindowsSystem::read(const Operation &o) {
    if (o.kind == "mouse")
        return readMouse();
    if (o.kind == "keys")
        return readKeys();
    if (o.kind == "power")
        return readPower(o);
    if (o.kind == "display")
        return readDisplay();
    if (o.kind == "hdr")
        return readHdr(o);
    if (o.kind == "nvidiaFilter")
        return readNvidiaFilterState();
    if (o.kind == "registry")
        return readReg(o);
    if (o.kind == "file") {
        fs::path p = wide(o.target.at("path"));
        if (!fs::exists(p))
            return {{"exists", false}};
        auto content = readFile(p);
        return {{"exists", true}, {"bytes", hex(content.data(), content.size())}};
    }
    if (o.kind == "db") {
        Database db(wide(o.target.at("path")));
        auto v = db.get(o.target.at("key"));
        return v ? Json({{"exists", true}, {"value", *v}}) : Json({{"exists", false}});
    }
    throw std::runtime_error("未知配置类型: " + o.kind);
}
void WindowsSystem::write(const Operation &o, const Json &j) {
    if (o.kind == "mouse")
        writeMouse(j);
    else if (o.kind == "keys")
        writeKeys(j);
    else if (o.kind == "power")
        writePower(j);
    else if (o.kind == "display")
        writeDisplay(o, j);
    else if (o.kind == "hdr")
        writeHdr(o, j);
    else if (o.kind == "nvidiaFilter")
        writeNvidiaFilterState(j.get<bool>());
    else if (o.kind == "registry")
        writeReg(o, j);
    else if (o.kind == "file") {
        auto p = fs::path(wide(o.target.at("path")));
        require(p.is_absolute(), "配置路径必须为绝对路径");
        if (o.target.value("okww", false) || p.filename() == L"dualpc.json" ||
            p.filename() == L"native-device-settings.json")
            require(!okwwRunning(p), "OKWW 正在使用此配置，请先退出（包括托盘）再应用或恢复");
        if (p.filename() == L"GameUserSettings.ini")
            require(!gameRunning(), "请先退出鸣潮再恢复游戏 INI");
        if (!j.at("exists").get<bool>()) {
            require(fs::remove(p) || !fs::exists(p), "无法移除本工具新增的配置文件");
        } else {
            auto b = unhex(j.at("bytes"));
            atomicWrite(p, std::string(b.begin(), b.end()));
        }
    } else if (o.kind == "db") {
        require(!gameRunning(), "请先退出鸣潮，再修改或恢复游戏配置");
        Database db(wide(o.target.at("path")), true);
        require(j.at("exists").get<bool>(), "拒绝新增/删除未知游戏数据库键");
        db.set(o.target.at("key"), j.at("value"));
    } else
        throw std::runtime_error("未知配置类型: " + o.kind);
}
std::vector<Display> enumerateDisplays() {
    std::vector<Display> result;
    for (DWORD i = 0;; i++) {
        DISPLAY_DEVICEW d{};
        d.cb = sizeof(d);
        if (!EnumDisplayDevicesW(nullptr, i, &d, 0))
            break;
        if (!(d.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) ||
            d.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER)
            continue;
        Display s;
        s.targetCount = 0;
        s.device = d.DeviceName;
        s.label = d.DeviceString;
        s.primary = bool(d.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE);
        DISPLAY_DEVICEW mon{};
        mon.cb = sizeof(mon);
        if (EnumDisplayDevicesW(d.DeviceName, 0, &mon, 0))
            s.label = mon.DeviceString;
        DEVMODEW m{};
        m.dmSize = sizeof(m);
        if (EnumDisplaySettingsExW(d.DeviceName, ENUM_CURRENT_SETTINGS, &m, 0)) {
            s.width = (int)m.dmPelsWidth;
            s.height = (int)m.dmPelsHeight;
            s.hz = (int)m.dmDisplayFrequency;
        }
        std::set<std::array<int, 3>> seen;
        for (DWORD n = 0; n < 4096; n++) {
            m = {};
            m.dmSize = sizeof(m);
            if (!EnumDisplaySettingsExW(d.DeviceName, n, &m, 0))
                break;
            if (m.dmBitsPerPel == 32 && m.dmPelsWidth >= 1280 && m.dmPelsHeight >= 720 &&
                m.dmPelsWidth * 9 == m.dmPelsHeight * 16 && !(m.dmDisplayFlags & DM_INTERLACED)) {
                std::array<int, 3> v = {(int)m.dmPelsWidth, (int)m.dmPelsHeight, (int)m.dmDisplayFrequency};
                if (seen.insert(v).second)
                    s.modes.push_back(v);
            }
        }
        result.push_back(s);
    }
    try {
        auto topology = ccd();
        for (auto &display : result)
            for (auto &path : topology.paths)
                if (_wcsicmp(sourceName(path).c_str(), display.device.c_str()) == 0) ++display.targetCount;
    } catch (...) { /* Automatic mode keeps the current topology if it cannot be inspected. */ }
    return result;
}
bool isOkwwProcess(const std::wstring &name) {
    auto exe = name;
    std::transform(exe.begin(), exe.end(), exe.begin(), ::towlower);
    return exe.find(L"okww-dualpc") != std::wstring::npos ||
           exe.find(L"ok-ww") != std::wstring::npos ||
           exe.find(L"ok-wuthering") != std::wstring::npos;
}
static bool running(bool okww, const fs::path &config = {}) {
    HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (h == INVALID_HANDLE_VALUE)
        return true;
    PROCESSENTRY32W p{};
    p.dwSize = sizeof(p);
    bool found = false;
    if (Process32FirstW(h, &p))
        do {
            std::wstring exe = p.szExeFile;
            std::transform(exe.begin(), exe.end(), exe.begin(), ::towlower);
            if (!okww) {
                if (exe == L"client-win64-shipping.exe" || exe == L"wutheringwaves.exe") {
                    found = true;
                    break;
                }
            } else if (isOkwwProcess(exe)) {
                if (!config.empty()) {
                    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, p.th32ProcessID);
                    wchar_t module[32768] = {};
                    DWORD length = 32768;
                    bool known = process && QueryFullProcessImageNameW(process, 0, module, &length);
                    if (process) CloseHandle(process);
                    if (known) {
                        auto profile = fs::absolute(config).lexically_normal().parent_path();
                        auto exeRoot = fs::path(module).parent_path();
                        if (!fs::equivalent(profile, exeRoot) &&
                            !(fs::exists(exeRoot / L"native-full-data") &&
                              fs::equivalent(profile, exeRoot / L"native-full-data"))) continue;
                    }
                }
                found = true;
                break;
            }
        } while (Process32NextW(h, &p));
    CloseHandle(h);
    return found;
}
bool gameRunning() {
    return running(false);
}
bool okwwRunning() {
    return running(true);
}
bool okwwRunning(const fs::path &config) {
    return running(true, config);
}
std::vector<Operation> sdrPlan(const std::vector<Operation> &targets, System &system,
                             std::vector<std::string> &notes) {
    std::vector<Operation> plan;
    if (targets.empty()) notes.push_back("当前输出没有可查询的 HDR 目标，已跳过 SDR 切换。");
    for (auto op : targets) {
        const auto prefix = targets.size() > 1 && op.target.contains("id")
            ? "输出 " + op.target.at("id").dump() + " · " : std::string();
        try {
            op.before = system.read(op);
        } catch (const std::exception &e) {
            notes.push_back(prefix + "当前驱动无法查询 HDR，已跳过 SDR 切换：" + e.what());
            continue;
        }
        if (!op.before.value("supported", false)) {
            notes.push_back(prefix + "当前输出不支持 HDR，保持 SDR，无需切换。");
            continue;
        }
        if (!op.before.value("enabled", false)) {
            notes.push_back(prefix + "当前 HDR 已关闭，保持 SDR，无需切换。");
            continue;
        }
        op.after = op.before;
        op.after["enabled"] = false;
        plan.push_back(op);
    }
    return plan;
}
std::vector<Operation> buildPlan(const Options &o, WindowsSystem &system, std::vector<std::string> &notes) {
    std::vector<Operation> plan;
    auto add = [&](std::string label, std::string kind, std::function<void(Json &)> change,
                   Json target = Json::object()) {
        Operation op;
        op.label = label;
        op.kind = kind;
        op.target = target;
        op.before = system.read(op);
        op.after = op.before;
        change(op.after);
        plan.push_back(op);
    };
    if (o.mouse && o.role != Role::Secondary)
        add("鼠标 6/11 · 关闭加速度与轨迹", "mouse", [](Json &j) {
            j["accel"] = {0, 0, 0};
            j["speed"] = 10;
            j["trails"] = 0;
        });
    if (o.keys)
        add("关闭辅助键快捷触发弹窗", "keys", [](Json &j) { j = desiredKeys(j); });
    if (o.power) {
        Operation power;
        power.kind = "power";
        auto state = system.read(power);
        add("接电时保持画面与系统唤醒", "power",
            [](Json &j) {
                j["videoAC"] = 0;
                j["sleepAC"] = 0;
            },
            {{"scheme", state.at("scheme")}});
    }
    if (o.dvr) {
        DWORD zero = 0;
        for (auto &pair : std::vector<std::pair<std::string, std::string>>{
                 {"Software\\Microsoft\\Windows\\CurrentVersion\\GameDVR", "AppCaptureEnabled"},
                 {"System\\GameConfigStore", "GameDVR_Enabled"}})
            add("关闭 Windows 游戏录制 · " + pair.second, "registry",
                [&](Json &j) { j = {{"exists", true}, {"type", REG_DWORD}, {"data", hex(&zero, 4)}}; },
                {{"path", pair.first}, {"name", pair.second}});
        notes.push_back("Windows 录制开关需重新启动游戏后核对；其他第三方叠加层需手动关闭。");
    }
    if (o.hdr && o.role != Role::Secondary) {
        if (GetSystemMetrics(SM_REMOTESESSION)) {
            notes.push_back("远程会话不切换实体输出的 HDR/SDR。");
        } else try {
            std::vector<Operation> targets;
            for (auto &p : ccd().paths)
                if (_wcsicmp(sourceName(p).c_str(), o.device.c_str()) == 0) {
                    Operation hdr;
                    hdr.label = "已开启 HDR 的输出切换为 SDR";
                    hdr.kind = "hdr";
                    hdr.target = {{"high", p.targetInfo.adapterId.HighPart},
                                  {"low", p.targetInfo.adapterId.LowPart}, {"id", p.targetInfo.id}};
                    targets.push_back(hdr);
                }
            auto color = sdrPlan(targets, system, notes);
            plan.insert(plan.end(), color.begin(), color.end());
        } catch (const std::exception &e) {
            notes.push_back(std::string("显示拓扑暂不支持 HDR 查询，已跳过 SDR 切换：") + e.what());
        }
    }
    if (o.game && o.role != Role::Secondary) {
        if (gameRunning()) notes.push_back("鸣潮正在运行。需要写入游戏设置时，请先退出游戏。");
        auto saved = findGameSaved(o.gamePath);
        require(!saved.empty(), "请选择鸣潮游戏目录（需先运行过游戏一次）");
        auto gp = gamePlan(saved, o.width, o.height, o.fps, notes);
        plan.insert(plan.end(), gp.begin(), gp.end());
        auto nvidia = detectNvidiaFilters();
        if (!nvidia.guidance.empty()) notes.push_back(nvidia.guidance);
        auto filterOps = nvidiaFilterPlan(nvidia);
        plan.insert(plan.end(), filterOps.begin(), filterOps.end());
    }
    if (o.capture) {
        auto installation = inspectOkww(o.okwwPath);
        auto sync = okwwPlan(o, notes);
        if (okwwRunning(installation.config) &&
            std::any_of(sync.begin(), sync.end(), [](const auto &op) { return op.before != op.after; }))
            notes.push_back("OKWW 正在运行。需要写入配置时，请先退出 OKWW（包括托盘）。");
        plan.insert(plan.end(), sync.begin(), sync.end());
    }
    if (o.display && o.role != Role::Secondary) {
        require(!GetSystemMetrics(SM_REMOTESESSION), "RDP 会话不支持切换实体显示器；请在主机本地运行");
        if (gameRunning()) notes.push_back("如需切换显示模式，应用前请先退出鸣潮。");
        require(o.width * 9 == o.height * 16, "只允许完整 16:9 分辨率");
        auto displays = enumerateDisplays();
        auto it = std::find_if(displays.begin(), displays.end(),
                               [&](const Display &d) { return d.device == o.device; });
        require(it != displays.end(), "选择的显示器已断开");
        require(it->targetCount == 1,
                "当前为镜像输出或拓扑不可查询，请返回自动设置以保留当前显示模式");
        require(std::find(it->modes.begin(), it->modes.end(), std::array<int, 3>{o.width, o.height, o.hz}) !=
                    it->modes.end(),
                "该输出未报告此分辨率/刷新率，拒绝强行切换");
        Operation d;
        d.label = "16:9 等比全屏输出 · 20 秒确认";
        d.kind = "display";
        d.target = {{"device", utf8(o.device)}};
        d.after = {{"request", true},
                   {"width", o.width},
                   {"height", o.height},
                   {"hz", o.hz},
                   {"single", o.single && o.role == Role::Host}};
        plan.push_back(d);
    }
    if (o.role == Role::Secondary)
        notes.push_back("副机只处理本机采集和运行环境。请在游戏电脑上核验 DLSS、游戏滤镜、HDR 与 NVIDIA 滤镜。");
    else if (o.game)
        notes.push_back("进游戏核对默认亮度、游戏与 OKWW 的语言和按键，确认队伍主声骸及第三方叠加层。");
    return plan;
}
Json graphicsAudit(const fs::path &gamePath) {
    Json report = {{"readOnly", true}, {"game", Json::array()}, {"windows", Json::array()}};
    try {
        auto saved = findGameSaved(gamePath);
        report["game"] = saved.empty() ? std::vector<std::string>{"未找到鸣潮设置，请在游戏页选择已运行过的游戏目录。"}
                                      : gameGraphicsStatus(saved);
    } catch (const std::exception &e) {
        report["game"].push_back(std::string("读取鸣潮画面设置失败：") + e.what());
    }
    auto nvidia = detectNvidiaFilters();
    report["nvidia"] = nvidia.guidance.empty() ? std::string("未检测到 NVIDIA 滤镜应用。") : nvidia.guidance;
    report["nvidiaFilterEnabled"] = nvidia.enabled ? Json(*nvidia.enabled) : Json(nullptr);
    if (!nvidia.enabled.has_value() && !nvidia.executable.empty())
        report["nvidiaApp"] = utf8(nvidia.executable.wstring());
    try {
        WindowsSystem system;
        if (GetSystemMetrics(SM_REMOTESESSION))
            report["windows"].push_back("远程桌面会话无法核验游戏电脑的实体输出。");
        else for (auto &display : enumerateDisplays()) {
            Options options;
            options.display = options.mouse = options.keys = options.power = options.game = false;
            options.device = display.device;
            std::vector<std::string> notes;
            auto changes = buildPlan(options, system, notes);
            auto prefix = utf8(display.device) + " · ";
            for (const auto &note : notes) report["windows"].push_back(prefix + note);
            if (!changes.empty()) report["windows"].push_back(prefix + "Windows HDR 已开启。");
        }
        if (report["windows"].empty()) report["windows"].push_back("未检测到可核验的显示输出。");
    } catch (const std::exception &e) {
        report["windows"].push_back(std::string("无法读取显示输出：") + e.what());
    }
    return report;
}
Json diagnostic() {
    WindowsSystem s;
    Json j = {{"version", "1.3.2"},
              {"time", timestamp()},
              {"remoteSession", bool(GetSystemMetrics(SM_REMOTESESSION))},
              {"gameRunning", gameRunning()},
              {"okwwRunning", okwwRunning()},
              {"machine", identity()},
              {"displays", Json::array()}};
    for (auto &d : enumerateDisplays())
        j["displays"].push_back({{"device", utf8(d.device)},
                                 {"label", utf8(d.label)},
                                 {"width", d.width},
                                 {"height", d.height},
                                 {"hz", d.hz},
                                 {"primary", d.primary},
                                 {"targetCount", d.targetCount},
                                 {"modes16x9", d.modes}});
    for (auto k : {"mouse", "keys", "power"}) {
        Operation o;
        o.kind = k;
        try {
            j[k] = s.read(o);
        } catch (const std::exception &e) {
            j[k] = {{"error", e.what()}};
        }
    }
    return j;
}
} // namespace studio
