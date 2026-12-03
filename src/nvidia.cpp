#include "core.h"
#include <shlobj.h>
#include <uiautomation.h>
#include <wrl/client.h>

namespace studio {
namespace {
using Microsoft::WRL::ComPtr;

fs::path registeredExecutable(const wchar_t *key) {
    wchar_t path[32768]{};
    DWORD bytes = sizeof(path);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"FullPath", RRF_RT_REG_SZ,
                     nullptr, path, &bytes) != ERROR_SUCCESS) return {};
    return path;
}

fs::path programFiles() {
    PWSTR folder = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &folder))) return {};
    fs::path result(folder);
    CoTaskMemFree(folder);
    return result;
}

struct WindowSearch {
    const fs::path &executable;
    HWND window = nullptr;
};

BOOL CALLBACK findAppWindow(HWND window, LPARAM parameter) {
    if (!IsWindowVisible(window)) return TRUE;
    wchar_t className[64]{};
    GetClassNameW(window, className, ARRAYSIZE(className));
    if (wcscmp(className, L"CEFCLIENT") != 0 && wcscmp(className, L"Chrome_WidgetWin_1") != 0)
        return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return TRUE;
    wchar_t path[32768]{};
    DWORD chars = ARRAYSIZE(path);
    bool ok = QueryFullProcessImageNameW(process, 0, path, &chars) != FALSE;
    CloseHandle(process);
    auto &search = *reinterpret_cast<WindowSearch *>(parameter);
    if (!ok || _wcsicmp(path, search.executable.c_str()) != 0) return TRUE;
    search.window = window;
    return FALSE;
}

ComPtr<IUIAutomationCondition> stringCondition(IUIAutomation *uia, PROPERTYID id, BSTR text) {
    VARIANT value{};
    value.vt = VT_BSTR;
    value.bstrVal = text;
    ComPtr<IUIAutomationCondition> condition;
    uia->CreatePropertyCondition(id, value, &condition);
    return condition;
}

// Preview runs on the UI thread; applying and restoring run on worker threads.
struct ComApartment {
    HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};

ComPtr<IUIAutomationTogglePattern> findFilterSwitch(const fs::path &app) {
    WindowSearch search{app};
    EnumWindows(findAppWindow, reinterpret_cast<LPARAM>(&search));
    if (!search.window) return {};
    ComPtr<IUIAutomation2> uia;
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&uia)))) return {};
    uia->put_ConnectionTimeout(800);
    uia->put_TransactionTimeout(800);
    ComPtr<IUIAutomationElement> root, heading;
    if (FAILED(uia->ElementFromHandle(search.window, &root))) return {};
    BSTR id = SysAllocString(L"preferences.featureReadiness.photoModeGameFilter.header");
    auto headerCondition = stringCondition(uia.Get(), UIA_AutomationIdPropertyId, id);
    SysFreeString(id);
    if (!headerCondition || FAILED(root->FindFirst(TreeScope_Descendants, headerCondition.Get(), &heading)) ||
        !heading) return {};
    BSTR name = nullptr;
    if (FAILED(heading->get_CurrentName(&name)) || !name) return {};
    auto named = stringCondition(uia.Get(), UIA_NamePropertyId, name);
    SysFreeString(name);
    ComPtr<IUIAutomationElementArray> matches;
    if (!named || FAILED(root->FindAll(TreeScope_Descendants, named.Get(), &matches)) || !matches) return {};
    int count = 0;
    matches->get_Length(&count);
    for (int i = 0; i < count; ++i) {
        ComPtr<IUIAutomationElement> el;
        ComPtr<IUIAutomationTogglePattern> toggle;
        if (FAILED(matches->GetElement(i, &el)) || !el) continue;
        BSTR role = nullptr, buttonId = nullptr;
        BOOL enabled = FALSE;
        el->get_CurrentAriaRole(&role);
        el->get_CurrentAutomationId(&buttonId);
        const std::wstring idText = buttonId ? buttonId : L"";
        const bool button = role && wcscmp(role, L"switch") == 0 && idText.size() >= 7 &&
                            idText.compare(idText.size() - 7, 7, L"-button") == 0;
        SysFreeString(role);
        SysFreeString(buttonId);
        if (button && SUCCEEDED(el->get_CurrentIsEnabled(&enabled)) && enabled &&
            SUCCEEDED(el->GetCurrentPatternAs(UIA_TogglePatternId, IID_PPV_ARGS(&toggle))) && toggle)
            return toggle;
    }
    return {};
}
std::optional<bool> readSwitch(IUIAutomationTogglePattern *control) {
    ToggleState state;
    if (!control || FAILED(control->get_CurrentToggleState(&state)) ||
        (state != ToggleState_On && state != ToggleState_Off)) return {};
    return state == ToggleState_On;
}
fs::path nvidiaExecutable() {
    const fs::path program = programFiles();
    for (bool modern : {true, false}) {
        const wchar_t *exe = modern ? L"NVIDIA App.exe" : L"NVIDIA GeForce Experience.exe";
        const wchar_t *subdir = modern ? L"NVIDIA App\\CEF" : L"NVIDIA GeForce Experience";
        auto registered = registeredExecutable(modern ? L"SOFTWARE\\NVIDIA Corporation\\Global\\NvApp"
                                                     : L"SOFTWARE\\NVIDIA Corporation\\Global\\GFExperience");
        for (const fs::path &candidate : {registered, program / L"NVIDIA Corporation" / subdir / exe}) {
            std::error_code error;
            if (!candidate.is_absolute() || _wcsicmp(candidate.filename().c_str(), exe) != 0 ||
                !fs::is_regular_file(candidate, error)) continue;
            return candidate;
        }
    }
    return {};
}

