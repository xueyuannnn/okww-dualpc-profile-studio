    test("Scalar DLSS and HDR apply and restore exact game settings", [&] {
        auto saved = fixture(root / L"graphics-scalar", false);
        Database db(saved / L"LocalStorage" / L"LocalStorage.db", true);
        db.exec("INSERT INTO LocalStorage VALUES('NvidiaSuperSamplingEnable','1'),"
                "('NvidiaSuperSamplingFrameGenerate','1'),('NvidiaSuperSamplingQuality','99'),"
                "('AutoRun','1'),('AutoSprint','1'),('ImageDisplayMode','1')");
        auto ini = saved / L"Config" / L"WindowsNoEditor" / L"GameUserSettings.ini";
        std::wstring original = L"[Other]\r\nbUseHDRDisplayOutput=True\r\n"
                                L"[/Script/Engine.GameUserSettings]\r\nbUseHDRDisplayOutput=True\r\n"
                                L"HDRDisplayOutputNits=1000\r\n";
        auto encoded = std::string("\xff\xfe", 2) +
                       std::string(reinterpret_cast<const char *>(original.data()), original.size() * 2);
        atomicWrite(ini, encoded);
        std::vector<std::string> notes;
        auto plan = gamePlan(saved, 1920, 1080, 60, notes);
        WindowsSystem w;
        for (const auto &o : plan)
            require(w.read(o) == o.before, "preview missing original value");
        Session s(root / L"graphics-scalar-session", w);
        s.apply(plan, "game-test");
        auto patched = readFile(ini);
        std::wstring decoded((patched.size() - 2) / 2, 0);
        memcpy(decoded.data(), patched.data() + 2, patched.size() - 2);
        require(patched.rfind("\xff\xfe", 0) == 0 &&
                    decoded.find(L"[Other]\r\nbUseHDRDisplayOutput=True") != std::wstring::npos &&
                    decoded.find(L"bUseHDRDisplayOutput=False") != std::wstring::npos &&
                    decoded.find(L"HDRDisplayOutputNits=1000") != std::wstring::npos, "HDR INI patch failed");
        require(db.get("NvidiaSuperSamplingEnable") == "0" && db.get("NvidiaSuperSamplingFrameGenerate") == "0" &&
                    db.get("AutoRun") == "1" && db.get("AutoSprint") == "1" &&
                    db.get("NvidiaSuperSamplingQuality") == "99" &&
                    db.get("ImageDisplayMode") == "1", "graphics DB update incorrect");
        require(s.restore() && db.get("NvidiaSuperSamplingEnable") == "1" &&
                    db.get("NvidiaSuperSamplingFrameGenerate") == "1" &&
                    db.get("AutoRun") == "1" && db.get("AutoSprint") == "1" &&
                    readFile(ini) == encoded, "graphics restore failed");
    });
    test("Legacy and scalar graphics coexist; unknown encodings are preserved", [&] {
        auto saved = fixture(root / L"graphics-legacy");
        Database db(saved / L"LocalStorage" / L"LocalStorage.db", true);
        auto original = Json::parse(*db.get("GameQualitySetting"));
        original["KeyNvidiaSuperSamplingEnable"] = 1;
        original["KeyNvidiaSuperSamplingFrameGenerate"] = "future";
        db.set("GameQualitySetting", original.dump(2));
        db.exec("INSERT INTO LocalStorage VALUES('NvidiaSuperSamplingEnable','1'),"
                "('NvidiaSuperSamplingFrameGenerate','auto'),('ImageDisplayMode','2')");
        std::vector<std::string> notes;
        auto plan = gamePlan(saved, 1920, 1080, 60, notes);
        WindowsSystem w;
        Session s(root / L"graphics-legacy-session", w);
        s.apply(plan, "game-test");
        auto applied = Json::parse(*db.get("GameQualitySetting"));
        require(applied.at("KeyNvidiaSuperSamplingEnable") == 0 &&
                    applied.at("KeyNvidiaSuperSamplingFrameGenerate") == "future" &&
                    db.get("NvidiaSuperSamplingEnable") == "0" &&
                    db.get("NvidiaSuperSamplingFrameGenerate") == "auto" && db.get("ImageDisplayMode") == "2",
                "unknown setting or unrelated display mode overwritten");
        auto status = gameGraphicsStatus(saved);
        auto contains = [&](const std::string &needle) {
            for (const auto &line : status)
                if (line.find(needle) != std::string::npos)
                    return true;
            return false;
        };
        require(contains("编码未知") && contains("游戏全局滤镜") && contains("预设无法") &&
                    contains("游戏 HDR 输出（GameUserSettings.ini）· 已关闭"), "inaccurate graphics audit");
        require(s.restore() && *db.get("GameQualitySetting") == original.dump(2), "original JSON lost");
    });
    test("Graphic settings changed after preview require a new preview", [&] {
        auto saved = fixture(root / L"graphics-conflict", false);
        Database db(saved / L"LocalStorage" / L"LocalStorage.db", true);
        db.exec("INSERT INTO LocalStorage VALUES('NvidiaSuperSamplingEnable','1')");
        std::vector<std::string> notes;
        auto plan = gamePlan(saved, 1920, 1080, 60, notes);
        WindowsSystem w;
        Session s(root / L"graphics-conflict-session", w);
        db.set("NvidiaSuperSamplingEnable", "0");
        rejected([&] { s.apply(plan, "game-test"); });
        require(db.get("PcWindowMode") == "1", "stale database preview wrote settings");
        db.set("NvidiaSuperSamplingEnable", "1");
        auto ini = saved / L"Config" / L"WindowsNoEditor" / L"GameUserSettings.ini";
        atomicWrite(ini, "[User]\r\nExternal=1\r\n");
        rejected([&] { s.apply(plan, "game-test"); });
        require(db.get("PcWindowMode") == "1" && readFile(ini).find("External=1") != std::string::npos,
                "stale INI preview overwrote external edit");
    });
