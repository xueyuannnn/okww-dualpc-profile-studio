#include "core.h"
#include <algorithm>
namespace studio {
OkwwInstallation preferredInstallation(const OkwwInstallation &detected, const Json &preferences) {
    if (detected.config.empty() || preferences.value("manualOkwwPath", false)) {
        auto path = wide(preferences.value("okwwPath", std::string()));
        if (!path.empty()) {
            try { return inspectOkww(path); } catch (const std::exception &) {}
        }
    }
    return detected;
}
Role preferredRole(const OkwwInstallation &installation, const Json &preferences) {
    if (preferences.value("manualRole", false) || installation.config.empty()) {
        int role = preferences.value("role", -1);
        if (role >= 0 && role <= 2) return static_cast<Role>(role);
    }
    return installation.config.empty() ? Role::Host : installation.suggestedRole;
}
Options recommendedOptions(Options o, const std::vector<Display> &displays, bool remote,
                           bool gameAvailable, bool okwwAvailable, std::vector<std::string> &notes) {
    if (remote) o.role = Role::Secondary;
    bool secondary = o.role == Role::Secondary;
    o.keys = o.power = true;
    o.mouse = o.hdr = !secondary;
    o.single = false;
    o.dvr = false;
    o.game = !secondary && gameAvailable;
    o.capture = okwwAvailable && o.role != Role::Host;
    o.preserveCaptureGeometry = true;
    o.display = false;
    if (!secondary) {
        auto selected = std::find_if(displays.begin(), displays.end(),
            [&](const auto &d) { return d.device == o.device; });
        if (selected == displays.end()) selected = std::find_if(displays.begin(), displays.end(),
            [](const auto &d) { return d.primary; });
        if (selected == displays.end() && !displays.empty()) selected = displays.begin();
        if (selected != displays.end()) {
            o.device = selected->device;
            std::vector<std::array<int, 3>> available;
            for (auto mode : selected->modes)
                if (mode[0] >= 1280 && mode[0] <= 7680 && mode[0] * 9 == mode[1] * 16 && mode[2] > 0)
                    available.push_back(mode);
            auto score = [&](const auto &m) {
                int sizeRank = m[0] == selected->width && m[1] == selected->height ? 0
                    : m[0] == 1920 && m[1] == 1080 ? 1 : 2;
                return std::array<int, 3>{sizeRank, abs(m[2] - selected->hz), abs(m[0] - 1920)};
            };
            if (!available.empty()) {
                auto best = *std::min_element(available.begin(), available.end(),
                    [&](const auto &a, const auto &b) { return score(a) < score(b); });
                o.width = best[0]; o.height = best[1]; o.hz = best[2];
                o.display = selected->targetCount == 1;
                if (!o.display) notes.push_back("当前为镜像输出或拓扑不可查询，自动保留现有显示模式；其他设置继续处理。");
            } else notes.push_back("显示器没有报告可用的 16:9 模式，自动跳过桌面切换。");
        } else notes.push_back("未检测到实体显示器，自动跳过桌面切换。");
        if (!gameAvailable) notes.push_back("未检测到已初始化的游戏目录，自动跳过游戏文件；可在设置页补选目录。");
    }
    if (!okwwAvailable) notes.push_back("未检测到 OKWW 配置，自动跳过尺寸联动；可在设置页补选目录。");
    // Game FPS and capture FPS are independent from the display refresh rate.
    o.fps = 60;
    if (!secondary) notes.push_back("游戏电脑自动配置输入、电源与 SDR，沿用采集帧率和个人参数。");
    return o;
}
} // namespace studio
