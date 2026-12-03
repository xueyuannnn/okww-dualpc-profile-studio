#include "core.h"
#include <algorithm>
#include <cmath>
#include <shlobj.h>
#include <shobjidl.h>
#include <sstream>
#include <wrl/client.h>
namespace studio {
static void validConfig(const Json &j) {
    require(j.is_object() && j.contains("capture") && j["capture"].is_object() &&
                j.contains("kmbox") && j["kmbox"].is_object(),
            "不是兼容的 OKWW 双机配置结构");
}
static std::string captureSource(const Json &capture) {
    auto source = capture.value("source", std::string("card"));
    require(source == "card" || source == "desktop" || source == "browser",
            "未知的 OKWW 画面来源，请在 OKWW 内配置后再重试");
    if (source == "desktop" && capture.value("recognition_mode", std::string()) == "cloud_window")
        return "browser";
    return source;
}
static Role profileRole(const Json &capture) {
    if (captureSource(capture) == "desktop" && capture.value("recognition_mode", std::string()) != "remote")
        return Role::Local;
    return Role::Secondary;
}
static void checkRecognitionSize(const Json &config, const std::string &name, std::vector<std::string> &notes) {
    const bool local = profileRole(config.at("capture")) == Role::Local;
    const char *section = local ? "original_pc" : "capture";
    const char *widthKey = local ? "recognition_width" : "output_width";
    const char *heightKey = local ? "recognition_height" : "output_height";
    // Omitted native fields inherit 1920 x 1080 from Config::defaults().
    if (!config.contains(section)) return;
    const auto &dimensions = config.at(section);
    if (dimensions.is_object()) {
        auto number = [&](const char *key, double fallback) {
            if (!dimensions.contains(key)) return fallback;
            const auto &value = dimensions.at(key);
            return value.is_number() ? value.get<double>() : 0.0;
        };
        double width = number(widthKey, 1920), height = number(heightKey, 1080);
        if (width >= 1280 && width <= 8192 && height >= 720 && height <= 8192 &&
            std::trunc(width) == width && std::trunc(height) == height &&
            (local ? std::abs(width * 9 - height * 16) <= 16 : std::abs(width / height - 16.0 / 9) <= 0.01))
            return;
    }
    notes.push_back(name + "的识别分辨率不符合 OKWW 要求。请在 OKWW 设备页选择 16:9、至少 1280×720 的识别分辨率。");
}
static Json draftConfig(Json active, const Json &draft) {
    require(draft.is_object() && draft.contains("config") && draft["config"].is_object(),
            "设备草稿结构未知，请在 OKWW 内核对设备设置");
    // The native device page overlays one level of fields in each saved section.
    for (const auto &[section, incoming] : draft["config"].items()) {
        if (incoming.is_object() && active.contains(section) && active[section].is_object())
            active[section].update(incoming);
        else active[section] = incoming;
    }
    validConfig(active);
    return active;
}
OkwwInstallation inspectOkww(const fs::path &selected) {
    require(!selected.empty(), "请选择 OKWW 安装目录或配置目录");
    auto p = fs::absolute(selected).lexically_normal();
    if (fs::is_regular_file(p)) p = p.parent_path();
    OkwwInstallation r;
    // The native executable always reads this profile, even when the checkout
    // also contains the Python edition's dualpc.json.
    if (fs::is_regular_file(p / L"native-full-data" / L"dualpc.json")) {
        r.root = p;
        r.config = p / L"native-full-data" / L"dualpc.json";
        r.kind = "原生安装版";
    } else if (fs::is_regular_file(p / L"dualpc.json")) {
        r.config = p / L"dualpc.json";
        r.root = p.filename() == L"native-full-data" ? p.parent_path() : p;
        r.kind = p.filename() == L"native-full-data" ? "原生安装版" : "源码/便携配置";
    } else throw std::runtime_error("未找到 native-full-data/dualpc.json 或 dualpc.json；请先运行 OKWW 一次");
    auto j = Json::parse(readFile(r.config));
    validConfig(j);
    r.source = captureSource(j["capture"]);
    r.suggestedRole = profileRole(j["capture"]);
    auto draft = r.config.parent_path() / L"native-device-settings.json";
    if (fs::is_regular_file(draft)) {
        r.draft = draft;
        try {
            auto effective = draftConfig(j, Json::parse(readFile(draft)));
            r.suggestedRole = profileRole(effective["capture"]);
        } catch (const std::exception &) {
            // Detection still belongs to this installation. Preview will report
            // the invalid draft before any files are written.
        }
    }
    auto package = r.root / L"PACKAGE.json";
    if (fs::is_regular_file(package)) {
        auto metadata = Json::parse(readFile(package));
        r.version = metadata.value("release_version", metadata.value("version", std::string()));
    }
    return r;
}
OkwwInstallation detectOkww() {
    // Resolve the user's real desktop shortcut before considering a checkout.
    for (auto folder : {FOLDERID_Desktop, FOLDERID_PublicDesktop}) {
        PWSTR location = nullptr;
        if (FAILED(SHGetKnownFolderPath(folder, 0, nullptr, &location))) continue;
        fs::path desktop(location);
        CoTaskMemFree(location);
        std::error_code error;
        for (const auto &entry : fs::directory_iterator(desktop, error)) {
            if (entry.path().extension() != L".lnk") continue;
            Microsoft::WRL::ComPtr<IShellLinkW> link;
            Microsoft::WRL::ComPtr<IPersistFile> file;
            if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(link.GetAddressOf()))) || FAILED(link.As(&file)) ||
                FAILED(file->Load(entry.path().c_str(), STGM_READ))) continue;
            wchar_t target[32768] = {};
            if (FAILED(link->GetPath(target, 32768, nullptr, SLGP_RAWPATH)) ||
                !isOkwwProcess(fs::path(target).filename().wstring())) continue;
            try { return inspectOkww(fs::path(target)); } catch (...) {}
        }
    }
    wchar_t module[32768] = {};
    GetModuleFileNameW(nullptr, module, 32768);
    auto p = fs::path(module).parent_path();
    for (int depth = 0; depth < 5 && !p.empty(); ++depth) {
        for (const auto &candidate : {p / L"dist-native" / L"OKWW-DualPC-Native-delivery" /
                                         L"OKWW-DualPC-Native-personal", p}) {
            try { return inspectOkww(candidate); } catch (...) {}
        }
        auto parent = p.parent_path();
        if (parent == p) break;
        p = parent;
    }
    return {};
}
static Json syncConfig(Json j, const Options &o, bool native) {
    validConfig(j);
    auto &c = j["capture"];
    auto source = captureSource(c);
    // An absent fourcc inherits NV12 from the native application's defaults.
    if (native && source == "card" && c.contains("fourcc")) c["fourcc"] = "NV12";
    if (o.preserveCaptureGeometry) return j;
    if (source == "card") {
        if (c.contains("crop") && !c["crop"].is_null()) {
            const auto &crop = c["crop"];
            require(crop.is_array() && crop.size() == 4 &&
                std::all_of(crop.begin(), crop.end(), [](const auto &v) { return v.is_number_integer(); }),
                "已有裁剪结构未知，请在 OKWW 中核对裁剪后再同步尺寸");
            auto x = crop[0].get<long long>(), y = crop[1].get<long long>();
            auto width = crop[2].get<long long>(), height = crop[3].get<long long>();
            require(x >= 0 && y >= 0 && width > 0 && height > 0 && x <= o.width - width &&
                y <= o.height - height, "已有裁剪超出新尺寸，请先在 OKWW 中调整裁剪");
        }
        c["width"] = o.width;
        c["height"] = o.height;
    }
    const bool externalInput = (source == "card" ||
        (source == "desktop" && c.value("recognition_mode", std::string()) == "remote")) &&
        j["kmbox"].value("protocol", std::string("kmbox_net")) != "sendinput";
    if (externalInput) {
        j["kmbox"]["desktop_width"] = o.width;
        j["kmbox"]["desktop_height"] = o.height;
    }
    return j;
}
std::vector<Operation> okwwPlan(const Options &o, std::vector<std::string> &notes) {
    if (!o.preserveCaptureGeometry)
        require(o.width >= 1280 && o.width <= 7680 && o.width * 9 == static_cast<long long>(o.height) * 16,
                "OKWW 尺寸必须为受支持的 16:9 分辨率");
    auto installation = inspectOkww(o.okwwPath);
    auto activeBytes = readFile(installation.config);
    auto active = Json::parse(activeBytes);
    bool native = installation.config.parent_path().filename() == L"native-full-data" || !installation.draft.empty();
    auto plannedActive = syncConfig(active, o, native);
    if (native) checkRecognitionSize(plannedActive, "生效配置", notes);
    std::vector<Operation> result;
    auto add = [&](const fs::path &path, const std::string &label, const std::string &bytes,
                   const Json &original, const Json &planned) {
        Operation op;
        op.label = label;
        op.kind = "file";
        op.target = {{"path", utf8(path.wstring())}, {"okww", true}};
        op.before = {{"exists", true}, {"bytes", hex(bytes.data(), bytes.size())}};
        op.after = op.before;
        if (original != planned) {
            auto updated = planned.dump(2) + "\n";
            op.after["bytes"] = hex(updated.data(), updated.size());
        }
        result.push_back(op);
    };
    add(installation.config, "OKWW 生效配置", activeBytes, active, plannedActive);
    if (!installation.draft.empty()) {
        auto bytes = readFile(installation.draft);
        auto original = Json::parse(bytes);
        auto draft = original;
        auto effective = draftConfig(active, draft);
        auto planned = syncConfig(effective, o, native);
        checkRecognitionSize(planned, "设备草稿", notes);
        auto inherited = draftConfig(plannedActive, draft);
        // Keep a partial draft partial. A field already inherited from the updated
        // active profile needs no override in the device page's saved settings.
        for (const auto &section : {"capture", "kmbox"}) {
            for (const auto &[key, value] : planned[section].items()) {
                if (!inherited[section].contains(key) || inherited[section][key] != value)
                    draft["config"][section][key] = value;
            }
        }
        if (!o.preserveCaptureGeometry && captureSource(effective["capture"]) == "card" &&
            draft.value("manual_capture", false) && draft.contains("manual_values") && draft["manual_values"].is_object()) {
            draft["manual_values"]["capture.width"] = o.width;
            draft["manual_values"]["capture.height"] = o.height;
        }
        add(installation.draft, "OKWW 设备草稿", bytes, original, draft);
    }
    if (o.preserveCaptureGeometry)
        notes.push_back("自动保留每个画面来源的采集分辨率、帧率、裁剪、推理尺寸及输入坐标标定。");
    else notes.push_back("按所选尺寸同步采集卡和正在使用的外接盒子桌面范围，保留帧率、裁剪及推理尺寸。");
    notes.push_back("已识别 " + installation.kind + " " + installation.version + "，保留当前设备、窗口目标、输入协议及校准参数。");
    return result;
}
std::string describePlan(const std::vector<Operation> &ops) {
    std::ostringstream out;
    for (const auto &op : ops) {
        out << (op.before == op.after ? "[保持] " : "[修改] ") << op.label << "\n";
        if (op.kind == "file") {
            out << op.target.at("path").get<std::string>() << "\n";
            if (op.target.value("okww", false)) {
                auto beforeBytes = unhex(op.before.at("bytes"));
                auto afterBytes = unhex(op.after.at("bytes"));
                auto b = Json::parse(std::string(beforeBytes.begin(), beforeBytes.end()));
                auto a = Json::parse(std::string(afterBytes.begin(), afterBytes.end()));
                if (b.contains("config")) { b = Json(b["config"]); a = Json(a["config"]); }
                for (auto key : {"source", "recognition_mode", "width", "height", "fps", "fourcc", "output_width", "output_height"})
                    if (a.contains("capture") && a["capture"].contains(key))
                        out << "  capture." << key << ": " << (b.contains("capture") ? b["capture"].value(key, Json()) : Json()).dump()
                            << " → " << a["capture"][key].dump() << "\n";
                if (a.contains("kmbox") && a["kmbox"].contains("desktop_width") && a["kmbox"].contains("desktop_height"))
                    out << "  盒子桌面范围 " << a["kmbox"]["desktop_width"] << " × "
                        << a["kmbox"]["desktop_height"] << "\n";
            }
        }
    }
    return out.str();
}
} // namespace studio
