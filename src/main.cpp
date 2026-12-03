#include "ui.h"
#include <shellapi.h>
using namespace studio;
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int count = 0;
    LPWSTR *args = CommandLineToArgvW(GetCommandLineW(), &count);
    int result = 0;
    bool cli = count > 1;
    try {
        if (count == 5 && std::wstring(args[1]) == L"--watchdog") {
            DWORD pid = std::stoul(args[2]);
            result = watchdog(pid, fs::path(args[3]), args[4]);
        } else if (count >= 3 && std::wstring(args[1]) == L"--diagnose") {
            atomicWrite(fs::absolute(args[2]), diagnostic().dump(2));
        } else if (count == 3 && std::wstring(args[1]) == L"--audit-graphics") {
            auto game = detectGame();
            if (game.empty()) {
                auto prefs = dataDirectory() / L"preferences.json";
                auto p = fs::is_regular_file(prefs) ? Json::parse(readFile(prefs), nullptr, false) : Json();
                if (p.is_object()) game = findGameSaved(wide(p.value("gamePath", std::string())));
            }
            auto report = graphicsAudit(game);
            report["version"] = "1.3.2";
            atomicWrite(fs::absolute(args[2]), report.dump(2));
        } else if (count == 3 && std::wstring(args[1]) == L"--preview-sdr") {
            WindowsSystem system;
            Json report = {{"version", "1.3.2"}, {"readOnly", true}, {"outputs", Json::array()}};
            for (auto &display : enumerateDisplays()) {
                Options options;
                options.role = Role::Local;
                options.display = options.mouse = options.keys = options.power = options.game = false;
                options.device = display.device;
                std::vector<std::string> notes;
                auto plan = buildPlan(options, system, notes);
                report["outputs"].push_back({{"device", utf8(display.device)}, {"hdrChanges", plan.size()}, {"notes", notes}});
            }
            atomicWrite(fs::absolute(args[2]), report.dump(2));
        } else if (count == 4 && std::wstring(args[1]) == L"--preview-auto") {
            bool useDetected = std::wstring(args[2]) == L"detected";
            int role = useDetected ? 0 : std::stoi(args[2]);
            require(role >= 0 && role <= 2, "电脑用途必须为 detected、0、1 或 2");
            Options options;
            options.role = (Role)role;
            options.gamePath = detectGame();
            auto found = detectOkww();
            if (useDetected) {
                auto prefs = dataDirectory() / L"preferences.json";
                auto p = fs::is_regular_file(prefs) ? Json::parse(readFile(prefs), nullptr, false) : Json();
                if (!p.is_object()) p = Json::object();
                found = preferredInstallation(found, p);
                options.role = preferredRole(found, p);
            }
            if (!found.config.empty()) {
                options.okwwPath = found.root;
                auto config = Json::parse(readFile(found.config));
                options.width = config["kmbox"].value("desktop_width", 1920);
                options.height = config["kmbox"].value("desktop_height", 1080);
            }
            std::vector<std::string> notes;
            options = recommendedOptions(options, enumerateDisplays(), GetSystemMetrics(SM_REMOTESESSION) != 0,
                !findGameSaved(options.gamePath).empty(), !found.config.empty(), notes);
            WindowsSystem system;
            auto plan = buildPlan(options, system, notes);
            Json report = {{"version", "1.3.2"}, {"readOnly", true}, {"role", (int)options.role},
                {"width", options.width}, {"height", options.height}, {"hz", options.hz},
                {"okwwVersion", found.version}, {"config", utf8(found.config.wstring())},
                {"game", options.game}, {"display", options.display}, {"capture", options.capture},
                {"notes", notes}, {"preview", describePlan(plan)}};
            atomicWrite(fs::absolute(args[3]), report.dump(2));
        } else if (count == 4 && std::wstring(args[1]) == L"--preview-okww") {
            auto found = inspectOkww(fs::path(args[2]));
            auto config = Json::parse(readFile(found.config));
            Options options;
            options.okwwPath = found.config.parent_path();
            options.preserveCaptureGeometry = true;
            options.width = config["kmbox"].value("desktop_width", 1920);
            options.height = config["kmbox"].value("desktop_height", 1080);
            std::vector<std::string> notes;
            auto plan = okwwPlan(options, notes);
            Json report = {{"version", "1.3.2"}, {"readOnly", true},
                {"okwwVersion", found.version}, {"kind", found.kind}, {"source", found.source},
                {"config", utf8(found.config.wstring())}, {"draft", utf8(found.draft.wstring())},
                {"okwwRunning", okwwRunning(found.config)}, {"notes", notes},
                {"preview", describePlan(plan)}};
            atomicWrite(fs::absolute(args[3]), report.dump(2));
        } else if (count >= 3 && std::wstring(args[1]) == L"--render-smoke") {
            fs::path out = fs::absolute(args[2]);
            App app(out / L"smoke-state", true);
            auto report = app.smokeTest(out);
            atomicWrite(out / L"gui-smoke.json", report.dump(2));
        } else if (count == 3 && std::wstring(args[1]) == L"--window-smoke") {
            fs::path out = fs::absolute(args[2]);
            App app(out / L"window-smoke-state", true);
            result = app.run(instance, SW_HIDE);
        } else if (count == 1) {
            HANDLE mutex =
                CreateMutexW(nullptr, FALSE, (L"Local\\OKWWProfileStudio-" + wide(identity())).c_str());
            require(mutex != nullptr, "无法创建会话锁");
            if (GetLastError() == ERROR_ALREADY_EXISTS) {
                MessageBoxW(nullptr, L"配置工具已在运行，请切换到已打开的窗口。", L"OKWW DualPC Profile Studio",
                            MB_OK | MB_ICONINFORMATION);
                CloseHandle(mutex);
            } else {
                App app;
                result = app.run(instance, show);
                CloseHandle(mutex);
            }
        } else
            throw std::runtime_error("参数不正确。支持 --diagnose <报告.json> / --render-smoke <目录>");
    } catch (const std::exception &e) {
        result = 1;
        if (cli) {
            OutputDebugStringW(wide(e.what()).c_str());
            if (count >= 3) {
                try {
                    atomicWrite(fs::absolute(args[count - 1]).parent_path() / L"studio-error.txt", e.what());
                } catch (...) {
                }
            }
        } else
            MessageBoxW(nullptr, wide(e.what()).c_str(), L"OKWW DualPC Profile Studio", MB_OK | MB_ICONERROR);
    }
    if (args)
        LocalFree(args);
    if (SUCCEEDED(com))
        CoUninitialize();
    return result;
}
