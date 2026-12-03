#include "ui.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <dwmapi.h>
#include <set>
#include <shellapi.h>
#include <shobjidl.h>
#include <thread>
#include <wincodec.h>
namespace studio {
static D2D1_COLOR_F color(unsigned c, float a = 1) {
    return D2D1::ColorF(((c >> 16) & 255) / 255.f, ((c >> 8) & 255) / 255.f, (c & 255) / 255.f, a);
}
static D2D1_RECT_F rect(float x, float y, float w, float h) {
    return D2D1::RectF(x, y, x + w, y + h);
}
static float entrance(float age, bool reduced) {
    return reduced ? 1.f : 1.f - powf(std::max(0.f, 1.f - age / .32f), 3.f);
}
static void checkHr(HRESULT hr) {
    require(SUCCEEDED(hr), "图形组件错误: " + utf8(errorText((DWORD)hr)));
}
App::App(fs::path root, bool smoke) : root_(root.empty() ? dataDirectory() : std::move(root)), smoke_(smoke) {
    initGraphics();
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    reduced_ = !animate;
    displays_ = enumerateDisplays();
    for (size_t i = 0; i < displays_.size(); i++)
        if (displays_[i].primary) {
            displayIndex_ = i;
            break;
        }
    if (!displays_.empty())
        options_.device = displays_[displayIndex_].device;
    session_ = std::make_unique<Session>(root_, system_);
    refreshSession();
    if (!smoke_) {
        options_.gamePath = detectGame();
        detectInstallation();
        try {
            auto preferences = root_ / L"preferences.json";
            wchar_t module[32768] = {};
            GetModuleFileNameW(nullptr, module, 32768);
            if (!fs::exists(preferences)) preferences = fs::path(module).parent_path() / L"personal-defaults.json";
            if (fs::exists(preferences)) {
                auto p = Json::parse(readFile(preferences));
                auto selected = preferredInstallation(installation_, p);
                if (selected.config != installation_.config) useInstallation(selected);
                manualOkwwPath_ = p.value("manualOkwwPath", false) &&
                    !selected.config.empty() && selected.root == fs::path(wide(p.value("okwwPath", std::string())));
                manualRole_ = p.value("manualRole", false);
                selectRole(preferredRole(installation_, p));
                auto saved = findGameSaved(wide(p.value("gamePath", std::string())));
                if (!saved.empty()) options_.gamePath = saved;
                if (installation_.config.empty()) {
                    options_.width = p.value("width", 1920);
                    options_.height = p.value("height", 1080);
                }
                options_.hz = p.value("hz", 60);
                options_.fps = p.value("fps", 60);
                reduced_ = p.value("reducedMotion", reduced_);
                auto savedDevice = wide(p.value("device", utf8(options_.device)));
                for (size_t i = 0; i < displays_.size(); i++)
                    if (displays_[i].device == savedDevice) {
                        displayIndex_ = i;
                        options_.device = savedDevice;
                    }
                if (p.contains("switches")) {
                    auto &s = p["switches"];
                    options_.display = s.value("display", options_.display);
                    options_.single = s.value("single", options_.single);
                    options_.mouse = s.value("mouse", options_.mouse);
                    options_.keys = s.value("keys", options_.keys);
                    options_.power = s.value("power", options_.power);
                    options_.hdr = s.value("hdr", options_.hdr);
                    options_.game = s.value("game", options_.game);
                    options_.capture = s.value("capture", options_.capture);
                    options_.dvr = s.value("dvr", options_.dvr);
                }
            }
        } catch (const std::exception &e) {
            log(std::string("偏好设置读取失败，已使用默认值：") + e.what());
        }
        if (GetSystemMetrics(SM_REMOTESESSION))
            selectRole(Role::Secondary);
        refreshAutomatic();
    }
    log("OKWW DualPC Profile Studio 1.3.2 · 原生 C++ / Direct2D / DirectWrite");
    log("启动检测仅读取设置；应用按钮才会备份和写入。");
}
App::~App() {
    if (job_.valid())
        job_.wait();
    if (!smoke_)
        try {
            Json p = {{"role", (int)options_.role},
                      {"manualRole", manualRole_},
                      {"manualOkwwPath", manualOkwwPath_},
                      {"gamePath", utf8(options_.gamePath.wstring())},
                      {"okwwPath", utf8(options_.okwwPath.wstring())},
                      {"width", options_.width},
                      {"height", options_.height},
                      {"hz", options_.hz},
                      {"fps", options_.fps},
                      {"device", utf8(options_.device)},
                      {"reducedMotion", reduced_},
                      {"switches",
                       {{"display", options_.display},
                        {"single", options_.single},
                        {"mouse", options_.mouse},
                        {"keys", options_.keys},
                        {"power", options_.power},
                        {"hdr", options_.hdr},
                        {"game", options_.game},
                        {"capture", options_.capture},
                        {"dvr", options_.dvr}}}};
            atomicWrite(root_ / L"preferences.json", p.dump(2));
        } catch (...) {
        }
}
void App::initGraphics() {
    checkHr(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.GetAddressOf()));
    checkHr(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                (IUnknown **)textFactory_.GetAddressOf()));
}
ID2D1SolidColorBrush *App::solid(unsigned c, float alpha) {
    if (brushTarget_ != rt_) {
        brushes_.clear();
        brushTarget_ = rt_;
    }
    unsigned byte = (unsigned)std::clamp((int)lroundf(alpha * 255), 0, 255);
    unsigned long long key = ((unsigned long long)c << 8) | byte;
    auto it = brushes_.find(key);
    if (it == brushes_.end()) {
        Com<ID2D1SolidColorBrush> brush;
        checkHr(rt_->CreateSolidColorBrush(color(c, byte / 255.f), brush.GetAddressOf()));
        it = brushes_.emplace(key, std::move(brush)).first;
    }
    return it->second.Get();
}
IDWriteTextLayout *App::textLayout(const std::wstring &s, float w, float h, int size, bool bold) {
    int key = size * 2 + (bold ? 1 : 0);
    if (!fonts_.count(key)) {
        Com<IDWriteTextFormat> f;
        checkHr(textFactory_->CreateTextFormat(
            L"Microsoft YaHei UI", nullptr, bold ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, (FLOAT)size, L"zh-CN", f.GetAddressOf()));
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        fonts_[key] = f;
    }
    auto layoutKey = std::make_tuple(s, key, (int)lroundf(w * 10), (int)lroundf(h * 10));
    if (layouts_.size() > 1024)
        layouts_.clear();
    auto it = layouts_.find(layoutKey);
    if (it == layouts_.end()) {
        Com<IDWriteTextLayout> layout;
        checkHr(textFactory_->CreateTextLayout(s.c_str(), (UINT32)s.size(), fonts_[key].Get(), w, h,
                                               layout.GetAddressOf()));
        it = layouts_.emplace(std::move(layoutKey), std::move(layout)).first;
    }
    return it->second.Get();
}
void App::text(const std::wstring &s, float x, float y, float w, float h, int size, unsigned c, bool bold) {
    rt_->DrawTextLayout({x, y}, textLayout(s, w, h, size, bold), solid(c), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
void App::box(float x, float y, float w, float h, unsigned c, float r, float opacity) {
    if (c == 0xFFFFFF && opacity >= .99f && r >= 14 && w > 150 && h > 70) {
        for (int i = 6; i >= 1; i--)
            rt_->FillRoundedRectangle(
                D2D1::RoundedRect(rect(x - i * 1.5f, y + i * 2.f, w + i * 3.f, h + i * 2.f), r + i * 2.f,
                                  r + i * 2.f),
                solid(0x2C5890, .008f));
    }
    rt_->FillRoundedRectangle(D2D1::RoundedRect(rect(x, y, w, h), r, r), solid(c, opacity));
    if (c == 0xFFFFFF && opacity >= .99f && r >= 14 && w > 150 && h > 70) {
        rt_->DrawRoundedRectangle(D2D1::RoundedRect(rect(x, y, w, h), r, r), solid(0xDFE9F6, .8f));
    }
}
void App::outline(float x, float y, float w, float h, unsigned c, float r, float opacity) {
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(rect(x, y, w, h), r, r), solid(c, opacity), 1);
}
void App::line(float a, float b, float c, float d, unsigned col, float opacity, float width) {
    rt_->DrawLine({a, b}, {c, d}, solid(col, opacity), width);
}
void App::circle(float x, float y, float radius, unsigned c, float opacity) {
    rt_->FillEllipse(D2D1::Ellipse({x, y}, radius, radius), solid(c, opacity));
}
void App::gradient(float x, float y, float w, float h, unsigned a, unsigned b, float radius) {
    D2D1_GRADIENT_STOP stops[2] = {{0, color(a)}, {1, color(b)}};
    Com<ID2D1GradientStopCollection> sc;
    rt_->CreateGradientStopCollection(stops, 2, sc.GetAddressOf());
    Com<ID2D1LinearGradientBrush> brush;
    rt_->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({x, y}, {x + w, y + h}), sc.Get(),
                                   brush.GetAddressOf());
    rt_->FillRoundedRectangle(D2D1::RoundedRect(rect(x, y, w, h), radius, radius), brush.Get());
}
void App::hit(int id, const std::wstring &label, float x, float y, float w, float h) {
    hits_.push_back({id, rect(x, y + hitOffsetY_, w, h), label});
}
void App::button(int id, const std::wstring &label, float x, float y, float w, float h, bool primary) {
    float hot = hover_[id];
    if (primary) {
        gradient(x, y, w, h, 0x3A89F2, 0x2266D5, 12);
        if (hot > .01f)
            box(x, y, w, h, 0xFFFFFF, 12, hot * .12f);
        text(label, x + 18, y + (h - 24) / 2, w - 30, 28, 15, 0xFFFFFF, true);
    } else {
        box(x, y, w, h, 0xFFFFFF, 11);
        if (hot > .01f)
            box(x, y, w, h, 0xDDEBFF, 11, hot * .7f);
        outline(x, y, w, h, 0xD5E2F2, 11, .8f);
        text(label, x + 16, y + (h - 22) / 2, w - 25, 28, 14, 0x23446F);
    }
    hit(id, label, x, y, w, h);
    if (focus_ >= 0 && focus_ < (int)hits_.size() && hits_[focus_].id == id)
        outline(x - 3, y - 3, w + 6, h + 6, 0x2874D8, 14);
}
void App::toggle(int id, const std::wstring &label, const std::wstring &sub, float x, float y, float w,
                 bool value) {
    text(label, x, y, w - 76, 23, 15, 0x23446F, true);
    text(sub, x, y + 28, w - 76, 34, 12, 0x5B7392);
    float h = hover_[id];
    switchTarget_[id] = value ? 1.f : 0.f;
    if (!switchState_.count(id))
        switchState_[id] = switchTarget_[id];
    float p = switchState_[id];
    box(x + w - 52, y + 5, 46, 25, 0xD8E5F5, 13);
    box(x + w - 52, y + 5, 46, 25, 0x2874D8, 13, p);
    circle(x + w - 39.f + 20.f * p, y + 17.5f, 9, 0xFFFFFF);
    if (h > .01f)
        outline(x + w - 55, y + 2, 52, 31, 0x2874D8, 15, h);
    hit(id, label, x, y, w, 63);
}
void App::pill(const std::wstring &s, float x, float y, float w, unsigned c) {
    box(x, y, w, 27, c, 13, .10f);
    text(s, x + 10, y + 5, w - 15, 22, 11, c, true);
}
void App::icon(int kind, float x, float y, unsigned c, float s) {
    switch (kind) {
    case 0:
        outline(x, y, s, s * .7f, c, 3);
        line(x + s / 2, y + s * .7f, x + s / 2, y + s, c);
        line(x + s * .2f, y + s, x + s * .8f, y + s, c);
        break;
    case 1:
        for (int i = 0; i < 3; i++) {
            line(x, y + 4 + i * 7, x + s, y + 4 + i * 7, c);
            circle(x + (i == 1 ? s * .65f : s * .28f), y + 4 + i * 7, 2.7f, c);
        }
        break;
    case 2:
        outline(x, y, s, s, c, 5);
        line(x + 4, y + 10, x + 8, y + 14, c, 1, 1.8f);
        line(x + 8, y + 14, x + 16, y + 6, c, 1, 1.8f);
        break;
    case 3:
        outline(x + 3, y, s - 6, s, c, 3);
        line(x + 7, y + 6, x + s - 7, y + 6, c);
        line(x + 7, y + 12, x + s - 7, y + 12, c);
        break;
    case 4:
        for (int i = 0; i < 3; i++)
            line(x, y + 4 + i * 7, x + s - i * 3, y + 4 + i * 7, c);
        break;
    default:
        circle(x + s / 2, y + s / 2, s / 2, c, .4f);
        break;
    }
}
void App::monitorArt(float x, float y, float w, float h, bool twin) {
    float drift = reduced_ ? 0 : sinf(clock_ * .6f) * 3;
    box(x - 18, y - 12, w + 36, h + 30, 0x2874D8, 26, .025f);
    gradient(x, y + drift, w, h, 0xDCEAFF, 0xF5F9FF, 14);
    outline(x, y + drift, w, h, 0xA9C4E8, 14);
    box(x + 7, y + 7 + drift, w - 14, h - 14, 0xF5F9FF, 9);
    for (int i = 0; i < 5; i++)
        line(x + 12, y + 18 + i * 20 + drift, x + w - 12, y + 18 + i * 20 + drift, 0xD8E5F5, .35f);
    std::vector<D2D1_POINT_2F> points;
    for (int i = 0; i <= 32; i++) {
        float px = x + 12 + (w - 24) * i / 32.f;
        float py =
            y + h * .64f + drift - 20 * sinf(i * .33f + clock_ * .7f) - 9 * cosf(i * .75f + clock_ * .3f);
        points.push_back({px, py});
        if (i)
            line(points[i - 1].x, points[i - 1].y, px, py, 0x4288ED, .85f, 2);
    }
    pill(L"16 : 9", x + 15, y + 17 + drift, 68);
    line(x + w / 2, y + h + drift, x + w / 2, y + h + 15 + drift, 0xA9C4E8, 1, 3);
    box(x + w * .32f, y + h + 15 + drift, w * .36f, 5, 0xA9C4E8, 2);
    if (twin) {
        float xx = x + w + 35, yy = y + h * .4f;
        outline(xx, yy, 54, 80, 0xA9C4E8, 8);
        line(xx + 11, yy + 14, xx + 43, yy + 14, 0x2874D8, .8f, 2);
        circle(xx + 27, yy + 62, 4, 0x2874D8);
        for (int i = 0; i < 3; i++) {
            float p = fmodf(clock_ * .45f + i * .33f, 1);
            circle(x + w + 4 + p * 25, y + h * .65f, 2, 0x2874D8, .6f);
        }
    }
}
void App::setPage(int p) {
    openDetails(Detail::None);
    page_ = p;
}
void App::openDetails(Detail detail) {
    dirty_ = true;
    detail_ = detail;
    pageAge_ = 0;
    detailScroll_ = detailScrollLimit_ = 0;
    if (detailScrollGrab_) {
        detailScrollGrab_.reset();
        ReleaseCapture();
    }
    focus_ = -1;
    hoverId_ = 0;
    if (detail != Detail::None) toastAge_ = 10;
}
void App::setDialog(Dialog dialog) {
    dirty_ = true;
    dialog_ = dialog;
    dialogAge_ = 0;
    focus_ = -1;
    hoverId_ = 0;
    if (dialog != Dialog::None) toastAge_ = 10;
}
void App::draw() {
    hits_.clear();
    rt_->Clear(color(0xF2F6FD));
    gradient(220, 0, 980, 800, 0xFBFDFF, 0xEEF4FD, 0);
    box(0, 0, 220, 800, 0xF8FBFF, 0);
    line(220, 0, 220, 800, 0xD5E2F2, .7f);
    gradient(25, 27, 38, 38, 0x3A89F2, 0x2266D5, 12);
    line(34, 46, 42, 38, 0xFFFFFF, 1, 2.6f);
    line(42, 38, 51, 46, 0xFFFFFF, 1, 2.6f);
    line(35, 50, 43, 56, 0xFFFFFF, 1, 2.6f);
    line(43, 56, 52, 47, 0xFFFFFF, 1, 2.6f);
    text(L"OKWW", 76, 27, 120, 28, 21, 0x18365F, true);
    text(L"DUALPC PROFILE STUDIO", 77, 55, 139, 20, 9, 0x6D84A2, true);
    text(L"工作空间", 26, 118, 164, 26, 11, 0x6D84A2, true);
    box(15, navY_, 190, 46, 0x2874D8, 12, .09f);
    box(15, navY_ + 12, 3, 22, 0x2874D8, 2);
    const wchar_t *pages[] = {L"一键配置", L"画面与输入", L"游戏设置检查", L"备份与恢复", L"操作记录"};
    for (int i = 0; i < 5; i++) {
        float y = 178.f + i * 57.f;
        float h = hover_[10 + i];
        if (h > .01f)
            box(15, y, 190, 46, 0xFFFFFF, 12, h * .025f);
        icon(i, 30, y + 13, i == page_ ? 0x2874D8 : 0x6D84A2, 19);
        text(pages[i], 65, y + 12, 138, 28, 14, i == page_ ? 0x23446F : 0x5B7392, i == page_);
        hit(10 + i, pages[i], 15, y, 190, 46);
    }
    box(19, 584, 182, 107, 0xEDF4FF, 15);
    icon(3, 34, 600, 0x2874D8, 18);
    text(L"先备份，再配置", 61, 598, 135, 25, 12, 0x23446F, true);
    text(L"原设置保存在当前用户目录\n挂完后随时一键恢复。", 34, 631, 152, 46, 11, 0x5B7392);
    button(81, reduced_ ? L"动效 · 已减弱" : L"动效 · 流畅", 23, 724, 174, 38);
    text(L"NATIVE C++   /   v1.3.2", 32, 778, 180, 17, 9, 0x6D84A2);
    std::wstring breadcrumb = L"配置中心  /  " + std::wstring(pages[page_]);
    if (detail_ == Detail::Preview) breadcrumb += L"  /  预览改动";
    if (detail_ == Detail::Audit) breadcrumb += L"  /  只读核验";
    if (detail_ == Detail::Error) breadcrumb += L"  /  配置检查";
    text(breadcrumb, 254, 23, 692, 27, 12, 0x6D84A2);
    pill(busy_     ? L"处理中"
         : active_ ? L"有待恢复的备份"
                   : L"系统设置可恢复",
         994, 23, 170, busy_ ? 0xA67220 : 0x2874D8);
    float enter = entrance(pageAge_, reduced_);
    D2D1_MATRIX_3X2_F old;
    rt_->GetTransform(&old);
    hitOffsetY_ = (1 - enter) * 14;
    rt_->SetTransform(D2D1::Matrix3x2F::Translation(0, hitOffsetY_) * old);
    Com<ID2D1Layer> layer;
    rt_->CreateLayer(layer.GetAddressOf());
    rt_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                         D2D1::IdentityMatrix(), enter),
                   layer.Get());
    if (detail_ != Detail::None) pageDetails();
    else switch (page_) {
    case 0:
        pageOverview();
        break;
    case 1:
        pageDisplay();
        break;
    case 2:
        pageGame();
        break;
    case 3:
        pageBackup();
        break;
    case 4:
        pageLogs();
        break;
    }
    rt_->PopLayer();
    rt_->SetTransform(old);
    hitOffsetY_ = 0;
    if (busy_ || dialog_ != Dialog::None) {
        hits_.clear();
        drawDialog(entrance(dialogAge_, reduced_));
    }
    drawStatus();
}
void App::drawStatus() {
    const bool feedback = toastAge_ < 4.2f && !busy_;
    if (!feedback && (busy_ || dialog_ != Dialog::None)) return;
    line(254, 748, 1164, 748, 0xD5E2F2, .65f);
    float opacity = 0;
    if (feedback) {
        opacity = entrance(toastAge_, reduced_);
        if (!reduced_) opacity = std::min(opacity, (4.2f - toastAge_) / .28f);
    }
    if (feedback) box(248, 753, 694, 41, 0xE2EEFF, 11, .90f * opacity);
    circle(263, 774, 3, busy_ ? 0xA67220 : 0x2874D8);
    const auto &message = feedback ? toast_ : status_;
    rt_->DrawTextLayout({276, 761}, textLayout(message, 650, 33, 12, feedback),
                        solid(feedback ? 0x23446F : 0x5B7392, feedback ? opacity : 1.f),
                        D2D1_DRAW_TEXT_OPTIONS_CLIP);
    if (!busy_ && dialog_ == Dialog::None)
        text(L"离线可用  ·  Windows 10 / 11", 963, 765, 220, 30, 10, 0x6D84A2);
}
void App::drawDialog(float enter) {
    box(0, 0, 1200, 800, 0x2D4B76, 0, .61f * enter);
    D2D1_MATRIX_3X2_F old;
    rt_->GetTransform(&old);
    hitOffsetY_ = (1.f - enter) * 14.f;
    rt_->SetTransform(D2D1::Matrix3x2F::Translation(0, hitOffsetY_) * old);
    Com<ID2D1Layer> layer;
    checkHr(rt_->CreateLayer(layer.GetAddressOf()));
    rt_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                         D2D1::IdentityMatrix(), enter), layer.Get());
    if (busy_) {
        box(354, 294, 492, 170, 0xFFFFFF, 22);
        text(status_, 386, 322, 416, 40, 23, 0x18365F, true);
        text(L"请保持工具运行。", 386, 377, 414, 40, 13, 0x5B7392);
        float p = reduced_ ? .5f : fmodf(clock_ * .6f, 1);
        box(386, 428, 420, 3, 0xD5E2F2, 2);
        box(386 + p * 300, 428, 120, 3, 0x2874D8, 2);
    } else {
        box(341, 202, 618, 361, 0xFFFFFF, 23);
        gradient(341, 202, 618, 361, 0xE6F1FF, 0xF9FCFF, 23);
        outline(341, 202, 618, 361, 0xA9C4E8, 23);
        if (dialog_ == Dialog::Display) {
            pill(L"显示保护", 372, 229, 110);
            text(L"画面显示正常吗？", 373, 276, 544, 47, 28, 0x18365F, true);
            auto sec =
                confirmDeadline_ > GetTickCount64() ? (confirmDeadline_ - GetTickCount64() + 999) / 1000 : 0;
            text(L"请核对目标屏幕与采集画面。", 374, 337, 537, 29, 15, 0x3B5F8B);
            text(std::to_wstring(sec) + L" 秒内未确认，将自动恢复全部原设置。", 374, 378, 537, 58, 17,
                 0x2874D8, true);
            button(91, L"恢复原设置", 375, 481, 197, 48);
            button(92, L"画面正常，保留", 593, 481, 330, 48, true);
        } else if (dialog_ == Dialog::Apply) {
            pill(L"应用前确认", 372, 229, 110);
            text(L"准备好开始配置", 373, 276, 544, 47, 28, 0x18365F, true);
            text(L"将先完整记录所选项目的原设置，再应用当前方案。", 374, 339, 537, 30, 14, 0x3B5F8B);
            text(planSummary_.empty() ? L"请先退出游戏和 OKWW。切换显示模式后需在 20 秒内确认。" : planSummary_,
                 374, 380, 533, 89, 12, 0x5B7392);
            button(90, L"返回检查", 375, 481, 197, 48);
            button(93, L"开始备份并配置", 593, 481, 330, 48, true);
        } else {
            text(L"配置仍在生效", 373, 253, 544, 47, 28, 0x18365F, true);
            text(L"可以现在恢复原设置，也可以保留配置，之后再打开工具恢复。",
                 374, 328, 522, 82, 15, 0x3B5F8B);
            button(90, L"继续使用", 375, 481, 140, 48);
            button(95, L"保留配置并退出", 529, 481, 184, 48);
            button(96, L"现在恢复", 727, 481, 196, 48, true);
        }
    }
    rt_->PopLayer();
    rt_->SetTransform(old);
    hitOffsetY_ = 0;
}
static constexpr float detailsTop = 174, detailsHeight = 484, detailsTrackLeft = 1143,
                       detailsTrackTop = detailsTop + 16, detailsTrackHeight = detailsHeight - 32;
