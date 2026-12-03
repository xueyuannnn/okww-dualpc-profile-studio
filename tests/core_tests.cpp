#include "core.h"
#include <functional>
#include <iostream>
#include <winsqlite/winsqlite3.h>
using namespace studio;
static int passed = 0, failed = 0;
static Json results = Json::array();
static void test(const std::string &name, const std::function<void()> &body) {
    try {
        body();
        passed++;
        results.push_back({{"name", name}, {"passed", true}});
        std::cout << "PASS " << name << "\n";
    } catch (const std::exception &e) {
        failed++;
        results.push_back({{"name", name}, {"passed", false}, {"error", e.what()}});
        std::cout << "FAIL " << name << ": " << e.what() << "\n";
    }
}
template <class F> static void rejected(F f) {
    bool threw = false;
    try {
        f();
    } catch (...) {
        threw = true;
    }
    require(threw, "unsafe operation was accepted");
}
static Operation op(std::string id, int before, int after) {
    Operation o;
    o.label = id;
    o.kind = "mock";
    o.target = {{"id", id}};
    o.before = before;
    o.after = after;
    return o;
}
static void editJournal(const fs::path &root, const std::function<void(Json &)> &f) {
    auto e = Json::parse(readFile(root / L"active.json"));
    f(e["payload"]);
    e["checksum"] = sha256(e["payload"].dump());
    atomicWrite(root / L"active.json", e.dump(2));
}
static fs::path fixture(const fs::path &root, bool legacy = true) {
    auto saved = root / L"中文 空格 鸣潮" / L"Client" / L"Saved";
    fs::create_directories(saved / L"LocalStorage");
    auto p = saved / L"LocalStorage" / L"LocalStorage.db";
    sqlite3 *db = nullptr;
    require(sqlite3_open16(p.c_str(), &db) == SQLITE_OK, "create sqlite fixture");
    require(sqlite3_exec(db,
                         "CREATE TABLE LocalStorage(Key TEXT PRIMARY KEY, Value TEXT); INSERT INTO "
                         "LocalStorage VALUES('Progress','KEEP');",
                         nullptr, nullptr, nullptr) == 0,
            "create fixture table");
    sqlite3_close(db);
    Database d(p, true);
    if (legacy) {
        d.exec("INSERT INTO LocalStorage "
               "VALUES('GameQualitySetting','{\"KeyPcResolutionWidth\":2560,\"KeyPcResolutionHeight\":1600,"
               "\"KeyPcWindowMode\":1,\"KeyCustomFrameRate\":60,\"KeyPcVsync\":1,\"KeyMotionBlur\":1,"
               "\"UnknownFutureKey\":99}');");
    } else
        d.exec("INSERT INTO LocalStorage "
               "VALUES('PcWindowMode','1'),('CustomFrameRate','2'),('PcVsync','1'),('MotionBlur','1');");
    return saved;
}
int wmain(int argc, wchar_t **argv) {
    if (argc == 2 && std::wstring(argv[1]) == L"--process-probe") {
        Sleep(15000);
        return 0;
    }
    fs::path root =
        fs::temp_directory_path() /
        (L"OKWWProfileStudio-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" + wide(timestamp()));
    fs::create_directories(root);
#include "game_graphics_tests.inc"
#include "nvidia_tests.inc"
#include "okww_audit_tests.inc"
    test("Automatic startup follows the current shortcut and ignores a legacy cached role", [&] {
        OkwwInstallation detected;
        detected.root = root / L"new-install";
        detected.config = detected.root / L"dualpc.json";
        detected.suggestedRole = Role::Secondary;
        auto old = root / L"old-install";
        fs::create_directories(old);
        atomicWrite(old / L"dualpc.json", R"({"capture":{"source":"desktop"},"kmbox":{}})");
        Json prefs = {{"role", 2}, {"okwwPath", utf8(old.wstring())}};
        require(preferredInstallation(detected, prefs).root == detected.root, "cached install won");
        require(preferredRole(detected, prefs) == Role::Secondary, "cached role won");
        prefs["manualOkwwPath"] = prefs["manualRole"] = true;
        require(preferredInstallation(detected, prefs).root == old, "manual install ignored");
        require(preferredRole(detected, prefs) == Role::Local, "manual role ignored");
        prefs["okwwPath"] = utf8((root / L"missing-install").wstring());
        require(preferredInstallation(detected, prefs).root == detected.root, "invalid manual path won");
    });
    test("Automatic game host leaves the controller configuration to the secondary PC", [&] {
        std::vector<std::string> notes;
        auto result = recommendedOptions({}, {}, false, true, true, notes);
        require(result.game && !result.capture, "host would modify controller configuration");
    });
    test("SHA256 known vector", [] {
        require(sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
                "bad SHA256");
    });
    test("Chinese Unicode path roundtrip", [&] {
        auto p = root / L"中文 空格" / L"文件.txt";
        atomicWrite(p, "data");
        require(readFile(p) == "data" && wide(utf8(p.wstring())) == p.wstring(), "Unicode path failed");
    });
    test("Binary backup validation", [] {
        rejected([] { unhex("0g"); });
        rejected([] { unhex("a"); });
    });
    test("Apply restore and preserve history", [&] {
        MemorySystem m;
        Session s(root / L"normal", m);
        auto a = op("mouse", 20, 10);
        s.apply({a}, "host");
        require(s.active() && m.read(a) == 10, "apply failed");
        require(s.restore() && !s.active() && m.read(a) == 20, "restore failed");
        require(fs::exists(root / L"normal" / L"history"), "history missing");
    });
    test("Active backup cannot be overwritten", [&] {
        MemorySystem m;
        Session s(root / L"duplicate", m);
        s.apply({op("x", 1, 2)}, "a");
        auto before = readFile(root / L"duplicate" / L"active.json");
        rejected([&] { s.apply({op("x", 1, 3)}, "b"); });
        require(before == readFile(root / L"duplicate" / L"active.json"), "backup overwritten");
        s.restore();
    });
    test("Failure rolls back previous changes", [&] {
        MemorySystem m;
        m.failAt = 2;
        Session s(root / L"failure", m);
        auto a = op("a", 1, 2), b = op("b", 3, 4);
        rejected([&] { s.apply({a, b}, "x"); });
        require(m.read(a) == 1 && m.read(b) == 3 && !s.active(), "rollback incomplete");
    });
    test("External edits cause conflict without overwrite", [&] {
        MemorySystem m;
        Session s(root / L"conflict", m);
        auto a = op("x", 1, 2);
        s.apply({a}, "x");
        m.write(a, 9);
        require(!s.restore() && m.read(a) == 9 && s.active(), "external changes overwritten");
        m.write(a, 2);
        require(s.restore() && m.read(a) == 1, "conflict retry failed");
    });
    test("Corrupted backup fails closed", [&] {
        MemorySystem m;
        Session s(root / L"corrupt", m);
        s.apply({op("x", 1, 2)}, "x");
        auto e = Json::parse(readFile(root / L"corrupt" / L"active.json"));
        e["payload"]["owner"] = "changed";
        atomicWrite(root / L"corrupt" / L"active.json", e.dump());
        int n = m.writes;
        rejected([&] { s.restore(); });
        require(m.writes == n, "corrupt backup wrote settings");
    });
    test("Foreign computer backup rejected", [&] {
        MemorySystem m;
        Session s(root / L"foreign", m);
        s.apply({op("x", 1, 2)}, "x");
        editJournal(root / L"foreign", [](Json &j) { j["owner"] = "another-machine"; });
        int n = m.writes;
        rejected([&] { s.restore(); });
        require(m.writes == n, "foreign backup applied");
    });
    test("Recovery handles interrupted partial operation", [&] {
        MemorySystem m;
        Session s(root / L"crash", m);
        auto a = op("x", 1, 2);
        s.apply({a}, "x");
        editJournal(root / L"crash", [](Json &j) {
            j["operations"][0]["state"] = "writing";
            j["operations"][0].erase("applied");
            j["status"] = "applying";
        });
        m.write(a, 8);
        require(s.restore({}, true) && m.read(a) == 1, "partial operation recovery failed");
    });
    test("Unchanged settings produce no writes", [&] {
        MemorySystem m;
        Session s(root / L"noop", m);
        s.apply({op("x", 1, 1)}, "x");
        s.restore();
        require(m.writes == 0, "unnecessary writes");
    });
    test("Protection must start before settings write", [&] {
        MemorySystem m;
        Session s(root / L"protect", m);
        bool called = false;
        s.apply({op("x", 1, 2)}, "x", {}, [&] {
            require(m.writes == 0 && fs::exists(root / L"protect" / L"active.json"), "watchdog ordering");
            called = true;
        });
        require(called, "watchdog never called");
        s.restore();
    });
    test("Failed protection startup prevents mutations", [&] {
        MemorySystem m;
        Session s(root / L"protect-fail", m);
        rejected([&] { s.apply({op("x", 1, 2)}, "x", {}, [] { throw std::runtime_error("no watchdog"); }); });
        require(m.writes == 0 && !s.active(), "settings changed without watchdog");
    });
    test("INI retains unrelated values and comments", [] {
        auto text = patchIni("; "
                             "comment\r\n[Other]\r\nX=1\r\n[/Script/"
                             "Engine.GameUserSettings]\r\nResolutionSizeX=1280\r\nOther=keep\r\n",
                             "/Script/Engine.GameUserSettings",
                             {{"ResolutionSizeX", "1920"}, {"ResolutionSizeY", "1080"}});
        require(text.find("; comment") != std::string::npos && text.find("X=1") != std::string::npos &&
                    text.find("Other=keep") != std::string::npos &&
                    text.find("ResolutionSizeX=1920") != std::string::npos,
                "INI corrupted");
    });
    test("INI UTF16 LE encoding preserved", [] {
        std::wstring w = L"[/Script/Engine.GameUserSettings]\r\nResolutionSizeX=1280\r\n";
        std::string input = "\xff\xfe" + std::string((char *)w.data(), w.size() * 2);
        auto out = patchIni(input, "/Script/Engine.GameUserSettings", {{"ResolutionSizeX", "1920"}});
        require(out.rfind("\xff\xfe", 0) == 0 && out.find(std::string("1\0"
                                                                      "9\0"
                                                                      "2\0"
                                                                      "0\0",
                                                                      8)) != std::string::npos,
                "UTF16 not preserved");
    });
    test("Duplicate INI sections rejected",
         [] { rejected([] { patchIni("[x]\na=1\n[x]\na=2\n", "x", {{"a", "3"}}); }); });
    test("Native sandbox file backup and exact restore", [&] {
        WindowsSystem w;
        Session s(root / L"file-session", w);
        auto p = root / L"file" / L"prefs.ini";
        std::string original = "\xef\xbb\xbf;original\r\n";
        atomicWrite(p, original);
        Operation o;
        o.kind = "file";
        o.label = "sandbox file";
        o.target = {{"path", utf8(p.wstring())}};
        std::string changed = "new";
        o.after = {{"exists", true}, {"bytes", hex(changed.data(), changed.size())}};
        s.apply({o}, "test");
        require(readFile(p) == changed, "file write failed");
        require(s.restore() && readFile(p) == original, "file not exact");
    });
    test("Newly created file removed on restore", [&] {
        WindowsSystem w;
        Session s(root / L"file-new-session", w);
        auto p = root / L"file-new" / L"prefs.ini";
        Operation o;
        o.kind = "file";
        o.label = "new file";
        o.target = {{"path", utf8(p.wstring())}};
        o.after = {{"exists", true}, {"bytes", "616263"}};
        s.apply({o}, "test");
        require(fs::exists(p), "file not created");
        require(s.restore() && !fs::exists(p), "new file not removed");
    });
    test("Native isolated registry value restored", [&] {
        WindowsSystem w;
        Session s(root / L"reg-session", w);
        Operation o;
        o.kind = "registry";
        o.label = "test registry";
        auto key = L"Software\\OKWWProfileStudio\\Tests\\" + std::to_wstring(GetCurrentProcessId());
        o.target = {{"path", utf8(key)}, {"name", "SandboxValue"}};
        DWORD value = 17;
        o.after = {{"exists", true}, {"type", REG_DWORD}, {"data", hex(&value, 4)}};
        auto original = w.read(o);
        require(original.at("exists") == false, "sandbox unexpectedly occupied");
        s.apply({o}, "test");
        require(w.read(o) == o.after, "registry write failed");
        require(s.restore() && w.read(o) == original, "registry restore failed");
        RegDeleteKeyW(HKEY_CURRENT_USER, key.c_str());
    });
    test("Unapproved registry target rejected", [] {
        WindowsSystem w;
        Operation o;
        o.kind = "registry";
        o.target = {{"path", "Software\\OtherApp"}, {"name", "x"}};
        rejected([&] { w.read(o); });
    });
    test("Legacy game JSON full roundtrip preserves other data", [&] {
        auto saved = fixture(root / L"legacy");
        Database db(saved / L"LocalStorage" / L"LocalStorage.db");
        auto original = db.get("GameQualitySetting");
        std::vector<std::string> notes;
        auto plan = gamePlan(saved, 1920, 1080, 60, notes);
        WindowsSystem w;
        Session s(root / L"game-session", w);
        s.apply(plan, "game-test");
        {
            Database d(saved / L"LocalStorage" / L"LocalStorage.db", true);
            auto j = Json::parse(*d.get("GameQualitySetting"));
            require(j.at("KeyPcResolutionWidth") == 1920 && j.at("UnknownFutureKey") == 99,
                    "JSON patch corrupted unknown key");
            d.set("Progress", "AFTER-APPLY");
        }
        require(s.restore(), "game restore failed");
        {
            Database d(saved / L"LocalStorage" / L"LocalStorage.db");
            require(d.get("GameQualitySetting") == original && d.get("Progress") == "AFTER-APPLY",
                    "unrelated progress overwritten");
        }
    });
    test("New scalar schema recognized", [&] {
        auto saved = fixture(root / L"scalar", false);
        std::vector<std::string> notes;
        auto plan = gamePlan(saved, 1920, 1080, 120, notes);
        WindowsSystem w;
        Session s(root / L"scalar-session", w);
        s.apply(plan, "game-test");
        {
            Database d(saved / L"LocalStorage" / L"LocalStorage.db");
            require(d.get("CustomFrameRate") == "3" && d.get("PcWindowMode") == "0", "scalar encoding wrong");
        }
        require(s.restore(), "scalar restore failed");
    });
    test("Unknown game schema refused before writes", [&] {
        auto saved = fixture(root / L"unknown", false);
        {
            Database d(saved / L"LocalStorage" / L"LocalStorage.db", true);
            d.exec("DELETE FROM LocalStorage WHERE Key!='Progress'");
        }
        std::vector<std::string> notes;
        rejected([&] { gamePlan(saved, 1920, 1080, 60, notes); });
        require(!fs::exists(saved / L"Config"), "unknown version created config");
    });
    test("Invalid aspect ratio rejected", [&] {
        auto saved = fixture(root / L"aspect");
        std::vector<std::string> notes;
        rejected([&] { gamePlan(saved, 1920, 1200, 60, notes); });
    });
    test("Unknown FPS coding fails closed", [&] {
        auto saved = fixture(root / L"unknown-fps", false);
        Database d(saved / L"LocalStorage" / L"LocalStorage.db", true);
        d.set("CustomFrameRate", "99");
        std::vector<std::string> notes;
        rejected([&] { gamePlan(saved, 1920, 1080, 60, notes); });
    });
    test("Game directory resolution avoids full disk scan", [&] {
        auto saved = fixture(root / L"discover");
        require(findGameSaved(saved.parent_path()) == fs::weakly_canonical(saved),
                "Client directory not resolved");
        require(findGameSaved(saved.parent_path().parent_path()) == fs::weakly_canonical(saved),
                "root directory not resolved");
    });
    test("Secondary plan does not modify game or display", [] {
        Options o;
        o.role = Role::Secondary;
        o.power = false;
        o.keys = false;
        WindowsSystem w;
        std::vector<std::string> notes;
        auto plan = buildPlan(o, w, notes);
        require(plan.empty(), "secondary touched host settings");
    });
    test("Native Windows settings read only", [] {
        auto j = diagnostic();
        require(j.contains("displays") && j.contains("mouse") && j.contains("keys"),
                "diagnostic missing data");
    });
    test("DualPC sync preserves every box protocol and unknown keys", [&] {
        for (const auto &protocol : {"kmbox_net", "ch9329", "kvm_card_mini", "esp32_legacy"}) {
            auto project = root / L"dualpc" / wide(protocol);
            auto path = project / L"dualpc.json";
            Json original = {{"capture",
                              {{"device_name", "MY-CARD"},
                               {"backend", "MSMF"},
                               {"fps", 60},
                               {"width", 1920},
                               {"height", 1080},
                               {"crop", {1, 2, 3, 4}},
                               {"future", 123}}},
                             {"kmbox",
                              {{"protocol", protocol},
                               {"host", "192.0.2.1"},
                               {"port", 12345},
                               {"uuid", "AABBCCDD"},
                               {"serial_port", "COM7"},
                               {"dry_run", true},
                               {"future", 987}}},
                             {"futureTop", "keep"}};
            std::string bytes = original.dump(2);
            atomicWrite(path, bytes);
            Options o;
            o.role = Role::Secondary;
            o.keys = false;
            o.power = false;
            o.capture = true;
            o.okwwPath = project;
            o.width = 2560;
            o.height = 1440;
            o.hz = 120;
            WindowsSystem w;
            std::vector<std::string> notes;
            auto plan = buildPlan(o, w, notes);
            Session session(project / L"test-backup", w);
            session.apply(plan, "secondary-test");
            auto after = Json::parse(readFile(path));
            require(after["kmbox"]["protocol"] == protocol && after["kmbox"]["uuid"] == "AABBCCDD" &&
                        after["kmbox"]["future"] == 987 && after["futureTop"] == "keep",
                    "protocol or unknown key changed");
            require(after["capture"]["device_name"] == "MY-CARD" && after["capture"]["backend"] == "MSMF" &&
                        after["capture"]["fps"] == 60 && after["capture"]["future"] == 123 &&
                        after["capture"]["crop"] == original["capture"]["crop"],
                    "capture source changed");
            require(session.restore() && readFile(path) == bytes, "dualpc original bytes not restored");
        }
    });
    test("Native installation wins over a checkout config and keeps its version", [&] {
        auto install = root / L"native-install";
        Json config = {{"capture", {{"source", "card"}, {"width", 1920}, {"height", 1080}, {"fps", 240}}},
                       {"kmbox", {{"protocol", "kmbox_net"}, {"desktop_width", 1920}, {"desktop_height", 1080}}}};
        atomicWrite(install / L"dualpc.json", "{}");
        atomicWrite(install / L"native-full-data" / L"dualpc.json", config.dump());
        atomicWrite(install / L"PACKAGE.json", Json({{"release_version", "v0.2.0-beta.56"}}).dump());
        auto found = inspectOkww(install);
        require(found.version == "v0.2.0-beta.56" && found.config.parent_path().filename() == L"native-full-data",
                "wrong config or version");
        require(inspectOkww(found.config).root == found.root, "direct config selection mismatch");
        atomicWrite(install / L"OKWW-DualPC-Native-Dev.exe", "fixture");
        require(inspectOkww(install / L"OKWW-DualPC-Native-Dev.exe").config == found.config, "exe selection mismatch");
    });
    test("Native active config and differing device draft sync and restore together", [&] {
        auto install = root / L"native-install";
        auto data = install / L"native-full-data";
        auto path = data / L"dualpc.json", draft = data / L"native-device-settings.json";
        auto original = readFile(path);
        auto config = Json::parse(original);
        config["capture"]["fps"] = 144;
        config["capture"]["device_name"] = "DRAFT-CARD";
        config["capture"]["stale_after"] = 0.8;
        Json saved = {{"config", config}, {"manual_capture", true},
            {"manual_values", {{"capture.width", 1920}, {"capture.height", 1080}, {"capture.fps", 144}, {"capture.device_index", 8}}},
            {"future", "keep"}, {"crop_values", {1, 2, 3, 4}}};
        auto draftBytes = saved.dump(4);
        atomicWrite(draft, draftBytes);
        Options o;
        o.okwwPath = install;
        o.width = 2560; o.height = 1440; o.hz = 60;
        std::vector<std::string> notes;
        auto plan = okwwPlan(o, notes);
        require(plan.size() == 2, "missing draft operation");
        WindowsSystem w;
        Session s(root / L"native-backup", w);
        s.apply(plan, "native-test");
        auto active = Json::parse(readFile(path)), after = Json::parse(readFile(draft));
        require(active["capture"]["width"] == 2560 && active["capture"]["fps"] == 240 &&
                after["config"]["capture"]["fps"] == 144 && after["config"]["capture"]["device_name"] == "DRAFT-CARD" &&
                after["config"]["capture"]["stale_after"] == 0.8 && after["manual_values"]["capture.width"] == 2560 &&
                after["manual_values"]["capture.fps"] == 144 && after["manual_capture"] == true && after["future"] == "keep",
                "existing active/draft choices overwritten");
        require(s.restore() && readFile(path) == original && readFile(draft) == draftBytes, "native bytes not restored");
    });
    test("Desktop and browser profiles preserve their capture and targets", [&] {
        for (const auto &source : {"desktop", "browser"}) {
            auto project = root / wide(source);
            Json capture = {{"source", source}, {"width", 2560}, {"height", 1440}, {"fps", 240},
                {"local_fps", 30}, {"output_width", 1280}, {"output_height", 720},
                {"local_target", {{"title", "KEEP"}}}, {"crop", {0, 0, 1280, 720}}};
            auto before = Json({{"capture", capture}, {"kmbox", {{"dry_run", true}, {"target_enabled", true}}}});
            atomicWrite(project / L"dualpc.json", before.dump());
            Options o; o.okwwPath = project;
            std::vector<std::string> notes;
            auto plan = okwwPlan(o, notes);
            auto bytes = unhex(plan.front().after["bytes"]);
            auto after = Json::parse(std::string(bytes.begin(), bytes.end()));
            require(after["capture"] == capture && after["kmbox"]["dry_run"] == true &&
                after["kmbox"]["target_enabled"] == true, "non-card capture overwritten");
        }
    });
    test("Stale preview is rejected before any journal or settings writes", [&] {
        MemorySystem m;
        auto a = op("preview", 1, 2);
        m.write(a, 99);
        int writes = m.writes;
        Session s(root / L"stale-preview", m);
        rejected([&] { s.apply({a}, "stale"); });
        require(m.writes == writes && !s.active(), "stale preview wrote changes");
    });
    test("Unknown native draft and unsupported dimensions fail without touching files", [&] {
        auto project = root / L"unknown-draft";
        auto bytes = Json({{"capture", Json::object()}, {"kmbox", Json::object()}}).dump();
        atomicWrite(project / L"dualpc.json", bytes);
        atomicWrite(project / L"native-device-settings.json", "{\"config\":null}");
        Options o; o.okwwPath = project;
        std::vector<std::string> notes;
        rejected([&] { okwwPlan(o, notes); });
        require(readFile(project / L"dualpc.json") == bytes, "failed plan mutated file");
        o.width = 1920; o.height = 1200;
        rejected([&] { okwwPlan(o, notes); });
    });
    test("Native executable name is recognized and Profile Studio is excluded", [] {
        require(isOkwwProcess(L"OKWW-DualPC-Native-Dev.exe") && isOkwwProcess(L"OK-WW.exe") &&
                !isOkwwProcess(L"OKWWProfileStudio.exe") && !isOkwwProcess(L"profile_tests.exe"), "wrong process matching");
    });
    test("Running native instance blocks only its own profile before settings writes", [&] {
        auto install = root / L"native-install";
        auto path = install / L"native-full-data" / L"dualpc.json";
        auto exe = install / L"OKWW-DualPC-Native-Dev.exe";
        wchar_t module[32768] = {};
        GetModuleFileNameW(nullptr, module, 32768);
        fs::copy_file(module, exe, fs::copy_options::overwrite_existing);
        std::wstring command = L"\"" + exe.wstring() + L"\" --process-probe";
        STARTUPINFOW startup{}; startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        require(CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                              nullptr, nullptr, &startup, &process) != 0, "process probe launch failed");
        CloseHandle(process.hThread);
        try {
            require(okwwRunning(path), "native process was missed");
            require(!okwwRunning(root / L"dualpc" / L"kmbox_net" / L"dualpc.json"), "unrelated profile blocked");
            Options o; o.okwwPath = install; o.width = 2560; o.height = 1440;
            std::vector<std::string> notes;
            auto plan = okwwPlan(o, notes);
            WindowsSystem windows;
            Session session(root / L"busy-profile", windows);
            rejected([&] { session.apply(plan, "busy-test"); });
            require(!session.active(), "busy process created an active backup");
            rejected([&] { windows.write(plan.front(), plan.front().after); });
        } catch (...) { TerminateProcess(process.hProcess, 0); CloseHandle(process.hProcess); throw; }
        TerminateProcess(process.hProcess, 0);
        WaitForSingleObject(process.hProcess, 5000);
        CloseHandle(process.hProcess);
    });
    test("Preview excludes connection credentials", [&] {
        Options o; o.okwwPath = root / L"dualpc" / L"kmbox_net";
        std::vector<std::string> notes;
        auto preview = describePlan(okwwPlan(o, notes));
        require(preview.find("192.0.2.1") == std::string::npos && preview.find("AABBCCDD") == std::string::npos &&
                preview.find("capture.fps") != std::string::npos, "preview leaked private settings");
    });
    test("One restore conflict does not block independent items", [&] {
        MemorySystem m;
        Session s(root / L"partial-conflict", m);
        auto a = op("a", 1, 2), b = op("b", 3, 4);
        s.apply({a, b}, "x");
        m.write(a, 99);
        require(!s.restore() && m.read(a) == 99 && m.read(b) == 3, "independent rollback failed");
        m.write(a, 2);
        require(s.restore() && m.read(a) == 1, "retry did not finish");
    });
    test("SDR preview skips HDR that is already off without any writes", [] {
        MemorySystem system;
        Operation off;
        off.kind = "hdr"; off.label = "SDR";
        off.before = {{"supported", true}, {"enabled", false}};
        std::vector<std::string> notes;
        require(sdrPlan({off}, system, notes).empty() && system.writes == 0 && !notes.empty(), "disabled HDR was changed");
    });
    test("Non HDR monitor and missing HDR output are normal no ops", [] {
        MemorySystem system;
        Operation unsupported;
        unsupported.kind = "hdr";
        unsupported.before = {{"supported", false}, {"enabled", false}};
        std::vector<std::string> notes;
        require(sdrPlan({unsupported}, system, notes).empty(), "unsupported HDR was changed");
        require(sdrPlan({}, system, notes).empty() && system.writes == 0 && notes.size() == 2, "missing target failed");
    });
    test("Unavailable HDR query is skipped and does not fail the rest of a plan", [] {
        struct DriverWithoutHdr : MemorySystem {
            Json read(const Operation &) override { throw std::runtime_error("driver does not implement HDR"); }
        } system;
        Operation unavailable; unavailable.kind = "hdr";
        std::vector<std::string> notes;
        require(sdrPlan({unavailable}, system, notes).empty() && !notes.empty() && system.writes == 0,
                "unavailable HDR query blocked preview");
    });
    test("Mixed mirrored outputs change only enabled HDR and restore original state", [&] {
        MemorySystem system;
        std::vector<Operation> targets;
        for (int i = 0; i < 3; ++i) {
            Operation target; target.kind = "hdr"; target.target = {{"id", i}};
            target.before = {{"supported", i != 2}, {"enabled", i == 0}};
            targets.push_back(target);
        }
        std::vector<std::string> notes;
        auto plan = sdrPlan(targets, system, notes);
        require(plan.size() == 1 && plan[0].target["id"] == 0 && system.writes == 0, "wrong HDR targets");
        Session session(root / L"sdr-restore", system);
        session.apply(plan, "sdr-test");
        require(system.read(targets[0])["enabled"] == false && session.restore() &&
                system.read(targets[0])["enabled"] == true, "original HDR not restored");
    });
    test("Native preview with unmatched display does not require an HDR monitor", [] {
        Options options;
        options.display = options.mouse = options.keys = options.power = options.game = false;
        options.device = L"NO-SUCH-DISPLAY";
        WindowsSystem system;
        std::vector<std::string> notes;
        require(buildPlan(options, system, notes).empty() && !notes.empty(), "unmatched HDR output blocked preview");
    });
    test("Automatic profile chooses a reported 16 by 9 mode and retains high refresh", [] {
        Display display;
        display.device = L"DISPLAY"; display.primary = true;
        display.width = 2560; display.height = 1440; display.hz = 240;
        display.modes = {{1920,1080,60}, {2560,1440,144}, {2560,1440,240}};
        Options options;
        std::vector<std::string> notes;
        auto result = recommendedOptions(options, {display}, false, false, false, notes);
        require(result.width == 2560 && result.height == 1440 && result.hz == 240 && result.display &&
            result.hdr && result.mouse && !result.single && !result.game && !result.capture,
            "automatic host defaults require unavailable components or lose refresh");
    });
    test("Automatic ultrawide fallback uses only modes advertised by the display", [] {
        Display display;
        display.device = L"DISPLAY"; display.width = 3440; display.height = 1440; display.hz = 165;
        display.modes = {{3440,1440,165}, {1920,1080,60}, {1920,1080,144}, {1280,720,165}};
        std::vector<std::string> notes;
        auto result = recommendedOptions({}, {display}, false, true, false, notes);
        require(result.width == 1920 && result.height == 1080 && result.hz == 144 && result.game,
                "automatic mode is unsupported or stretched");
    });
    test("Automatic controller retains remote dimensions and avoids local display changes", [] {
        Options options; options.role = Role::Secondary; options.width = 1920; options.height = 1080;
        Display local; local.device = L"LOCAL"; local.width = 3840; local.height = 2160; local.hz = 60;
        local.modes = {{3840,2160,60}};
        std::vector<std::string> notes;
        auto result = recommendedOptions(options, {local}, false, true, true, notes);
        require(result.width == 1920 && result.height == 1080 && result.capture && result.keys && result.power &&
            !result.display && !result.game && !result.mouse && !result.hdr, "controller changed game host defaults");
    });
    test("Automatic remote session and missing modes degrade without mandatory selections", [] {
        std::vector<std::string> notes;
        auto remote = recommendedOptions({}, {}, true, false, false, notes);
        require(remote.role == Role::Secondary && !remote.display && !remote.game, "remote display was changed");
        Display display; display.device = L"DISPLAY"; display.modes = {{1920,1200,60}};
        auto local = recommendedOptions({}, {display}, false, false, false, notes);
        require(!local.display && !local.game && !local.capture && local.keys && local.power, "missing mode blocks automatic settings");
    });
    test("Automatic mirrored displays retain topology while SDR still handles each target", [] {
        Display display;
        display.device = L"MIRRORED"; display.targetCount = 2;
        display.width = 1920; display.height = 1080; display.hz = 240;
        display.modes = {{1920,1080,60}, {1920,1080,240}};
        std::vector<std::string> notes;
        auto result = recommendedOptions({}, {display}, false, true, false, notes);
        require(!result.display && result.hdr && result.game && result.width == 1920 && result.hz == 240,
                "automatic mode would require unmirroring displays");
        display.targetCount = 0;
        require(!recommendedOptions({}, {display}, false, true, false, notes).display,
                "unavailable display topology triggers a mode write");
    });
    test("Repeated restore is idempotent", [&] {
        MemorySystem m;
        Session s(root / L"idempotent", m);
        s.apply({op("x", 1, 2)}, "x");
        s.restore();
        int n = m.writes;
        require(s.restore() && m.writes == n, "second restore wrote settings");
    });
    Json report = {
        {"passed", passed},
        {"failed", failed},
        {"realSystemSettingsModified", false},
        {"nativeWriteScope",
         "Temporary files, fixture SQLite DB and dedicated HKCU Software/OKWWProfileStudio/Tests value only"},
        {"tests", results}};
    auto output = argc > 1 ? fs::absolute(argv[1]) : root / L"test-results.json";
    atomicWrite(output, report.dump(2));
    std::cout << passed << " passed, " << failed << " failed\n";
    return failed ? 1 : 0;
}
