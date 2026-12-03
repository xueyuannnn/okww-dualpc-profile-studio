#pragma once
#include "core.h"
#include <d2d1.h>
#include <dwrite.h>
#include <future>
#include <map>
#include <mutex>
#include <tuple>
#include <wrl/client.h>
namespace studio {
template <class T> using Com = Microsoft::WRL::ComPtr<T>;
struct Hit {
    int id;
    D2D1_RECT_F rect;
    std::wstring label;
};
struct JobResult {
    bool ok = false, applied = false, display = false;
    std::string message;
};
class App {
    enum class Detail { None, Preview, Audit, Error };
    enum class Dialog { None, Apply, Display, Close };
    struct DetailRow {
        std::wstring title, body, badge;
        unsigned accent = 0x2874D8;
    };
    struct DetailSection {
        std::wstring title;
        std::vector<DetailRow> rows;
    };
    HWND hwnd_ = nullptr;
    Com<ID2D1Factory> factory_;
    Com<IDWriteFactory> textFactory_;
    Com<ID2D1HwndRenderTarget> screen_;
    ID2D1RenderTarget *rt_ = nullptr;
    ID2D1RenderTarget *brushTarget_ = nullptr;
    std::map<unsigned long long, Com<ID2D1SolidColorBrush>> brushes_;
    std::map<int, Com<IDWriteTextFormat>> fonts_;
    std::map<std::tuple<std::wstring, int, int, int>, Com<IDWriteTextLayout>> layouts_;
    std::vector<Hit> hits_;
    std::map<int, float> hover_;
    std::map<int, float> switchState_, switchTarget_;
    std::vector<std::wstring> logs_;
    std::mutex logMutex_;
    std::vector<Display> displays_;
    size_t displayIndex_ = 0;
    WindowsSystem system_;
    fs::path root_;
    std::unique_ptr<Session> session_;
    Options options_;
    OkwwInstallation installation_;
    std::vector<Operation> preparedPlan_;
    std::wstring planSummary_;
    std::vector<std::string> planNotes_;
    Detail detail_ = Detail::None;
    Dialog dialog_ = Dialog::None;
    std::vector<DetailSection> detailSections_;
    fs::path nvidiaApp_;
    bool advanced_ = false;
    bool manualOkwwPath_ = false, manualRole_ = false;
    std::future<JobResult> job_;
    int page_ = 0, hoverId_ = 0, focus_ = -1;
    bool active_ = false, busy_ = false, reduced_ = false, smoke_ = false, tracking_ = false, dirty_ = true;
    bool checklist_[8] = {};
    float navY_ = 178, pageAge_ = 1, clock_ = 0, toastAge_ = 10, scale_ = 1, offsetX_ = 0, offsetY_ = 0;
    float dialogAge_ = 1, hitOffsetY_ = 0, detailScroll_ = 0, detailScrollLimit_ = 0;
    std::optional<float> detailScrollGrab_;
    std::wstring toast_, status_ = L"就绪 · 尚未修改任何设置";
    ULONGLONG lastTick_ = 0, confirmDeadline_ = 0;
    std::string pendingError_;
    void initGraphics();
    ID2D1SolidColorBrush *solid(unsigned color, float alpha = 1);
    void paint();
    void draw();
    void pageOverview();
    void pageDisplay();
    void pageGame();
    void pageBackup();
    void pageLogs();
    void pageDetails();
    void drawDialog(float enter);
    void drawStatus();
    IDWriteTextLayout *textLayout(const std::wstring &s, float w, float h, int size, bool bold);
    void text(const std::wstring &s, float x, float y, float w, float h, int size = 14,
              unsigned color = 0x5B7392, bool bold = false);
    void box(float x, float y, float w, float h, unsigned color, float radius = 14, float opacity = 1);
    void outline(float x, float y, float w, float h, unsigned color, float radius = 14, float opacity = 1);
    void line(float x1, float y1, float x2, float y2, unsigned color, float opacity = 1, float width = 1);
    void circle(float x, float y, float radius, unsigned color, float opacity = 1);
    void gradient(float x, float y, float w, float h, unsigned a, unsigned b, float radius = 18);
    void button(int id, const std::wstring &label, float x, float y, float w, float h, bool primary = false);
    void toggle(int id, const std::wstring &label, const std::wstring &subtitle, float x, float y, float w,
                bool value);
    void pill(const std::wstring &label, float x, float y, float w, unsigned color = 0x2874D8);
    void hit(int id, const std::wstring &label, float x, float y, float w, float h);
    void icon(int kind, float x, float y, unsigned color = 0x6D84A2, float size = 20);
    void monitorArt(float x, float y, float w, float h, bool twin = false);
    void tick();
    void command(int id);
    void toast(const std::wstring &message);
    void chooseFolder(bool game);
    void refreshSession();
    void startApply();
    bool preparePlan();
    void detectInstallation();
    void useInstallation(const OkwwInstallation &installation);
    void refreshAutomatic(bool report = false);
    void startRestore();
    void log(const std::string &s);
    void selectRole(Role role);
    void setPage(int page);
    void setDialog(Dialog dialog);
    void openDetails(Detail detail);
    void showPreview();
    void showAudit();
    void scrollDetails(float delta);
    bool detailScrollBar(float x, float y);
    void dragDetailScroll(float y);
    void launchWatchdog();

  public:
    explicit App(fs::path dataRoot = {}, bool smoke = false);
    ~App();
    int run(HINSTANCE instance, int show);
    bool screenshot(const fs::path &path, int page, int width = 1200, int height = 800);
    Json smokeTest(const fs::path &folder);
    static LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM w, LPARAM l);
};
int watchdog(DWORD parent, const fs::path &root, const std::wstring &readyEvent);
} // namespace studio