static float detailThumbHeight(float limit) {
    return std::max(30.f, detailsTrackHeight * detailsHeight / (detailsHeight + limit));
}

void App::pageDetails() {
    const bool preview = detail_ == Detail::Preview;
    const bool audit = detail_ == Detail::Audit;
    text(preview ? L"预览改动" : audit ? L"本机画面核验" : L"配置检查",
         254, 76, 900, 44, 29, 0x18365F, true);
    if (preview) {
        const auto changed = std::count_if(preparedPlan_.begin(), preparedPlan_.end(),
                                           [](const auto &op) { return op.before != op.after; });
        auto summary = std::wstring(advanced_ ? L"高级方案" : L"自动方案") + L"  ·  " +
            std::to_wstring(changed) + L" 项待调整  ·  " +
            std::to_wstring(preparedPlan_.size() - changed) + L" 项保持";
        text(summary, 255, 127, 735, 28, 14);
    } else if (audit) {
        text(L"鸣潮、Windows 显示输出与 NVIDIA App 的当前状态", 255, 127, 735, 28, 14);
    }
    if (preview || audit) pill(L"仅读取", 1070, 126, 93);

    box(254, detailsTop, 910, detailsHeight, 0xFFFFFF, 18);
    rt_->PushAxisAlignedClip(rect(267, detailsTop + 1, 869, detailsHeight - 2), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    float y = detailsTop + 18 - detailScroll_;
    for (const auto &section : detailSections_) {
        if (y + 32 >= detailsTop && y < detailsTop + detailsHeight)
            text(section.title, 278, y, 835, 30, 17, 0x23446F, true);
        y += 36;
        for (const auto &row : section.rows) {
            const float bodyX = 303, bodyWidth = 809;
            float height = row.title.empty() ? 10.f : 35.f;
            if (!row.body.empty()) {
                DWRITE_TEXT_METRICS metrics{};
                checkHr(textLayout(row.body, bodyWidth, 8192, 13, false)->GetMetrics(&metrics));
                height += std::ceil(metrics.height) + 12;
            }
            if (y + height >= detailsTop && y < detailsTop + detailsHeight) {
                box(278, y, 850, height, 0xF4F8FE, 11);
                circle(291, y + 17, 2.5f, row.accent);
                if (!row.title.empty())
                    text(row.title, bodyX, y + 7, row.badge.empty() ? bodyWidth : 692, 26, 14, 0x23446F, true);
                if (!row.badge.empty())
                    pill(row.badge, 1031, y + 4, 86, row.accent);
                if (!row.body.empty())
                    text(row.body, bodyX, y + (row.title.empty() ? 7 : 32), bodyWidth, 8192, 13);
            }
            y += height + 7;
        }
        y += 13;
    }
    detailScrollLimit_ = std::max(0.f, y + detailScroll_ - detailsTop - detailsHeight);
    rt_->PopAxisAlignedClip();
    if (detailScrollLimit_ > 0) {
        const float thumbHeight = detailThumbHeight(detailScrollLimit_);
        box(detailsTrackLeft, detailsTrackTop, 6, detailsTrackHeight, 0xE4EDF9, 3);
        box(detailsTrackLeft, detailsTrackTop + (detailsTrackHeight - thumbHeight) * detailScroll_ / detailScrollLimit_,
            6, thumbHeight, detailScrollGrab_ ? 0x669BDA : 0x92B5E4, 3);
    }
    button(82, L"返回", 254, 684, 152, 46);
    if (preview && !preparedPlan_.empty() && !active_)
        button(83, L"应用并备份", 922, 683, 242, 48, true);
    if (audit) {
        if (!nvidiaApp_.empty()) button(84, L"打开 NVIDIA 设置", 697, 684, 215, 46);
        button(58, L"重新核验", 929, 683, 235, 48, true);
    }
}
void App::scrollDetails(float delta) {
    detailScroll_ = std::clamp(detailScroll_ + delta, 0.f, detailScrollLimit_);
    dirty_ = true;
}
bool App::detailScrollBar(float x, float y) {
    const float top = detailsTrackTop + (1.f - entrance(pageAge_, reduced_)) * 14;
    if (detail_ == Detail::None || busy_ || dialog_ != Dialog::None || detailScrollLimit_ <= 0 ||
        x < detailsTrackLeft - 6 || x > detailsTrackLeft + 12 || y < top || y > top + detailsTrackHeight)
        return false;
    const float thumb = detailThumbHeight(detailScrollLimit_);
    const float thumbTop = top + (detailsTrackHeight - thumb) * detailScroll_ / detailScrollLimit_;
    detailScrollGrab_ = y >= thumbTop && y <= thumbTop + thumb ? y - thumbTop : thumb / 2;
    SetCapture(hwnd_);
    dragDetailScroll(y);
    return true;
}
void App::dragDetailScroll(float y) {
    if (!detailScrollGrab_ || detailScrollLimit_ <= 0) return;
    const float top = detailsTrackTop + (1.f - entrance(pageAge_, reduced_)) * 14;
    const float travel = detailsTrackHeight - detailThumbHeight(detailScrollLimit_);
    scrollDetails((y - top - *detailScrollGrab_) / travel * detailScrollLimit_ - detailScroll_);
}
void App::pageOverview() {
    text(L"让每次运行，都准备就绪。", 254, 76, 876, 48, 29, 0x18365F, true);
    text(L"确认电脑用途，其余自动设置。随时可以预览改动和恢复原设置。", 255, 131, 890, 30, 14, 0x5B7392);
    gradient(254, 182, 910, 226, 0xEDF5FF, 0xDFECFF, 22);
    outline(254, 182, 910, 226, 0xD5E2F2, 22, .7f);
    pill(L"CONFIGURE  /  PROTECT  /  RESTORE", 278, 205, 285);
    text(active_ ? L"原设置已备份，可随时恢复。" : L"一键进入，随时还原。", 278, 252, 571, 44, 27, 0x18365F,
         true);
    text(L"自动选择画面参数 · 自动判断 SDR\n输入与电源统一处理，原设置自动备份。", 280, 312, 535, 60, 14,
         0x3B5F8B);
    monitorArt(865, 234, 193, 112, true);
    text(L"只需确认：这台电脑用来做什么？", 254, 435, 800, 28, 15, 0x23446F, true);
    const wchar_t *titles[] = {L"双机 · 游戏主机", L"副机 / 远程使用", L"本机单机运行"};
    const wchar_t *subs[] = {L"HDMI 输出与硬件鼠标\n全屏画面和输入校准",
                             L"推理、采集或远程桌面\n保持系统唤醒，不切实体屏",
                             L"游戏与 OKWW 同机\n统一画面，保留其他屏幕"};
    for (int i = 0; i < 3; i++) {
        float x = 254.f + i * 310.f;
        bool on = (int)options_.role == i;
        box(x, 477, 290, 145, on ? 0xE6F1FF : 0xFFFFFF, 17);
        outline(x, 477, 290, 145, on ? 0x2874D8 : 0xD5E2F2, 17);
        icon(i == 1 ? 4 : 0, x + 19, 496, on ? 0x2874D8 : 0x6D84A2, 19);
        text(titles[i], x + 50, 495, 222, 29, 16, on ? 0x18365F : 0x23446F, true);
        text(subs[i], x + 20, 542, 253, 64, 13, 0x5B7392);
        circle(x + 263, 502, 7, on ? 0x2874D8 : 0xD8E5F5);
        if (on)
            circle(x + 263, 502, 3, 0xFFFFFF);
        hit(20 + i, titles[i], x, 477, 290, 145);
    }
    text(installation_.config.empty() ? L"02   按需确认设置和游戏目录，即可开始。"
            : L"已识别 OKWW " + wide(installation_.version) + L" · " + wide(installation_.kind) + L" · 保留现有采集帧率",
         255, 643, 886, 29, 13, 0x5B7392);
    button(31, L"检查画面与配置", 254, 686, 223, 46);
    button(55, L"预览改动", 495, 686, 172, 46);
    button(57, advanced_ ? L"返回自动" : L"高级设置", 685, 686, 113, 46);
    button(active_ ? 41 : 30, active_ ? L"挂完了 · 恢复原设置" : L"一键配置并备份", 815, 682, 349, 51, true);
}
void App::pageDisplay() {
    if (!advanced_) {
        text(L"画面与输入 · 自动设置", 254, 76, 880, 44, 29, 0x18365F, true);
        text(L"根据当前设备选择可用参数，无需逐个设置开关。", 255, 127, 900, 30, 13, 0x5B7392);
        box(254, 173, 910, 185, 0xFFFFFF, 18);
        text(options_.role == Role::Secondary ? L"副机保持当前显示，不切换实体屏幕"
            : options_.display ? L"自动匹配 16:9 画面" : L"保留当前显示模式，自动处理其余项目", 278, 194, 850, 30, 19, 0x23446F, true);
        text(std::to_wstring(options_.width) + L" × " + std::to_wstring(options_.height) +
             (options_.role == Role::Secondary ? L" · 游戏电脑尺寸" : L" · " + std::to_wstring(options_.hz) + L" Hz"),
             278, 239, 850, 35, 23, 0x2874D8, true);
        text(L"保留其他屏幕；采集帧率沿用 OKWW 的现有设置。", 278, 296, 850, 30, 13);
        box(254, 380, 910, 250, 0xFFFFFF, 18);
        const wchar_t *items[] = {L"SDR 自动判断：HDR 已关闭或不支持时直接跳过",
            L"鼠标自动优化：游戏主机 / 单机使用标准速度与无加速度",
            L"自动处理辅助键弹窗，接电时保持画面和系统唤醒",
            L"未检测到游戏或显示模式时，跳过对应项目并记录原因"};
        for (int i = 0; i < 4; ++i) {
            circle(284, 417.f + i * 53.f, 3, 0x2874D8);
            text(items[i], 300, 403.f + i * 53.f, 831, 34, 14, 0x3B5F8B);
        }
        button(57, L"高级设置", 254, 685, 211, 46);
        button(55, L"预览改动", 494, 685, 237, 46);
        button(30, L"应用并备份", 922, 685, 242, 48, true);
        return;
    }
    text(L"画面与输入", 254, 76, 880, 44, 29, 0x18365F, true);
    text(L"分辨率只选择设备报告的模式；等比保留黑边，避免画面被拉伸。", 255, 127, 900, 30, 13, 0x5B7392);
    box(254, 173, 551, 244, 0xFFFFFF, 18);
    text(L"目标输出", 275, 192, 470, 27, 14, 0x23446F, true);
    button(50,
           displays_.empty() ? L"未找到显示输出"
                             : displays_[displayIndex_].device + L"   ·   " + displays_[displayIndex_].label,
           275, 230, 509, 39);
    const wchar_t *modes[] = {L"1280×720", L"1600×900", L"1920×1080", L"2560×1440", L"3840×2160"};
    const int widths[] = {1280, 1600, 1920, 2560, 3840};
    for (int i = 0; i < 5; i++) {
        float x = 275.f + i * 103.f;
        bool on = options_.width == widths[i];
        box(x, 287, 97, 37, on ? 0x2874D8 : 0xD8E5F5, 10);
        text(modes[i], x + 8, 298, 88, 24, 11, on ? 0xFFFFFF : 0x23446F, true);
        hit(60 + i, modes[i], x, 287, 97, 37);
    }
    text(L"刷新率", 276, 345, 100, 27, 12, 0x5B7392);
    for (int i = 0; i < 4; i++) {
        const int rates[] = {60, 120, 144, 240};
        int hz = rates[i];
        button(65 + i, std::to_wstring(hz) + L" Hz", 363.f + i * 107.f, 337, 100, 37, options_.hz == hz);
    }
    bool supported = false;
    if (!displays_.empty()) {
        auto &availableModes = displays_[displayIndex_].modes;
        supported = std::find(availableModes.begin(), availableModes.end(),
                              std::array<int, 3>{options_.width, options_.height, options_.hz}) !=
                    availableModes.end();
    }
    text(supported ? L"当前组合：设备已报告可用，实际缩放由驱动验证。"
                   : L"当前组合未被设备报告；请选择可用模式再应用。",
         276, 385, 510, 24, 11, supported ? 0x2874D8 : 0xA67220);
    box(825, 173, 339, 244, 0xFFFFFF, 18);
    monitorArt(879, 195, 173, 101);
    text(L"完整画面，等比输出", 851, 331, 282, 28, 15, 0x23446F, true);
    text(L"16:10 / 超宽屏显示器可保留黑边。\n最终比例仍需在采集预览中核对。", 851, 367, 287, 45, 11,
         0x5B7392);
    box(254, 435, 910, 232, 0xFFFFFF, 18);
    line(708, 455, 708, 650, 0xD5E2F2, .8f);
    toggle(70, L"切换桌面显示模式", L"副机/远程方案不会切换实体输出", 275, 453, 409, options_.display);
    toggle(71, L"仅启用所选屏幕", L"仅游戏主机生效；简化 KMBox 坐标", 275, 526, 409, options_.single);
    toggle(72, L"标准化鼠标输入", L"6/11 速度，关闭加速度和指针轨迹", 275, 599, 409, options_.mouse);
    toggle(73, L"接电时保持系统与画面唤醒", L"不修改电池模式、合盖行为或锁屏策略", 734, 453, 409,
           options_.power);
    toggle(74, L"关闭辅助键快捷弹窗", L"保留辅助功能本身，只关闭快捷触发", 734, 526, 409, options_.keys);
    toggle(75, L"所选输出使用 SDR", L"适合普通采集链路；恢复时还原 HDR", 734, 599, 409, options_.hdr);
    button(32, L"Windows 显示设置", 254, 688, 211, 44);
    button(76, L"游戏录制：" + std::wstring(options_.dvr ? L"配置为关闭" : L"保持现状"), 480, 688, 272, 44);
    button(57, L"返回自动", 770, 688, 135, 44);
    button(30, L"应用当前方案", 922, 685, 242, 48, true);
}
void App::pageGame() {
    if (!advanced_) {
        text(L"游戏与 OKWW · 自动联动", 254, 76, 890, 44, 29, 0x18365F, true);
        text(L"已识别的目录直接使用，缺少目录时才需要补选。", 255, 127, 900, 30, 13);
        box(254, 173, 910, 155, 0xFFFFFF, 18);
        text(L"鸣潮游戏", 278, 194, 660, 30, 17, 0x23446F, true);
        text(options_.role == Role::Secondary ? L"当前为副机。游戏画面设置在运行鸣潮的电脑上应用。"
             : options_.game ? L"目标为 DLSS 和帧生成关闭、游戏滤镜默认、游戏 HDR 关闭。"
                             : L"未识别游戏目录，自动跳过；也可以补选。", 278, 237, 680, 50, 14);
        button(51, L"选择目录", 1003, 211, 139, 39);
        box(254, 350, 910, 155, 0xFFFFFF, 18);
        text(installation_.config.empty() ? L"OKWW 尚未识别" : L"已识别 OKWW " + wide(installation_.version),
             278, 371, 700, 30, 17, 0x23446F, true);
        text(options_.capture ? L"沿用已有采集模式、帧率、桌面坐标及设备草稿。"
                              : options_.role == Role::Host ? L"游戏主机只配置本机游戏和输出，采集参数由副机管理。"
                              : L"未检测到 OKWW 安装，可以选择安装目录。", 278, 415, 680, 60, 14);
        button(53, L"选择目录", 1003, 389, 139, 39);
        text(L"画面核验", 277, 536, 470, 30, 17, 0x23446F, true);
        text(L"查看本机的 DLSS、游戏滤镜、游戏和 Windows HDR，以及 NVIDIA 滤镜状态。", 277, 579, 650, 55, 14);
        button(58, L"只读核验", 1003, 554, 139, 39);
        button(57, L"高级设置", 254, 685, 225, 46);
        button(55, L"预览本次改动", 494, 685, 237, 46);
        button(30, L"应用并备份", 922, 683, 242, 49, true);
        return;
    }
    text(L"游戏设置与联动", 254, 76, 870, 44, 29, 0x18365F, true);
    text(L"识别已有配置后再写入；需要进入游戏确认的项目会单独列出。", 255, 127, 900, 30, 13, 0x5B7392);
    box(254, 173, 910, 155, 0xFFFFFF, 18);
    text(L"鸣潮游戏目录", 275, 190, 700, 28, 14, 0x23446F, true);
    text(options_.gamePath.empty() ? L"尚未选择 · 可选择游戏目录、Client 或 Saved 文件夹"
                                   : options_.gamePath.wstring(),
         275, 228, 708, 47, 12, options_.gamePath.empty() ? 0xA67220 : 0x3B5F8B);
    button(51, L"选择目录", 1003, 218, 139, 39);
    button(52, L"重新检测", 1003, 269, 139, 36);
    toggle(77, L"配置游戏画面", L"全屏、16:9、DLSS、帧生成与游戏 HDR；未知设置在核验中列出", 276, 267,
           710, options_.game);
    box(254, 345, 910, 134, 0xFFFFFF, 18);
    text(L"OKWW " + wide(installation_.version) + L" · 安装版 / 源码版", 275, 357, 700, 25, 14, 0x23446F, true);
    text(installation_.config.empty() ? L"自动识别桌面快捷方式，也可选择安装目录或 native-full-data。"
                                   : installation_.config.wstring(),
         275, 388, 700, 43, 11, 0x5B7392);
    button(53, L"选择目录", 1003, 357, 139, 35);
    button(56, L"重新识别", 1003, 401, 139, 35);
    toggle(78, L"同步 OKWW 尺寸与设备草稿", L"保留已有帧率、视频来源、推理尺寸、裁剪与盒子校准", 276, 431, 710,
           options_.capture);
    text(L"进游戏后核对", 255, 497, 450, 29, 15, 0x23446F, true);
    button(58, L"只读核验", 1019, 488, 145, 36);
    const wchar_t *checks[] = {L"游戏与 OKWW 语言一致（建议简体中文）",
                               L"默认亮度、游戏滤镜默认、NVIDIA 滤镜关闭", L"按键与 OKWW 配置一致；关闭自动奔跑",
                               L"队伍都装备主声骸；关闭帧率等叠加层"};
    for (int i = 0; i < 4; i++) {
        float x = 255.f + (i % 2) * 461.f, y = 538.f + (i / 2) * 58.f;
        box(x, y, 448, 47, 0xEDF4FF, 11);
        outline(x + 13, y + 14, 18, 18, checklist_[i] ? 0x2874D8 : 0xA9C4E8, 4);
        if (checklist_[i]) {
            line(x + 17, y + 23, x + 22, y + 28, 0x2874D8, 1, 2);
            line(x + 22, y + 28, x + 29, y + 18, 0x2874D8, 1, 2);
        }
        text(checks[i], x + 43, y + 15, 394, 29, 11, 0x5B7392);
        hit(100 + i, checks[i], x, y, 448, 47);
    }
    button(79, L"游戏帧率：" + std::to_wstring(options_.fps) + L" FPS", 254, 685, 225, 46);
    button(57, L"返回自动", 749, 685, 155, 46);
    button(55, L"预览本次改动", 494, 685, 237, 46);
    button(30, L"应用并备份", 922, 683, 242, 49, true);
}
void App::pageBackup() {
    text(L"你的设置，有退路。", 254, 76, 880, 44, 29, 0x18365F, true);
    text(L"恢复当前电脑、本 Windows 用户的原设置；已应用期间不会覆盖第一份备份。", 255, 127, 900, 30, 13,
         0x5B7392);
    gradient(254, 176, 910, 199, 0xEDF5FF, 0xDFECFF, 20);
    icon(3, 283, 203, 0x2874D8, 27);
    text(active_ ? L"已有可恢复的原设置" : L"当前没有待恢复的配置", 330, 200, 721, 39, 24, 0x18365F, true);
    text(active_ ? L"挂完后点击恢复。若其他程序改动了同一项目，会保留备份并提示冲突。"
                 : L"第一次应用时会自动创建备份。历史记录和数据库副本会一直保留。",
         284, 253, 839, 56, 14, 0x3B5F8B);
    button(41, L"恢复原设置", 284, 316, 234, 43, true);
    button(42, L"打开备份目录", 538, 316, 223, 43);
    box(254, 393, 910, 191, 0xFFFFFF, 18);
    text(L"备份与恢复方式", 277, 413, 800, 29, 16, 0x23446F, true);
    const wchar_t *a[] = {L"修改前写入完整恢复记录", L"游戏配置按设置项还原", L"失败中断保留恢复入口"};
    const wchar_t *b[] = {L"校验备份后才更改系统。", L"保留其他条目；整库另作备份。",
                          L"显示超时保护进程自动撤销。"};
    for (int i = 0; i < 3; i++) {
        float x = 279.f + i * 295.f;
        circle(x + 13, 466, 12, 0x2874D8, .1f);
        text(std::to_wstring(i + 1), x + 9, 457, 20, 25, 13, 0x2874D8, true);
        text(a[i], x, 492, 273, 29, 14, 0x23446F, true);
        text(b[i], x, 532, 273, 35, 12, 0x5B7392);
    }
    text(L"备份位置", 255, 605, 880, 25, 12, 0x6D84A2);
    text(root_.wstring(), 255, 638, 890, 42, 12, 0x3B5F8B);
    button(43, L"导出只读环境报告", 254, 686, 258, 46);
    button(44, L"查看操作记录", 922, 686, 242, 46);
}
void App::pageLogs() {
    text(L"每一步，都有记录。", 254, 76, 880, 44, 29, 0x18365F, true);
    text(L"应用、恢复与错误会实时显示；打开工具本身不会修改系统设置。", 255, 127, 900, 30, 13, 0x5B7392);
    box(254, 175, 910, 492, 0xFFFFFF, 18);
    text(L"SESSION LOG", 277, 194, 830, 27, 11, 0x2874D8, true);
    line(276, 228, 1140, 228, 0xD5E2F2);
    std::lock_guard<std::mutex> guard(logMutex_);
    size_t start = logs_.size() > 10 ? logs_.size() - 10 : 0;
    for (size_t i = start; i < logs_.size(); i++) {
        float y = 248.f + (float)(i - start) * 40.f;
        circle(284, y + 9, 2, 0x2874D8);
        text(logs_[i], 299, y, 831, 37, 12, 0x5B7392);
    }
    button(42, L"打开记录目录", 254, 687, 236, 46);
    button(43, L"导出环境报告", 928, 687, 236, 46);
}
void App::paint() {
    if (!screen_) {
        RECT r;
        GetClientRect(hwnd_, &r);
        checkHr(factory_->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(),
            D2D1::HwndRenderTargetProperties(hwnd_, D2D1::SizeU(r.right, r.bottom),
                                             D2D1_PRESENT_OPTIONS_IMMEDIATELY),
            screen_.GetAddressOf()));
        screen_->SetDpi(96, 96);
    }
    auto size = screen_->GetSize();
    scale_ = std::min(size.width / 1200, size.height / 800);
    offsetX_ = (size.width - 1200 * scale_) / 2;
    offsetY_ = (size.height - 800 * scale_) / 2;
    rt_ = screen_.Get();
    rt_->BeginDraw();
    rt_->SetTransform(D2D1::Matrix3x2F::Scale(scale_, scale_) *
                      D2D1::Matrix3x2F::Translation(offsetX_, offsetY_));
    draw();
    HRESULT hr = rt_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        brushes_.clear();
        brushTarget_ = nullptr;
        screen_.Reset();
    }
    rt_ = nullptr;
}
void App::toast(const std::wstring &message) {
    dirty_ = true;
    toast_ = message;
    toastAge_ = 0;
}
void App::log(const std::string &s) {
    std::lock_guard<std::mutex> lock(logMutex_);
    auto time = timestamp();
    auto stamp = time.substr(11, 8);
    std::replace(stamp.begin(), stamp.end(), '-', ':');
    logs_.push_back(wide(stamp + "   " + s));
    if (logs_.size() > 300)
        logs_.erase(logs_.begin());
    if (!smoke_)
        try {
            fs::create_directories(root_);
            std::string all;
            for (auto &l : logs_)
                all += utf8(l) + "\r\n";
            atomicWrite(root_ / L"last-session.log", all);
        } catch (...) {
        }
}
void App::refreshSession() {
    try {
        active_ = session_->active();
        if (active_)
            status_ = L"检测到配置备份 · 可随时恢复";
    } catch (const std::exception &e) {
        active_ = true;
        pendingError_ = e.what();
        status_ = L"备份读取失败 · 请保留原文件";
    }
}
void App::selectRole(Role role) {
    options_.role = role;
    bool secondary = role == Role::Secondary;
    options_.display = !secondary;
    options_.mouse = !secondary;
    options_.hdr = !secondary;
    options_.game = !secondary;
    options_.single = role == Role::Host;
}
void App::refreshAutomatic(bool report) {
    if (advanced_) return;
    std::vector<std::string> notes;
    bool game = !findGameSaved(options_.gamePath).empty();
    options_ = recommendedOptions(options_, displays_, GetSystemMetrics(SM_REMOTESESSION) != 0,
                                  game, !installation_.config.empty(), notes);
    for (size_t i = 0; i < displays_.size(); ++i)
        if (displays_[i].device == options_.device) displayIndex_ = i;
    if (report) for (auto &note : notes) log(note);
}
void App::detectInstallation() {
    manualOkwwPath_ = manualRole_ = false;
    useInstallation(detectOkww());
}
void App::useInstallation(const OkwwInstallation &found) {
    installation_ = found;
    options_.okwwPath = found.root;
    if (found.config.empty()) return;
    auto c = Json::parse(readFile(found.config));
    if (!manualRole_) selectRole(found.suggestedRole);
    options_.capture = true;
    int width = c["kmbox"].value("desktop_width", 1920);
    int height = c["kmbox"].value("desktop_height", 1080);
    if (width >= 1280 && width <= 7680 && width * 9 == height * 16) {
        options_.width = width;
        options_.height = height;
    }
    log("已识别 OKWW " + found.version + "：" + utf8(found.config.wstring()));
}
void App::chooseFolder(bool game) {
    Com<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(dialog.GetAddressOf()))))
        return;
    DWORD flags = 0;
    dialog->GetOptions(&flags);
    dialog->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetTitle(game ? L"选择鸣潮游戏目录（或 Client / Saved）"
                          : L"选择 OKWW 安装目录、native-full-data 或源码配置目录");
    if (SUCCEEDED(dialog->Show(hwnd_))) {
        Com<IShellItem> item;
        dialog->GetResult(item.GetAddressOf());
        PWSTR path = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
            if (game) {
                auto saved = findGameSaved(path);
                if (saved.empty())
                    toast(L"目录里没有找到游戏数据库，请先运行游戏一次。 ");
                else {
                    options_.gamePath = saved;
                    toast(L"已识别游戏配置目录");
                }
            } else {
                try {
                    useInstallation(inspectOkww(fs::path(path)));
                    manualOkwwPath_ = true;
                    toast(L"已识别 " + wide(installation_.kind) + L" " + wide(installation_.version));
                } catch (const std::exception &e) { toast(wide(e.what())); }
            }
            CoTaskMemFree(path);
            refreshAutomatic();
        }
    }
}
static HANDLE spawnProtection(const fs::path &root) {
    wchar_t exe[32768];
    GetModuleFileNameW(nullptr, exe, 32768);
    std::wstring eventName = L"Local\\OKWWProfileStudioReady-" + std::to_wstring(GetCurrentProcessId()) +
                             L"-" + std::to_wstring(GetTickCount64());
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, eventName.c_str());
    require(ready != nullptr, "无法创建显示保护握手事件");
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --watchdog " +
                       std::to_wstring(GetCurrentProcessId()) + L" \"" + root.wstring() + L"\" \"" +
                       eventName + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    BOOL launched = CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                                   nullptr, &si, &pi);
    if (!launched) {
        CloseHandle(ready);
        throw std::runtime_error("无法启动显示保护进程，未修改设置");
    }
    CloseHandle(pi.hThread);
    HANDLE handles[] = {ready, pi.hProcess};
    DWORD state = WaitForMultipleObjects(2, handles, FALSE, 3000);
    if (state != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 4);
    CloseHandle(ready);
    if (state != WAIT_OBJECT_0)
        CloseHandle(pi.hProcess);
    require(state == WAIT_OBJECT_0, "显示保护进程未就绪，未修改设置");
    return pi.hProcess;
}
void App::launchWatchdog() {
    if (smoke_ || !options_.display || options_.role == Role::Secondary)
        return;
    HANDLE process = spawnProtection(root_);
    CloseHandle(process);
}
bool App::preparePlan() {
    if (smoke_) {
        Operation sample;
        sample.label = "游戏 HDR";
        sample.before = true;
        sample.after = false;
        Operation kept;
        kept.label = "关闭 DLSS 超分辨率";
        kept.before = kept.after = false;
        preparedPlan_ = {sample, kept};
        planNotes_ = {"当前 Windows HDR 已关闭，保持 SDR。",
                      "鸣潮全局滤镜请在「设置 → 图像 → 全局滤镜设置」核对。"};
        planSummary_ = L"测试预览 · 不写入真实设置";
        return true;
    }
    try {
        if (!advanced_) {
            displays_ = enumerateDisplays();
            refreshAutomatic(true);
        }
        planNotes_.clear();
        preparedPlan_ = buildPlan(options_, system_, planNotes_);
        for (const auto &note : planNotes_) log(note);
        if (!preparedPlan_.empty()) log(describePlan(preparedPlan_));
        planSummary_ = L"共 " + std::to_wstring(preparedPlan_.size()) + L" 项 · " +
            std::to_wstring(options_.width) + L"×" + std::to_wstring(options_.height) + L"\n";
        if (options_.capture) planSummary_ += L"OKWW " + wide(installation_.version) +
            L" · 保留采集帧率和个人参数\n生效配置与已有设备草稿一并备份。\n";
        planSummary_ += L"详细路径与变更可点“返回检查”后查看预览。";
        return true;
    } catch (const std::exception &e) {
        preparedPlan_.clear();
        log(e.what());
        detailSections_ = {{L"请检查以下项目", {{L"", wide(e.what()), L"", 0xA67220}}}};
        openDetails(Detail::Error);
        return false;
    }
}
void App::showPreview() {
    if (!preparePlan()) return;
    DetailSection changes{L"设置改动"};
    for (const auto &op : preparedPlan_) {
        std::wstring body;
        if (op.kind == "file") {
            if (advanced_ && op.target.value("okww", false)) {
                auto description = describePlan({op});
                body = wide(description.substr(description.find('\n') + 1));
                while (!body.empty() && body.back() == L'\n') body.pop_back();
            } else body = wide(op.target.at("path").get<std::string>());
        }
        const bool unchanged = op.before == op.after;
        changes.rows.push_back({wide(op.label), body, unchanged ? L"保持" : L"待调整",
                                unchanged ? 0x567591u : 0x2874D8u});
    }
    if (changes.rows.empty()) changes.rows.push_back({L"当前方案无需更改设置"});
    DetailSection notes{L"核对说明"};
    for (const auto &note : planNotes_) notes.rows.push_back({L"", wide(note)});
    detailSections_ = {std::move(changes)};
    if (!notes.rows.empty()) detailSections_.push_back(std::move(notes));
    openDetails(Detail::Preview);
}
void App::showAudit() {
    auto report = smoke_
        ? Json{{"game", {"DLSS 超分辨率 · 已关闭", "DLSS 帧生成 · 已关闭",
                         "游戏 HDR · 已关闭", "游戏全局滤镜 · 请在游戏中选择「默认」。",
                         "自动奔跑 · AutoRun=0，AutoSprint=0。请在「设置 → 控制」核对「自动疾跑」与「疾跑维持」。"}},
               {"windows", {"显示输出 1 · HDR 已关闭，当前为 SDR。"}},
               {"nvidia", "请在 NVIDIA App 设置页核验「游戏滤镜及照片模式」。"},
               {"nvidiaApp", "C:\\Fixture\\NVIDIA App.exe"}, {"nvidiaFilterEnabled", nullptr}}
        : graphicsAudit(options_.gamePath);
    nvidiaApp_ = wide(report.value("nvidiaApp", std::string()));
    auto rowsFrom = [&](const char *key, const std::wstring &title) {
        DetailSection section{title};
        for (const auto &note : report.at(key)) {
            auto entry = wide(note.get<std::string>());
            auto split = entry.find(L'·');
            auto valueStart = split == std::wstring::npos ? split : entry.find_first_not_of(L' ', split + 1);
            if (split == 0 || valueStart == std::wstring::npos) section.rows.push_back({L"", entry});
            else {
                auto label = entry.substr(0, entry.find_last_not_of(L' ', split - 1) + 1);
                auto value = entry.substr(valueStart);
                if (value == L"已关闭" || value == L"已开启")
                    section.rows.push_back({label, L"", value, value == L"已关闭" ? 0x3A714Fu : 0xA67220u});
                else section.rows.push_back({label, value});
            }
        }
        return section;
    };
    DetailSection nvidia{L"NVIDIA App"};
    const auto &filterEnabled = report.at("nvidiaFilterEnabled");
    if (filterEnabled == false)
        nvidia.rows.push_back({L"游戏滤镜及照片模式", L"", L"已关闭", 0x3A714F});
    else nvidia.rows.push_back({L"", wide(report.at("nvidia").get<std::string>())});
    detailSections_ = {rowsFrom("game", L"鸣潮游戏"), rowsFrom("windows", L"Windows HDR"), std::move(nvidia)};
    openDetails(Detail::Audit);
}
void App::startApply() {
    if (smoke_) {
        toast(L"界面测试模式不修改系统设置");
        return;
    }
    if (busy_)
        return;
    try {
        require(!active_, "请先恢复已有配置，原备份不能覆盖");
    } catch (const std::exception &e) {
        toast(wide(e.what()));
        return;
    }
    busy_ = true;
    setDialog(Dialog::None);
    if (detail_ != Detail::None) openDetails(Detail::None);
    status_ = L"正在备份并应用配置…";
    Options options = options_;
    job_ = std::async(std::launch::async, [this, options]() {
        JobResult r;
        try {
            auto plan = preparedPlan_;
            require(!plan.empty(), "请重新预览配置");
            r.display = std::any_of(plan.begin(), plan.end(), [](auto &o) { return o.kind == "display"; });
            session_->apply(
                plan,
                options.role == Role::Host        ? "双机游戏主机"
                : options.role == Role::Secondary ? "副机/远程"
                                                  : "单机",
                [this](auto &s) { log(s); }, [this]() { launchWatchdog(); });
            r.ok = true;
            r.applied = true;
            r.message = options.game && options.role != Role::Secondary
                ? "已应用并备份可写设置。游戏与 NVIDIA 滤镜状态请在“只读核验”查看。"
                : "配置完成，原设置已备份。";
        } catch (const std::exception &e) {
            r.message = e.what();
            log(r.message);
        }
        return r;
    });
}
void App::startRestore() {
    if (smoke_) {
        toast(L"界面测试模式不修改系统设置");
        return;
    }
    if (busy_)
        return;
    if (!active_) {
        toast(L"当前没有待恢复的配置");
        return;
    }
    busy_ = true;
    setDialog(Dialog::None);
    confirmDeadline_ = 0;
    status_ = L"正在恢复原设置…";
    job_ = std::async(std::launch::async, [this]() {
        JobResult r;
        try {
            auto summary = session_->summary();
            bool recover = summary.at("status") != "active" || !summary.value("displayConfirmed", false);
            r.ok = session_->restore([this](auto &s) { log(s); }, recover);
            r.message = r.ok ? "原设置已恢复。" : "部分项目未恢复，请查看操作记录。";
        } catch (const std::exception &e) {
            r.message = e.what();
            log(r.message);
        }
        return r;
    });
}
void App::tick() {
    auto now = GetTickCount64();
    float dt = lastTick_ ? std::min(.1f, (now - lastTick_) / 1000.f) : .016f;
    lastTick_ = now;
    clock_ += dt;
    pageAge_ += dt;
    dialogAge_ += dt;
    toastAge_ += dt;
    float k = reduced_ ? 1 : 1 - expf(-dt * 15);
    navY_ += (178 + page_ * 57 - navY_) * k;
    for (auto &h : hits_)
        hover_[h.id] += (hoverId_ == h.id ? 1 - hover_[h.id] : -hover_[h.id]) * k;
    if (busy_ && job_.valid() && job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto r = job_.get();
        busy_ = false;
        refreshSession();
        status_ = wide(r.message);
        toast(wide(r.message));
        if (r.ok && r.applied && r.display) {
            setDialog(Dialog::Display);
            confirmDeadline_ = now + 20000;
        } else if (r.ok && r.applied) {
            session_->confirmDisplay();
        } else if (!r.ok)
            setPage(4);
    }
    if (dialog_ == Dialog::Display && now >= confirmDeadline_)
        startRestore();
    bool hoverMoving = false;
    for (auto &s : switchState_) {
        s.second += (switchTarget_[s.first] - s.second) * k;
        if (fabsf(switchTarget_[s.first] - s.second) > .01f)
            hoverMoving = true;
    }
    for (auto &h : hits_)
        if (fabsf(hover_[h.id] - (hoverId_ == h.id ? 1.f : 0.f)) > .01f)
            hoverMoving = true;
    bool animated = !reduced_ && detail_ == Detail::None && (page_ == 0 || page_ == 1);
    if (hwnd_ && !IsIconic(hwnd_) &&
        (dirty_ || animated || busy_ || dialog_ == Dialog::Display || dialogAge_ < .4f ||
         hoverMoving || pageAge_ < .4f || toastAge_ < 4.3f)) {
        InvalidateRect(hwnd_, nullptr, FALSE);
        dirty_ = false;
    }
}
void App::command(int id) {
    dirty_ = true;
    if (busy_)
        return;
    if (dialog_ != Dialog::None) {
        if (dialog_ == Dialog::Display) {
            if (id == 91)
                startRestore();
            if (id == 92) {
                try {
                    session_->confirmDisplay();
                    setDialog(Dialog::None);
                    confirmDeadline_ = 0;
                    toast(L"显示方案已保留 · 挂完后一键恢复");
                } catch (const std::exception &e) {
                    toast(wide(e.what()));
                }
            }
        } else {
            if (id == 90)
                setDialog(Dialog::None);
            if (dialog_ == Dialog::Apply && id == 93)
                startApply();
            if (dialog_ == Dialog::Close && id == 95) DestroyWindow(hwnd_);
            if (dialog_ == Dialog::Close && id == 96) startRestore();
        }
        return;
    }
    if (id >= 10 && id <= 14) {
        setPage(id - 10);
        return;
    }
    if (id >= 20 && id <= 22) {
        manualRole_ = true;
        selectRole((Role)(id - 20));
        refreshAutomatic();
        toast(L"已切换用途，其余参数已自动匹配");
        return;
    }
    if (id >= 60 && id <= 64) {
        int widths[] = {1280, 1600, 1920, 2560, 3840};
        options_.width = widths[id - 60];
        options_.height = options_.width * 9 / 16;
        return;
    }
    if (id >= 65 && id <= 68) {
        const int rates[] = {60, 120, 144, 240};
        options_.hz = rates[id - 65];
        return;
    }
    if (id >= 100 && id <= 103) {
        checklist_[id - 100] = !checklist_[id - 100];
        return;
    }
    switch (id) {
    case 30:
        if (active_) {
            setPage(3);
            toast(L"先恢复原设置，再应用新配置");
        } else if (preparePlan()) {
            if (preparedPlan_.empty()) toast(L"当前方案无需更改设置");
            else setDialog(Dialog::Apply);
        }
        break;
    case 31:
        setPage(1);
        break;
    case 32:
        ShellExecuteW(hwnd_, L"open", L"ms-settings:display", nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case 41:
        startRestore();
        break;
    case 42:
        fs::create_directories(root_);
        ShellExecuteW(hwnd_, L"open", root_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case 43:
        try {
            auto p = root_ / L"environment-report.json";
            atomicWrite(p, diagnostic().dump(2));
            toast(L"报告已保存到备份目录");
            log("已导出只读环境报告");
        } catch (const std::exception &e) {
            toast(wide(e.what()));
        }
        break;
    case 44:
        setPage(4);
        break;
    case 50:
        if (!displays_.empty()) {
            displayIndex_ = (displayIndex_ + 1) % displays_.size();
            options_.device = displays_[displayIndex_].device;
            toast(L"已选择 " + options_.device);
        }
        break;
    case 51:
        chooseFolder(true);
        break;
    case 52:
        options_.gamePath = detectGame();
        toast(options_.gamePath.empty() ? L"没有检测到游戏，请手动选择目录" : L"已找到游戏配置");
        break;
    case 53:
        chooseFolder(false);
        break;
    case 54:
        ShellExecuteW(hwnd_, L"open", L"https://ok-script.com/ok-ww/", nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case 55:
        showPreview();
        break;
    case 56:
        detectInstallation();
        refreshAutomatic();
        toast(installation_.config.empty() ? L"未找到安装版，请选择目录" : L"已重新识别 OKWW 安装与配置");
        break;
    case 57:
        advanced_ = !advanced_;
        options_.preserveCaptureGeometry = !advanced_;
        refreshAutomatic();
        if (advanced_ && page_ == 0) setPage(1);
        toast(advanced_ ? L"已展开高级设置，可手动调整" : L"已恢复自动设置");
        break;
    case 58:
        showAudit();
        break;
    case 82:
        openDetails(Detail::None);
        break;
    case 83:
        if (detail_ == Detail::Preview && !active_ && !preparedPlan_.empty())
            setDialog(Dialog::Apply);
        break;
    case 84:
        if (!smoke_ && detail_ == Detail::Audit && !nvidiaApp_.empty() &&
            (INT_PTR)ShellExecuteW(hwnd_, L"open", nvidiaApp_.c_str(), nullptr, nullptr, SW_SHOWNORMAL) <= 32)
            toast(L"未能打开 NVIDIA 设置，可从开始菜单打开");
        break;
    case 70:
        options_.display = !options_.display;
        break;
    case 71:
        options_.single = !options_.single;
        break;
    case 72:
        options_.mouse = !options_.mouse;
        break;
    case 73:
        options_.power = !options_.power;
        break;
    case 74:
        options_.keys = !options_.keys;
        break;
    case 75:
        options_.hdr = !options_.hdr;
        break;
    case 76:
        options_.dvr = !options_.dvr;
        break;
    case 77:
        options_.game = !options_.game;
        break;
    case 78:
        options_.capture = !options_.capture;
        break;
    case 79:
        options_.fps = options_.fps == 60 ? 120 : 60;
        break;
    case 81:
        reduced_ = !reduced_;
        break;
    }
}
LRESULT CALLBACK App::windowProc(HWND hwnd, UINT m, WPARAM w, LPARAM l) {
    App *a = (App *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (m == WM_NCCREATE) {
        a = (App *)((CREATESTRUCTW *)l)->lpCreateParams;
        a->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)a);
    }
    if (!a)
        return DefWindowProcW(hwnd, m, w, l);
    try {
        switch (m) {
        case WM_CREATE:
            SetTimer(hwnd, 1, 16, nullptr);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT p;
            BeginPaint(hwnd, &p);
            a->paint();
            EndPaint(hwnd, &p);
            return 0;
        }
        case WM_TIMER:
            a->tick();
            return 0;
        case WM_APP + 7:
            if (a->smoke_) {
                Json report = {{"success", false}, {"realSystemSettingsModified", false}};
                try {
                    a->reduced_ = false;
                    auto click = [&](int id) {
                        InvalidateRect(hwnd, nullptr, FALSE);
                        UpdateWindow(hwnd);
                        a->paint();
                        auto it = std::find_if(a->hits_.begin(), a->hits_.end(),
                                               [&](const auto &h) { return h.id == id; });
                        require(it != a->hits_.end(), "native hit target missing: " + std::to_string(id));
                        int x = (int)((it->rect.left + it->rect.right) * .5f * a->scale_ + a->offsetX_),
                            y = (int)((it->rect.top + it->rect.bottom) * .5f * a->scale_ + a->offsetY_);
                        SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
                    };
                    a->paint();
                    click(11);
                    require(a->page_ == 1, "native sidebar click failed");
                    require(std::none_of(a->hits_.begin(), a->hits_.end(), [](const auto &h) {return h.id == 75;}),
                            "simple mode exposed SDR toggle");
                    click(57);
                    require(a->advanced_, "advanced settings did not expand");
                    click(60);
                    require(a->options_.width == 1280, "native resolution click failed");
                    click(68);
                    require(a->options_.hz == 240, "native refresh rate click failed");
                    click(12);
                    require(a->page_ == 2, "native game page click failed");
                    click(100);
                    require(a->checklist_[0], "native checklist click failed");
                    click(57);
                    require(!a->advanced_, "return to automatic failed");
                    click(10);
                    click(22);
                    a->toastAge_ = .35f;
                    click(55);
                    require(a->detail_ == Detail::Preview, "preview action was blocked by status feedback");
                    click(83);
                    require(a->dialog_ == Dialog::Apply, "preview apply action did not ask for confirmation");
                    SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
                    require(a->detail_ == Detail::Preview && a->dialog_ == Dialog::None,
                            "canceling apply left the preview");
                    click(82);
                    require(a->detail_ == Detail::None && a->page_ == 0, "preview did not return to its parent");
                    click(12);
                    click(58);
                    require(a->detail_ == Detail::Audit, "native audit action failed");
                    a->paint();
                    require(a->detailScrollLimit_ > 0, "audit fixture did not exercise scroll");
                    SendMessageW(hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
                    require(a->detailScroll_ > 0, "mouse wheel did not scroll the audit");
                    SendMessageW(hwnd, WM_KEYDOWN, VK_END, 0);
                    require(a->detailScroll_ == a->detailScrollLimit_, "End did not reach the bottom");
                    SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
                    require(a->detail_ == Detail::None && a->page_ == 2, "Escape did not return to the game page");
                    click(10);
                    click(21);
                    a->toastAge_ = .35f;
                    click(30);
                    require(a->dialog_ == Dialog::Apply, "apply action was blocked by status feedback");
                    SendMessageW(hwnd, WM_KEYDOWN, VK_ESCAPE, 0);
                    require(a->dialog_ == Dialog::None, "native Escape cancel failed");
                    click(13);
                    SendMessageW(hwnd, WM_KEYDOWN, VK_TAB, 0);
                    require(a->focus_ >= 0, "native keyboard focus failed");
                    auto begin = std::chrono::steady_clock::now();
                    for (int i = 0; i < 30; i++) {
                        a->tick();
                        a->paint();
                    }
                    report["hiddenHwnd30FramesMs"] =
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin)
                            .count();
                    report["success"] = true;
                    report["messageLoopAndD2DRenderTarget"] = true;
                    report["mouseAndKeyboardChecks"] = 20;
                    report["timingScope"] =
                        "Hidden native HWND paint loop; not visible frame pacing or hardware latency";
                } catch (const std::exception &e) {
                    report["error"] = e.what();
                }
                atomicWrite(a->root_.parent_path() / L"native-window-smoke.json", report.dump(2));
                DestroyWindow(hwnd);
                if (!report["success"].get<bool>())
                    PostQuitMessage(1);
            }
            return 0;
        case WM_SIZE:
            if (a->screen_)
                a->screen_->Resize(D2D1::SizeU(LOWORD(l), HIWORD(l)));
            return 0;
        case WM_DPICHANGED: {
            auto r = (RECT *)l;
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_GETMINMAXINFO:
            ((MINMAXINFO *)l)->ptMinTrackSize = {900, 640};
            return 0;
        case WM_MOUSEMOVE: {
            float x = ((short)LOWORD(l) - a->offsetX_) / a->scale_,
                  y = ((short)HIWORD(l) - a->offsetY_) / a->scale_;
            if (a->detailScrollGrab_) {
                a->dragDetailScroll(y);
                return 0;
            }
            int oldHover = a->hoverId_;
            a->hoverId_ = 0;
            for (auto &h : a->hits_)
                if (x >= h.rect.left && x <= h.rect.right && y >= h.rect.top && y <= h.rect.bottom)
                    a->hoverId_ = h.id;
            if (oldHover != a->hoverId_)
                a->dirty_ = true;
            SetCursor(LoadCursorW(nullptr, a->hoverId_ ? IDC_HAND : IDC_ARROW));
            if (!a->tracking_) {
                TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&t);
                a->tracking_ = true;
            }
            return 0;
        }
        case WM_MOUSELEAVE:
            a->dirty_ = true;
            a->hoverId_ = 0;
            a->tracking_ = false;
            return 0;
        case WM_MOUSEWHEEL:
            if (a->detail_ != Detail::None && !a->busy_ && a->dialog_ == Dialog::None)
                a->scrollDetails(-GET_WHEEL_DELTA_WPARAM(w) * 72.f / WHEEL_DELTA);
            return 0;
        case WM_LBUTTONDOWN:
            a->detailScrollBar(((short)LOWORD(l) - a->offsetX_) / a->scale_,
                               ((short)HIWORD(l) - a->offsetY_) / a->scale_);
            return 0;
        case WM_CAPTURECHANGED:
            a->detailScrollGrab_.reset();
            a->dirty_ = true;
            return 0;
        case WM_LBUTTONUP: {
            if (a->detailScrollGrab_) {
                a->detailScrollGrab_.reset();
                ReleaseCapture();
                a->dirty_ = true;
                return 0;
            }
            float x = ((short)LOWORD(l) - a->offsetX_) / a->scale_,
                  y = ((short)HIWORD(l) - a->offsetY_) / a->scale_;
            int id = 0;
            for (auto &h : a->hits_)
                if (x >= h.rect.left && x <= h.rect.right && y >= h.rect.top && y <= h.rect.bottom)
                    id = h.id;
            if (id)
                a->command(id);
            return 0;
        }
        case WM_KEYDOWN:
            if (a->busy_) return 0;
            if (w == VK_TAB && !a->hits_.empty()) {
                const int count = (int)a->hits_.size();
                const bool backwards = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                a->focus_ = a->focus_ < 0 ? (backwards ? count - 1 : 0)
                                          : (a->focus_ + (backwards ? count - 1 : 1)) % count;
                a->dirty_ = true;
                return 0;
            }
            if ((w == VK_RETURN || w == VK_SPACE) && a->focus_ >= 0 && a->focus_ < (int)a->hits_.size()) {
                a->command(a->hits_[a->focus_].id);
                return 0;
            }
            if (w == VK_ESCAPE && a->dialog_ != Dialog::None) {
                if (a->dialog_ == Dialog::Display)
                    a->startRestore();
                else
                    a->setDialog(Dialog::None);
                return 0;
            }
            if (a->detail_ != Detail::None && a->dialog_ == Dialog::None) {
                switch (w) {
                case VK_ESCAPE: a->openDetails(Detail::None); return 0;
                case VK_DOWN: a->scrollDetails(48); return 0;
                case VK_UP: a->scrollDetails(-48); return 0;
                case VK_NEXT: a->scrollDetails(detailsHeight - 40); return 0;
                case VK_PRIOR: a->scrollDetails(40 - detailsHeight); return 0;
                case VK_HOME: a->scrollDetails(-a->detailScrollLimit_); return 0;
                case VK_END: a->scrollDetails(a->detailScrollLimit_); return 0;
                }
            }
            break;
        case WM_CLOSE:
            if (a->busy_) {
                a->toast(L"操作进行中，请等待完成");
                return 0;
            }
            if (a->dialog_ == Dialog::Display) {
                a->startRestore();
                return 0;
            }
            if (a->active_) {
                a->setDialog(Dialog::Close);
                return 0;
            }
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, 1);
            PostQuitMessage(0);
            return 0;
        }
    } catch (const std::exception &e) {
        a->status_ = wide(e.what());
        a->toast(a->status_);
    }
    return DefWindowProcW(hwnd, m, w, l);
}
int App::run(HINSTANCE instance, int show) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = windowProc;
    wc.lpszClassName = L"OKWWProfileStudioWindow";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wc.hIconSm = wc.hIcon;
    RegisterClassExW(&wc);
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int width = std::min(1232, (int)(work.right - work.left) - 48),
        height = std::min(860, (int)(work.bottom - work.top) - 40);
    HWND hwnd =
        CreateWindowExW(0, wc.lpszClassName, L"okww双机版一键配置工具 · OKWW DualPC Profile Studio", WS_OVERLAPPEDWINDOW,
                        (work.left + work.right - width) / 2, (work.top + work.bottom - height) / 2, width,
                        height, nullptr, nullptr, instance, this);
    require(hwnd != nullptr, "无法创建图形窗口");
    BOOL dark = FALSE;
    DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);
    if (smoke_)
        PostMessageW(hwnd, WM_APP + 7, 0, 0);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return (int)msg.wParam;
}
bool App::screenshot(const fs::path &path, int page, int w, int h) {
    Com<IWICImagingFactory> wic;
    checkHr(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                             IID_PPV_ARGS(wic.GetAddressOf())));
    Com<IWICBitmap> bitmap;
    checkHr(
        wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bitmap.GetAddressOf()));
    Com<ID2D1RenderTarget> target;
    auto props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    checkHr(factory_->CreateWicBitmapRenderTarget(bitmap.Get(), props, target.GetAddressOf()));
    int prev = page_;
    page_ = page;
    navY_ = 178 + 57.f * page_;
    pageAge_ = 1;
    clock_ = 2;
    rt_ = target.Get();
    rt_->BeginDraw();
    rt_->SetTransform(D2D1::Matrix3x2F::Scale(w / 1200.f, h / 800.f));
    draw();
    checkHr(rt_->EndDraw());
    rt_ = nullptr;
    page_ = prev;
    fs::create_directories(path.parent_path());
    Com<IWICStream> stream;
    checkHr(wic->CreateStream(stream.GetAddressOf()));
    checkHr(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE));
    Com<IWICBitmapEncoder> enc;
    checkHr(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, enc.GetAddressOf()));
    checkHr(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache));
    Com<IWICBitmapFrameEncode> frame;
    checkHr(enc->CreateNewFrame(frame.GetAddressOf(), nullptr));
    checkHr(frame->Initialize(nullptr));
    checkHr(frame->SetSize(w, h));
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    checkHr(frame->SetPixelFormat(&fmt));
    checkHr(frame->WriteSource(bitmap.Get(), nullptr));
    checkHr(frame->Commit());
    checkHr(enc->Commit());
    return true;
}
Json App::smokeTest(const fs::path &folder) {
    Json r = {{"success", true}, {"writesToRealSettings", false}, {"pages", Json::array()}};
    for (int p = 0; p < 5; p++) {
        setPage(p);
        auto file = folder / (L"ui-" + std::to_wstring(p) + L".png");
        screenshot(file, p);
        require(!hits_.empty(), "页面没有交互控件");
        std::set<int> ids;
        for (auto &h : hits_)
            require(ids.insert(h.id).second, "重复控件 ID");
        r["pages"].push_back(
            {{"page", p}, {"controls", hits_.size()}, {"png", utf8(file.filename().wstring())}});
        if (p == 1 || p == 2)
            require(std::none_of(hits_.begin(), hits_.end(), [](const auto &h) { return h.id >= 60 && h.id <= 79; }),
                    "simple mode exposed manual settings");
    }
    command(21);
    require(options_.role == Role::Secondary && !options_.display && !options_.mouse && !options_.game,
            "副机方案未隔离实体显示/游戏配置");
    command(22);
    require(options_.role == Role::Local && !options_.single, "单机方案不应只保留单屏");
    command(20);
    command(57);
    require(advanced_, "advanced settings did not expand");
    screenshot(folder / L"ui-advanced-1.png", 1);
    screenshot(folder / L"ui-advanced-2.png", 2);
    command(63);
    require(options_.width == 2560 && options_.height == 1440, "分辨率选择错误");
    command(66);
    require(options_.hz == 120, "刷新率选择错误");
    command(100);
    require(checklist_[0], "检查清单未响应");
    command(57);
    require(!advanced_, "return to automatic failed");
    setDialog(Dialog::Apply);
    dialogAge_ = 1;
    screenshot(folder / L"ui-confirm.png", 0);
    command(90);
    require(dialog_ == Dialog::None, "取消应用未响应");
    setDialog(Dialog::Display);
    dialogAge_ = 1;
    confirmDeadline_ = GetTickCount64() + 20000;
    screenshot(folder / L"ui-display-confirm.png", 1);
    setDialog(Dialog::None);
    setPage(0);
    command(22);
    toastAge_ = .35f;
    screenshot(folder / L"ui-role-toast.png", 0);
    require(std::none_of(hits_.begin(), hits_.end(), [](const auto &h) {
                return h.rect.left >= 220 && h.rect.bottom > 748;
            }), "status bar overlaps overview actions");
    command(55);
    screenshot(folder / L"ui-preview.png", 0);
    require(detail_ == Detail::Preview && preparedPlan_.size() == 2, "preview fixture missing");
    setPage(2);
    command(58);
    screenshot(folder / L"ui-audit.png", 2);
    scrollDetails(detailScrollLimit_);
    screenshot(folder / L"ui-audit-scrolled.png", 2);
    require(detail_ == Detail::Audit && detailScroll_ > 0, "audit fixture missing scrolling");
    openDetails(Detail::None);
    setDialog(Dialog::Close);
    dialogAge_ = 1;
    screenshot(folder / L"ui-close.png", 2);
    require(hits_.size() == 3, "close dialog exposes underlying actions");
    setDialog(Dialog::None);
    r["interactionChecks"] = 10;
    r["detailChecks"] = 4;
    // Exercise the real helper handshake using only an isolated temporary text file.
    WindowsSystem windows;
    auto probeRoot = fs::absolute(folder / L"watchdog-test");
    Session probe(probeRoot, windows);
    if (probe.active())
        require(probe.restore({}, true), "watchdog fixture recovery failed");
    Operation file;
    file.kind = "file";
    file.label = "watchdog sandbox file";
    file.target = {{"path", utf8((probeRoot / L"probe.txt").wstring())}};
    file.after = {{"exists", true}, {"bytes", "6f6b"}};
    HANDLE helper = nullptr;
    probe.apply({file}, "watchdog-handshake-test", {}, [&] { helper = spawnProtection(probeRoot); });
    probe.confirmDisplay();
    DWORD helperState = WaitForSingleObject(helper, 5000), exitCode = 99;
    GetExitCodeProcess(helper, &exitCode);
    CloseHandle(helper);
    require(helperState == WAIT_OBJECT_0 && exitCode == 0, "watchdog did not exit after confirmation");
    require(probe.restore(), "watchdog sandbox file restore failed");
    r["watchdogHandshakeAndConfirmedExit"] = true;
    r["watchdogTestWriteScope"] = "Isolated probe.txt only; no physical display change";
    return r;
}
int watchdog(DWORD parent, const fs::path &root, const std::wstring &readyEvent) {
    HANDLE process =
        OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, parent);
    if (!process)
        return 2;
    wchar_t own[32768], parentImage[32768];
    DWORD parentChars = 32768;
    GetModuleFileNameW(nullptr, own, 32768);
    if (!QueryFullProcessImageNameW(process, 0, parentImage, &parentChars) ||
        !fs::equivalent(own, parentImage)) {
        CloseHandle(process);
        return 3;
    }
    WindowsSystem system;
    Session session(root, system);
    auto initial = session.summary();
    if (initial.empty() || initial.at("owner") != system.owner()) {
        CloseHandle(process);
        return 4;
    }
    HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, readyEvent.c_str());
    if (!ready) {
        CloseHandle(process);
        return 5;
    }
    SetEvent(ready);
    CloseHandle(ready);
    ULONGLONG started = GetTickCount64(), displayStart = 0;
    for (;;) {
        bool alive = WaitForSingleObject(process, 250) == WAIT_TIMEOUT;
        try {
            auto j = session.summary();
            if (j.empty()) {
                if (!alive || GetTickCount64() - started > 120000)
                    break;
                continue;
            }
            if (j.at("status") == "restored")
                break;
            if (j.value("displayConfirmed", false))
                break;
            bool displayWritten = false;
            for (auto &op : j.at("operations"))
                if (op.at("kind") == "display" && (op.at("state") == "writing" || op.at("state") == "done"))
                    displayWritten = true;
            if (!displayWritten) {
                if (!alive) {
                    if (j.at("status") == "applying")
                        session.restore({}, true);
                    break;
                }
                if (GetTickCount64() - started > 120000)
                    break;
                continue;
            }
            if (!displayStart)
                displayStart = GetTickCount64();
            std::string state = j.at("status");
            if (state == "restoring" && alive)
                continue;
            if (!alive || GetTickCount64() - displayStart > 22000) {
                if (alive) {
                    TerminateProcess(process, 5);
                    WaitForSingleObject(process, 3000);
                }
                bool ok = session.restore({}, true);
                atomicWrite(
                    root / L"display-protection.log",
                    ok ? "Display confirmation expired or parent exited. Original settings restored.\n"
                       : "Display protection attempted recovery; some items need manual retry in the "
                         "application.\n");
                CloseHandle(process);
                return ok ? 0 : 1;
            }
        } catch (const std::exception &e) {
            try {
                atomicWrite(root / L"display-protection-error.log", e.what());
            } catch (...) {
            }
            if (!alive)
                break;
        }
    }
    CloseHandle(process);
    return 0;
}
} // namespace studio