constexpr auto unavailable = "请打开 NVIDIA App → 设置 → 功能，保持「游戏滤镜及照片模式」开关可用后重试。";
} // namespace

NvidiaFilters detectNvidiaFilters() {
    auto exe = nvidiaExecutable();
    if (exe.empty()) return {};
    if (_wcsicmp(exe.filename().c_str(), L"NVIDIA App.exe") != 0)
        return {exe, "请在鸣潮中按 Alt+F3 打开 GeForce Experience 游戏滤镜，关闭当前滤镜样式。", {}};
    ComApartment com;
    auto enabled = readSwitch(findFilterSwitch(exe).Get());
    if (enabled == false) return {exe, "已从 NVIDIA App 设置页核实「游戏滤镜及照片模式」已关闭。", enabled};
    if (enabled == true) return {exe, "NVIDIA 游戏滤镜已开启。应用时将关闭该开关，下次启动鸣潮生效。", enabled};
    return {exe, "请打开 NVIDIA App → 设置 → 功能，保持「浮窗」下的「游戏滤镜及照片模式」可见，再预览以自动检查和关闭。", {}};
}

std::vector<Operation> nvidiaFilterPlan(const NvidiaFilters &filters) {
    if (filters.enabled != true) return {};
    Operation op;
    op.label = "关闭 NVIDIA 游戏滤镜及照片模式";
    op.kind = "nvidiaFilter";
    op.before = true;
    op.after = false;
    return {op};
}

bool readNvidiaFilterState() {
    ComApartment com;
    auto exe = nvidiaExecutable();
    auto enabled = exe.empty() ? std::nullopt : readSwitch(findFilterSwitch(exe).Get());
    require(enabled.has_value(), unavailable);
    return *enabled;
}

void writeNvidiaFilterState(bool requested) {
    ComApartment com;
    auto exe = nvidiaExecutable();
    require(!exe.empty(), unavailable);
    auto control = findFilterSwitch(exe);
    auto before = readSwitch(control.Get());
    require(before.has_value(), unavailable);
    if (*before == requested) return;
    require(SUCCEEDED(control->Toggle()), "NVIDIA App 未接受滤镜开关操作，请重新打开设置页后重试。");
    // A single Toggle event may recreate the web control. Never toggle twice on a delayed readback.
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (readSwitch(findFilterSwitch(exe).Get()) == requested) return;
        Sleep(80);
    }
    throw std::runtime_error(unavailable);
}
} // namespace studio
