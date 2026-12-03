    test("Device draft source and recognition mode select the correct machine role", [&] {
        auto install = root / L"role-audit" / L"native-full-data";
        Json active = {{"capture", {{"source", "card"}}}, {"kmbox", Json::object()}};
        atomicWrite(install / L"dualpc.json", active.dump());
        require(inspectOkww(install).suggestedRole == Role::Secondary, "capture card is a controller");
        for (const auto &[source, mode, role] : std::vector<std::tuple<std::string, std::string, Role>>{
            {"desktop", "local", Role::Local}, {"desktop", "remote", Role::Secondary},
            {"desktop", "cloud_window", Role::Secondary}, {"browser", "local", Role::Secondary}}) {
            Json draft = {{"config", {{"capture", {{"source", source}, {"recognition_mode", mode}}}}}};
            atomicWrite(install / L"native-device-settings.json", draft.dump());
            require(inspectOkww(install).suggestedRole == role, "wrong role for " + source + "/" + mode);
        }
    });
    test("Automatic audit preserves geometry and partial native device settings", [&] {
        auto install = root / L"geometry-audit" / L"native-full-data";
        Json capture = {{"source", "card"}, {"width", 2560}, {"height", 1440}, {"fps", 120},
                        {"fourcc", "P010"}, {"crop", {1850, 1000, 640, 360}},
                        {"output_width", 1280}, {"output_height", 720}, {"device_index", 7}};
        Json box = {{"protocol", "kmbox_net"}, {"desktop_width", 3440}, {"desktop_height", 1440},
                    {"counts_per_pixel_x", 1.83}, {"counts_per_pixel_y", 1.24}};
        Json active = {{"capture", capture}, {"kmbox", box}};
        Json draft = {{"config", {{"capture", {{"source", "desktop"}, {"recognition_mode", "remote"}}}}},
                      {"manual_capture", true}, {"manual_values", {{"capture.width", 1280}}}};
        atomicWrite(install / L"dualpc.json", active.dump(4));
        atomicWrite(install / L"native-device-settings.json", draft.dump(4));
        Options o;
        o.okwwPath = install;
        o.preserveCaptureGeometry = true;
        o.width = 3440; o.height = 1440;
        std::vector<std::string> notes;
        auto plan = okwwPlan(o, notes);
        auto unpack = [](const Operation &op) {
            auto bytes = unhex(op.after.at("bytes"));
            return Json::parse(std::string(bytes.begin(), bytes.end()));
        };
        auto expectedActive = active;
        expectedActive["capture"]["fourcc"] = "NV12";
        require(unpack(plan[0]) == expectedActive, "automatic audit overwrote calibration or card mode");
        draft["config"]["capture"]["fourcc"] = "P010";
        require(unpack(plan[1]) == draft, "partial DXGI draft unexpectedly inherited a changed card field");
        atomicWrite(install / L"dualpc.json", expectedActive.dump(4));
        atomicWrite(install / L"native-device-settings.json", draft.dump(4));
        auto again = okwwPlan(o, notes);
        require(again[0].before == again[0].after && again[1].before == again[1].after,
                "unchanged native settings were reformatted or rewritten");
    });
    test("Manual capture synchronization respects inactive input calibration and dormant device fields", [&] {
        auto install = root / L"manual-input-audit" / L"native-full-data";
        Json box = {{"protocol", "sendinput"}, {"desktop_width", 3200}, {"desktop_height", 1800},
                    {"counts_per_pixel_x", 2.7}, {"counts_per_pixel_y", 1.9}};
        for (const auto &source : {"card", "desktop", "browser"}) {
            Json active = {{"capture", {{"source", source}, {"width", 1280}, {"height", 720},
                           {"recognition_mode", "local"}}}, {"kmbox", box}};
            if (std::string(source) != "card") active["kmbox"]["protocol"] = "kmbox_net";
            Json draft = {{"config", Json::object()}, {"manual_capture", false},
                          {"manual_values", {{"capture.width", 1280}, {"capture.height", 720}}}};
            atomicWrite(install / L"dualpc.json", active.dump());
            atomicWrite(install / L"native-device-settings.json", draft.dump(4));
            Options o;
            o.okwwPath = install;
            std::vector<std::string> notes;
            auto ops = okwwPlan(o, notes);
            auto bytes = unhex(ops[0].after.at("bytes"));
            auto after = Json::parse(std::string(bytes.begin(), bytes.end()));
            require(after["kmbox"] == active["kmbox"], "dormant box coordinates changed");
            if (std::string(source) == "card") require(after["capture"]["width"] == o.width, "manual card size ignored");
            else require(after == active, "desktop or browser profile changed");
            require(ops[1].before == ops[1].after, "empty inherited draft or inactive manual mode overwritten");
        }
    });
    test("Audit checks the recognition settings actually consumed by each source", [&] {
        auto install = root / L"recognition-audit" / L"native-full-data";
        Json active = {{"capture", {{"source", "desktop"}, {"recognition_mode", "local"},
                                    {"output_width", 1280}, {"output_height", 720}}},
                       {"original_pc", {{"recognition_width", 1024}, {"recognition_height", 768}}},
                       {"kmbox", Json::object()}};
        Json draft = {{"config", {{"capture", {{"recognition_mode", "remote"}}}}}};
        atomicWrite(install / L"dualpc.json", active.dump());
        atomicWrite(install / L"native-device-settings.json", draft.dump());
        Options o;
        o.okwwPath = install;
        o.preserveCaptureGeometry = true;
        std::vector<std::string> notes;
        auto ops = okwwPlan(o, notes);
        bool warnedActive = false, warnedDraft = false;
        for (const auto &note : notes) {
            if (note.find("生效配置的识别分辨率") != std::string::npos) warnedActive = true;
            if (note.find("设备草稿的识别分辨率") != std::string::npos) warnedDraft = true;
        }
        require(warnedActive && !warnedDraft, "validated a dormant recognition size");
        require(ops[0].after == ops[0].before && ops[1].after == ops[1].before,
                "read-only recognition check rewrote a profile");
    });
