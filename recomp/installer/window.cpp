// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// HALBERD's Windows installer: its window, drawn with GDI+ in the colors of
// HALBERD's menu (src/menu.cpp). Works with the mouse and the keyboard (Tab,
// the arrows, Space, Enter, Esc) and at any display scale.

#include <windows.h>
#include <windowsx.h>
#include <objbase.h>
#include <shobjidl.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

// (gdiplus.h wants these, which NOMINMAX takes away)
namespace Gdiplus {
using std::max;
using std::min;
}
#include <gdiplus.h>

#include "files.hpp"

using namespace Gdiplus;

namespace {

constexpr float kWidth = 720.0f, kHeight = 460.0f;
const Color kPink(242, 120, 173), kPinkLight(252, 158, 201), kStar(255, 214, 77);
const Color kPlumDark(28, 11, 33), kPlum(52, 22, 56), kPlumMid(69, 31, 71), kPlumHigh(102, 46, 99);
const Color kCream(255, 245, 242), kMuted(204, 168, 194);

Color faded(const Color& c, float a) { return Color(static_cast<BYTE>(255.0f * std::clamp(a, 0.0f, 1.0f)), c.GetR(), c.GetG(), c.GetB()); }
Color mixed(const Color& a, const Color& b, float t) {
    const auto m = [t](BYTE x, BYTE y) { return static_cast<BYTE>(x + (y - x) * t); };
    return Color(m(a.GetR(), b.GetR()), m(a.GetG(), b.GetG()), m(a.GetB(), b.GetB()));
}

struct Item {
    enum Kind { kButton, kSmall, kTick, kCross } kind = kButton;
    RectF at;
    std::wstring text;
    std::function<void()> press;
    bool* ticked = nullptr;
    bool main = false;   // the page's own button
    float lit = 0.0f;    // the mouse or the keyboard is on it, eased
};

class Window {
public:
    explicit Window(Task task) : task_(task) {}
    int run();

private:
    enum Page { kStart, kHome, kAsk, kWorking, kRoms, kDone, kFailed };
    enum Work { kInstalling, kRemoving, kGetting };
    struct Look {  // for a newer version; it goes on by itself, also once the window is closed
        std::atomic<bool> done{false};
        bool answered = false;
        setup::Release latest;
    };

    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l);
    LRESULT heard(UINT m, WPARAM w, LPARAM l);
    void go(Page page);
    void begin(Work what);
    void look();
    bool newer() const { return looked_ && look_->answered && !look_->latest.version.empty(); }
    Page first() const { return task_ == Task::kRemove ? kAsk : task_ == Task::kManage ? kHome : kStart; }
    void choose_folder();
    void choose_roms();
    std::vector<setup::fs::path> chosen(const wchar_t* title, FILEOPENDIALOGOPTIONS how);
    void close();
    int at(POINT p) const;
    void press(int i);
    void tick();
    void draw(Graphics& g);
    void draw_item(Graphics& g, const Item& i, bool focused);
    void text(Graphics& g, const std::wstring& s, const RectF& r, float size, const Color& c, StringAlignment across = StringAlignmentCenter, bool bold = false,
              StringTrimming trim = StringTrimmingEllipsisCharacter);

    HWND window_ = nullptr;
    float scale_ = 1.0f;
    Task task_;
    Page page_ = kStart;
    Work what_ = kInstalling;
    std::shared_ptr<Look> look_;
    bool looked_ = false;  // (look_ is done, and shown)
    setup::fs::path new_installer_;
    std::vector<Item> items_;
    int over_ = -1, down_ = -1, focus_ = -1;
    bool keys_ = false;  // (the focus shows once a key is used)
    float shown_ = 0.0f, time_ = 0.0f;
    bool and_data_ = false;
    setup::Wish wish_;
    setup::Installed had_;
    setup::Roms roms_;
    std::wstring rom_wrong_;
    setup::Progress progress_;
    std::thread work_;
    std::atomic<bool> worked_{false};
    std::wstring wrong_;
    std::unique_ptr<Image> logo_;
    std::unique_ptr<FontFamily> font_;
};

void round_rect(GraphicsPath& p, const RectF& r, float radius) {
    const float d = std::min({radius * 2.0f, r.Width, r.Height});
    p.AddArc(r.X, r.Y, d, d, 180.0f, 90.0f);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270.0f, 90.0f);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0.0f, 90.0f);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90.0f, 90.0f);
    p.CloseFigure();
}
void fill_round(Graphics& g, const RectF& r, float radius, const Color& c) {
    GraphicsPath p;
    round_rect(p, r, radius);
    SolidBrush b(c);
    g.FillPath(&b, &p);
}
void line_round(Graphics& g, const RectF& r, float radius, const Color& c, float width) {
    GraphicsPath p;
    round_rect(p, r, radius);
    Pen pen(c, width);
    g.DrawPath(&pen, &p);
}
void star(Graphics& g, float x, float y, float radius, float turn, const Color& c) {
    PointF p[10];
    for (int i = 0; i < 10; i++) {
        const float a = turn + 3.14159265f * (static_cast<float>(i) / 5.0f - 0.5f), r = (i & 1) != 0 ? radius * 0.52f : radius;
        p[i] = PointF(x + r * std::cos(a), y + r * std::sin(a));
    }
    SolidBrush b(c);
    g.FillPolygon(&b, p, 10);
    if (c.GetA() != 255) return;  // (the two would show through each other)
    Pen edge(c, radius * 0.3f);   // (rounded points)
    edge.SetLineJoin(LineJoinRound);
    g.DrawPolygon(&edge, p, 10);
}

std::unique_ptr<Image> logo() {
    const HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(2), MAKEINTRESOURCEW(10));  // RCDATA
    if (found == nullptr) return nullptr;
    const HGLOBAL loaded = LoadResource(nullptr, found);
    const DWORD size = SizeofResource(nullptr, found);
    const HGLOBAL copy = GlobalAlloc(GMEM_MOVEABLE, size);
    if (loaded == nullptr || copy == nullptr) return nullptr;
    memcpy(GlobalLock(copy), LockResource(loaded), size);
    GlobalUnlock(copy);
    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(copy, TRUE, &stream))) return nullptr;
    std::unique_ptr<Image> image(Image::FromStream(stream));
    stream->Release();
    return image != nullptr && image->GetLastStatus() == Ok ? std::move(image) : nullptr;
}

void Window::text(Graphics& g, const std::wstring& s, const RectF& r, float size, const Color& c, StringAlignment across, bool bold, StringTrimming trim) {
    Font f(font_.get(), size, bold ? FontStyleBold : FontStyleRegular, UnitPixel);
    StringFormat how;
    how.SetAlignment(across);
    how.SetLineAlignment(StringAlignmentCenter);
    how.SetTrimming(trim);
    SolidBrush b(c);
    g.DrawString(s.c_str(), static_cast<INT>(s.size()), &f, r, &how, &b);
}

void Window::draw_item(Graphics& g, const Item& i, bool focused) {
    RectF r = i.at;
    const bool held = down_ >= 0 && &items_[static_cast<size_t>(down_)] == &i;
    if (held) r.Offset(0.0f, 1.5f);
    if (i.kind == Item::kCross) {
        fill_round(g, r, 8.0f, faded(kPink, 0.9f * i.lit));
        Pen p(mixed(kMuted, kCream, i.lit), 2.0f);
        const float in = r.Width * 0.34f;
        g.DrawLine(&p, r.X + in, r.Y + in, r.GetRight() - in, r.GetBottom() - in);
        g.DrawLine(&p, r.GetRight() - in, r.Y + in, r.X + in, r.GetBottom() - in);
    } else if (i.kind == Item::kTick) {
        const RectF box(r.X, r.Y + (r.Height - 22.0f) / 2.0f, 22.0f, 22.0f);
        const bool on = i.ticked != nullptr && *i.ticked;
        fill_round(g, box, 6.0f, on ? kPink : mixed(kPlumMid, kPlumHigh, i.lit));
        line_round(g, box, 6.0f, mixed(on ? kPink : kPlumHigh, kPinkLight, i.lit), 1.5f);
        if (on) star(g, box.X + 11.0f, box.Y + 11.8f, 6.2f, 0.0f, kStar);
        text(g, i.text, RectF(box.GetRight() + 10.0f, r.Y, r.Width - 32.0f, r.Height), 16.0f, mixed(Color(232, 214, 226), kCream, i.lit), StringAlignmentNear);
    } else {
        const float radius = i.kind == Item::kSmall ? 10.0f : 16.0f;
        if (i.main) {
            fill_round(g, RectF(r.X, r.Y + 4.0f, r.Width, r.Height), radius, faded(Color(0, 0, 0), 0.25f));
            fill_round(g, r, radius, mixed(kPink, kPinkLight, i.lit));
        } else {
            fill_round(g, r, radius, mixed(kPlumMid, kPlumHigh, 0.35f + 0.65f * i.lit));
        }
        text(g, i.text, r, i.kind == Item::kSmall ? 15.0f : 20.0f, i.main ? kPlumDark : kCream, StringAlignmentCenter, i.kind != Item::kSmall);
    }
    if (focused) line_round(g, RectF(r.X - 4.0f, r.Y - 4.0f, r.Width + 8.0f, r.Height + 8.0f), 18.0f, kStar, 2.0f);
}

void Window::draw(Graphics& g) {
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAlias);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.ScaleTransform(scale_, scale_);

    LinearGradientBrush back(PointF(0.0f, -1.0f), PointF(0.0f, kHeight + 1.0f), kPlumDark, kPlumMid);
    g.FillRectangle(&back, 0.0f, 0.0f, kWidth, kHeight);
    for (int k = 0; k < 16; k++) {  // stars drift by
        const float n = static_cast<float>(k), size = 4.0f + std::fmod(n * 3.7f, 7.0f), speed = 5.0f + size * 1.6f;
        const float x = std::fmod(n * 131.0f + time_ * speed, kWidth + 40.0f) - 20.0f, y = std::fmod(n * 89.0f + 30.0f, kHeight) + 6.0f * std::sin(time_ * 0.6f + n);
        star(g, x, y, size, time_ * 0.35f + n, faded((k % 3) == 0 ? kStar : kPinkLight, 0.10f + 0.06f * std::sin(time_ * 1.3f + n * 2.0f)));
    }
    Pen edge(kPlumHigh, 1.0f);
    g.DrawRectangle(&edge, 0.5f, 0.5f, kWidth - 1.0f, kHeight - 1.0f);

    if (logo_ != nullptr) {
        const float w = 400.0f, h = w * static_cast<float>(logo_->GetHeight()) / static_cast<float>(std::max(1u, logo_->GetWidth()));
        g.DrawImage(logo_.get(), RectF((kWidth - w) / 2.0f, 34.0f + 3.0f * std::sin(time_ * 1.4f), w, h));
    }
    const RectF line(60.0f, 172.0f, kWidth - 120.0f, 30.0f);
    const RectF under(60.0f, 206.0f, kWidth - 120.0f, 24.0f), title(60.0f, 200.0f, kWidth - 120.0f, 36.0f);
    switch (page_) {
        case kStart: {
            text(g, L"Kirby 64: The Crystal Shards, recompiled for PC", line, 17.0f, kMuted);
            text(g, L"Folder", RectF(110.0f, 216.0f, 200.0f, 20.0f), 14.0f, kMuted, StringAlignmentNear);
            const RectF box(110.0f, 238.0f, 396.0f, 38.0f);
            fill_round(g, box, 10.0f, kPlumDark);
            line_round(g, box, 10.0f, kPlumHigh, 1.0f);
            text(g, wish_.folder.wstring(), RectF(box.X + 10.0f, box.Y, box.Width - 20.0f, box.Height), 14.0f, kCream, StringAlignmentNear, false, StringTrimmingEllipsisPath);
            if (newer()) text(g, look_->latest.version + L" is out. This is " HALBERD_VERSION L".", RectF(60.0f, 408.0f, 330.0f, 32.0f), 15.0f, kStar, StringAlignmentFar);
            else text(g, L"The game is not included: you add your own ROM once HALBERD is installed.", RectF(60.0f, 410.0f, kWidth - 120.0f, 24.0f), 13.5f, kMuted);
            break;
        }
        case kHome:
            text(g, L"HALBERD " + had_.version, line, 22.0f, kCream, StringAlignmentCenter, true);
            text(g, !looked_ ? L"Looking for updates..." : !look_->answered ? L"GitHub did not answer. Are you online?" : newer() ? look_->latest.version + L" is out." : L"This is the newest version.", under, 16.0f,
                 newer() ? kStar : kMuted);
            break;
        case kAsk:
            text(g, L"Remove HALBERD from this PC?", line, 22.0f, kCream, StringAlignmentCenter, true);
            text(g, and_data_ ? L"Your saves and the copy of your ROM will be gone for good." : L"Your saves, settings and mods stay.", under, 15.0f, and_data_ ? kStar : kMuted);
            break;
        case kWorking: {
            text(g, what_ == kRemoving ? L"Removing HALBERD" : what_ == kGetting ? L"Downloading " + look_->latest.version : had_.there ? L"Updating HALBERD" : L"Installing HALBERD", title, 22.0f, kCream, StringAlignmentCenter, true);
            const RectF bar(110.0f, 270.0f, kWidth - 220.0f, 18.0f);
            fill_round(g, bar, 9.0f, kPlumDark);
            const float w = std::max(18.0f, bar.Width * shown_);
            fill_round(g, RectF(bar.X, bar.Y, w, bar.Height), 9.0f, kPink);
            star(g, bar.X + w - 4.0f, bar.Y + 9.0f, 17.0f, time_ * 3.0f, kStar);
            break;
        }
        case kRoms: {
            text(g, task_ == Task::kManage && !worked_ ? L"Your ROMs" : roms_.usa ? L"HALBERD is ready to play" : L"HALBERD is installed. Now add your ROM.", RectF(line.X, 166.0f, line.Width, 32.0f), 21.0f, kCream, StringAlignmentCenter, true);
            const auto row = [&](float y, bool has, const wchar_t* name, const wchar_t* what) {
                const RectF box(110.0f, y, 500.0f, 52.0f);
                fill_round(g, box, 12.0f, faded(kPlumDark, 0.75f));
                star(g, box.X + 28.0f, box.Y + 27.0f, 11.0f, has ? 0.15f * std::sin(time_ * 2.0f) : 0.0f, has ? kStar : kPlumHigh);
                text(g, name, RectF(box.X + 54.0f, box.Y + 5.0f, 330.0f, 22.0f), 16.0f, kCream, StringAlignmentNear);
                text(g, has ? L"Added" : what, RectF(box.X + 54.0f, box.Y + 27.0f, 330.0f, 19.0f), 13.5f, has ? kStar : kMuted, StringAlignmentNear);
            };
            row(208.0f, roms_.usa, L"Kirby 64: The Crystal Shards (USA)", L"Needed to play: .z64, .v64, .n64 or .zip");
            row(268.0f, roms_.japanese, L"Hoshi no Kirby 64 (Japan)", L"Optional: Japanese HUD, items, text and title");
            if (!rom_wrong_.empty()) text(g, rom_wrong_, RectF(60.0f, 322.0f, kWidth - 120.0f, 24.0f), 14.0f, kPinkLight);
            text(g, L"HALBERD keeps its own copy. Your files stay as they are.", RectF(60.0f, 414.0f, kWidth - 120.0f, 24.0f), 13.5f, kMuted);
            break;
        }
        case kDone:
            text(g, what_ == kRemoving ? L"HALBERD is removed." : L"HALBERD is up to date.", title, 25.0f, kCream, StringAlignmentCenter, true);
            text(g, what_ == kRemoving ? L"Thank you for playing." : L"This is " HALBERD_VERSION L".", RectF(60.0f, 240.0f, kWidth - 120.0f, 26.0f), 16.0f, kMuted);
            for (int k = 0; k < 5; k++) star(g, kWidth / 2.0f + 52.0f * static_cast<float>(k - 2), 292.0f + 5.0f * std::sin(time_ * 3.0f + static_cast<float>(k)), 9.0f, 0.2f * std::sin(time_ * 2.0f + static_cast<float>(k)), (k & 1) != 0 ? kPinkLight : kStar);
            break;
        case kFailed:
            text(g, what_ == kRemoving ? L"HALBERD was not removed" : what_ == kGetting ? L"HALBERD was not updated" : L"HALBERD was not installed", title, 22.0f, kCream, StringAlignmentCenter, true);
            text(g, wrong_, RectF(80.0f, 238.0f, kWidth - 160.0f, 50.0f), 16.0f, kPinkLight);
            break;
    }
    for (size_t i = 0; i < items_.size(); i++) draw_item(g, items_[i], keys_ && static_cast<int>(i) == focus_);
}

void Window::go(Page page) {
    page_ = page;
    items_.clear();
    over_ = down_ = -1;
    const auto add = [&](Item::Kind kind, RectF at, const wchar_t* name, std::function<void()> press, bool main = false, bool* ticked = nullptr) {
        items_.push_back({kind, at, name, std::move(press), ticked, main});
    };
    const float mid = kWidth / 2.0f;
    const RectF left(mid - 190.0f, 340.0f, 180.0f, 56.0f), right(mid + 10.0f, 340.0f, 180.0f, 56.0f);
    if (page == kStart) {
        const bool same = had_.version == HALBERD_VERSION;
        add(Item::kButton, RectF(mid - 130.0f, 340.0f, 260.0f, 56.0f), !had_.there ? L"Install" : same ? L"Install Again" : L"Update", [this] { begin(kInstalling); }, true);
        add(Item::kSmall, RectF(516.0f, 238.0f, 94.0f, 38.0f), L"Change", [this] { choose_folder(); });
        add(Item::kTick, RectF(110.0f, 292.0f, 230.0f, 28.0f), L"Start Menu shortcut", nullptr, false, &wish_.start_menu);
        add(Item::kTick, RectF(380.0f, 292.0f, 230.0f, 28.0f), L"Desktop shortcut", nullptr, false, &wish_.desktop);
        if (newer()) add(Item::kSmall, RectF(404.0f, 408.0f, 130.0f, 32.0f), L"Get It Instead", [this] { begin(kGetting); });
    } else if (page == kHome) {
        roms_ = setup::roms(wish_.folder);
        const auto play = [this] { roms_.usa ? (setup::start_game(wish_.folder), close()) : go(kRoms); };
        std::vector<std::pair<const wchar_t*, std::function<void()>>> links;
        if (newer()) {
            add(Item::kButton, RectF(mid - 130.0f, 252.0f, 260.0f, 56.0f), L"Update", [this] { begin(kGetting); }, true);
            links.push_back({L"Play", play});
            links.push_back({L"What Is New", [this] { setup::open_notes(look_->latest); }});
        } else {
            add(Item::kButton, RectF(mid - 130.0f, 252.0f, 260.0f, 56.0f), L"Play", play, true);
            if (looked_) links.push_back({L"Look Again", [this] { look(); }});
        }
        links.push_back({L"ROMs", [this] { go(kRoms); }});
        links.push_back({L"Remove", [this] { go(kAsk); }});
        for (size_t i = 0; i < links.size(); i++) add(Item::kSmall, RectF(mid + 140.0f * (static_cast<float>(i) - static_cast<float>(links.size()) / 2.0f) + 6.0f, 340.0f, 128.0f, 38.0f), links[i].first, links[i].second);
    } else if (page == kAsk) {
        add(Item::kButton, RectF(mid - 190.0f, 320.0f, 180.0f, 56.0f), L"Remove", [this] { begin(kRemoving); }, true);
        add(Item::kButton, RectF(mid + 10.0f, 320.0f, 180.0f, 56.0f), L"Keep It", [this] { task_ == Task::kRemove ? close() : go(first()); });
        add(Item::kTick, RectF(170.0f, 254.0f, 420.0f, 28.0f), L"Also delete my saves, settings and mods", nullptr, false, &and_data_);
    } else if (page == kRoms) {
        roms_ = setup::roms(wish_.folder);
        const bool from_home = task_ == Task::kManage && !worked_;
        if (roms_.usa && !from_home) add(Item::kButton, RectF(left.X, 354.0f, left.Width, 50.0f), L"Play", [this] { setup::start_game(wish_.folder); close(); }, true);
        add(Item::kSmall, RectF(506.0f, 216.0f, 94.0f, 36.0f), roms_.usa ? L"Change" : L"Choose", [this] { choose_roms(); }, !roms_.usa);
        add(Item::kSmall, RectF(506.0f, 276.0f, 94.0f, 36.0f), roms_.japanese ? L"Change" : L"Choose", [this] { choose_roms(); });
        if (from_home) add(Item::kButton, RectF(mid - 90.0f, 354.0f, 180.0f, 50.0f), L"Back", [this] { rom_wrong_.clear(), go(kHome); });
        else add(Item::kButton, RectF(roms_.usa ? right.X : mid - 90.0f, 354.0f, 180.0f, 50.0f), roms_.usa ? L"Close" : L"Later", [this] { close(); });
    } else if (page == kDone && what_ == kRemoving) {
        add(Item::kButton, RectF(mid - 90.0f, 340.0f, 180.0f, 56.0f), L"Close", [this] { close(); }, true);
    } else if (page == kDone) {
        add(Item::kButton, left, L"Play", [this] { setup::start_game(wish_.folder); close(); }, true);
        add(Item::kButton, right, L"Close", [this] { close(); });
    } else if (page == kFailed) {
        add(Item::kButton, left, L"Back", [this] { go(first()); }, true);
        add(Item::kButton, right, L"Close", [this] { close(); });
    }
    add(Item::kCross, RectF(kWidth - 40.0f, 12.0f, 28.0f, 28.0f), L"", [this] { close(); });
    focus_ = 0;
}

void Window::begin(Work what) {
    if (work_.joinable()) work_.join();
    what_ = what;
    shown_ = 0.0f;
    progress_.part = 0.0f;
    progress_.stop = false;
    worked_ = false;
    go(kWorking);
    work_ = std::thread([this] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);  // (shortcuts)
        wrong_ = what_ == kRemoving ? setup::uninstall(wish_.folder, and_data_, progress_) : what_ == kGetting ? setup::get(look_->latest, new_installer_, progress_) : setup::install(wish_, progress_);
        if (SUCCEEDED(com)) CoUninitialize();
        worked_ = true;
    });
}

void Window::look() {
    look_ = std::make_shared<Look>();
    looked_ = false;
    std::thread([look = look_, version = task_ == Task::kInstall ? std::wstring(HALBERD_VERSION) : had_.version] {
        look->answered = setup::newer(version, look->latest);
        look->done = true;
    }).detach();
    if (page_ == kHome) go(kHome);
}

std::vector<setup::fs::path> Window::chosen(const wchar_t* title, FILEOPENDIALOGOPTIONS how) {
    std::vector<setup::fs::path> all;
    IFileOpenDialog* d = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return all;
    FILEOPENDIALOGOPTIONS o = 0;
    d->GetOptions(&o);
    d->SetOptions(o | how | FOS_FORCEFILESYSTEM);
    d->SetTitle(title);
    const COMDLG_FILTERSPEC roms[] = {{L"N64 ROM (.z64, .v64, .n64, .zip)", L"*.z64;*.v64;*.n64;*.zip"}};
    if ((how & FOS_PICKFOLDERS) == 0) d->SetFileTypes(1, roms);
    IShellItemArray* items = nullptr;
    if (SUCCEEDED(d->Show(window_)) && SUCCEEDED(d->GetResults(&items))) {
        DWORD n = 0;
        items->GetCount(&n);
        for (DWORD i = 0; i < n; i++) {
            IShellItem* item = nullptr;
            PWSTR path = nullptr;
            if (FAILED(items->GetItemAt(i, &item))) continue;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) all.emplace_back(path);
            CoTaskMemFree(path);
            item->Release();
        }
        items->Release();
    }
    d->Release();
    return all;
}
void Window::choose_folder() {
    if (const auto all = chosen(L"Where should HALBERD go?", FOS_PICKFOLDERS); !all.empty()) wish_.folder = setup::in_own_folder(all[0]);
}
void Window::choose_roms() {  // (either one, or both at once: each goes where it belongs)
    const auto all = chosen(L"Choose your ROM", FOS_FILEMUSTEXIST | FOS_ALLOWMULTISELECT);
    if (all.empty()) return;
    SetCursor(LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_WAIT)));
    rom_wrong_ = setup::add_roms(wish_.folder, all);
    go(kRoms);
}

void Window::close() {
    if (page_ == kWorking && !worked_) {
        progress_.stop = true;  // (it ends when nothing is half done)
        return;
    }
    DestroyWindow(window_);
}

int Window::at(POINT p) const {
    for (size_t i = 0; i < items_.size(); i++) {
        if (items_[i].at.Contains(static_cast<float>(p.x) / scale_, static_cast<float>(p.y) / scale_)) return static_cast<int>(i);
    }
    return -1;
}

void Window::press(int i) {
    if (i < 0 || i >= static_cast<int>(items_.size())) return;
    if (bool* t = items_[static_cast<size_t>(i)].ticked; t != nullptr) {
        *t = !*t;
    } else if (const std::function<void()> f = items_[static_cast<size_t>(i)].press; f) {  // (a copy: it may make the page anew)
        f();
    }
}

void Window::tick() {
    constexpr float kStep = 1.0f / 60.0f;
    time_ += kStep;
    for (size_t i = 0; i < items_.size(); i++) {
        const bool on = static_cast<int>(i) == over_ || (keys_ && static_cast<int>(i) == focus_);
        items_[i].lit += ((on ? 1.0f : 0.0f) - items_[i].lit) * 0.22f;
    }
    if (page_ == kWorking) {
        shown_ = std::min(shown_ + 0.03f, shown_ + (progress_.part - shown_) * 0.2f + 0.002f * (progress_.part > shown_ ? 1.0f : 0.0f));
        if (worked_ && (!wrong_.empty() || progress_.stop || shown_ > 0.985f)) {
            work_.join();
            if (progress_.stop && progress_.part < 1.0f && wrong_.empty()) return void(DestroyWindow(window_));
            if (what_ == kGetting && wrong_.empty()) {
                if (setup::start_installer(new_installer_)) return void(DestroyWindow(window_));
                wrong_ = L"Windows did not start the new installer.";
            }
            go(!wrong_.empty() ? kFailed : what_ == kInstalling && (!had_.there || !setup::roms(wish_.folder).usa) ? kRoms : kDone);
        }
    }
    if (look_ != nullptr && !looked_ && look_->done) {
        looked_ = true;
        if (page_ == kHome || page_ == kStart) go(page_);
    }
    InvalidateRect(window_, nullptr, FALSE);
}

LRESULT Window::heard(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_TIMER: tick(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT p;
            const HDC dc = BeginPaint(window_, &p);
            RECT r;
            GetClientRect(window_, &r);
            const HDC mem = CreateCompatibleDC(dc);
            const HBITMAP map = CreateCompatibleBitmap(dc, r.right, r.bottom);
            const HGDIOBJ before = SelectObject(mem, map);
            {
                Graphics g(mem);
                draw(g);
            }
            BitBlt(dc, 0, 0, r.right, r.bottom, mem, 0, 0, SRCCOPY);
            SelectObject(mem, before);
            DeleteObject(map);
            DeleteDC(mem);
            EndPaint(window_, &p);
            return 0;
        }
        case WM_NCHITTEST: {  // moved by any place that does nothing else
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(window_, &p);
            return at(p) >= 0 ? HTCLIENT : HTCAPTION;
        }
        case WM_MOUSEMOVE:
            over_ = at({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            keys_ = false;
            return 0;
        case WM_NCMOUSEMOVE: over_ = -1; break;
        case WM_SETCURSOR:
            SetCursor(LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(over_ >= 0 ? IDC_HAND : IDC_ARROW)));
            return TRUE;
        case WM_LBUTTONDOWN:
            down_ = at({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            SetCapture(window_);
            return 0;
        case WM_LBUTTONUP: {
            const int was = std::exchange(down_, -1), here = at({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            ReleaseCapture();
            if (was >= 0 && was == here) press(here);
            return 0;
        }
        case WM_KEYDOWN: {
            const int n = static_cast<int>(items_.size());
            const bool back = w == VK_LEFT || w == VK_UP || (w == VK_TAB && GetKeyState(VK_SHIFT) < 0);
            if (back || w == VK_TAB || w == VK_RIGHT || w == VK_DOWN) {
                if (std::exchange(keys_, true) && n > 0) focus_ = (focus_ + (back ? n - 1 : 1)) % n;
            } else if (w == VK_RETURN || w == VK_SPACE) {
                if ((l & 0x40000000) == 0) press(keys_ || w == VK_RETURN ? focus_ : -1);
            } else if (w == VK_ESCAPE) {
                close();
            }
            return 0;
        }
        case WM_CLOSE: close(); return 0;
        case WM_DPICHANGED: {
            const RECT& r = *reinterpret_cast<const RECT*>(l);
            scale_ = static_cast<float>(HIWORD(w)) / 96.0f;
            SetWindowPos(window_, nullptr, r.left, r.top, static_cast<int>(kWidth * scale_), static_cast<int>(kHeight * scale_), SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_DESTROY: PostQuitMessage(0); return 0;
        default: break;
    }
    return DefWindowProcW(window_, m, w, l);
}

LRESULT CALLBACK Window::proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCREATE) {
        auto* self = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        self->window_ = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<Window*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    return self != nullptr ? self->heard(m, w, l) : DefWindowProcW(h, m, w, l);
}

int Window::run() {
    logo_ = logo();
    for (const wchar_t* name : {L"Segoe UI", L"DejaVu Sans"}) {
        font_ = std::make_unique<FontFamily>(name);
        if (font_->IsAvailable()) break;
    }
    if (!font_->IsAvailable()) font_.reset(FontFamily::GenericSansSerif()->Clone());
    had_ = setup::installed();
    wish_.folder = setup::has_files() ? setup::usual_folder() : setup::own_exe().parent_path();
    wish_.desktop = setup::shortcut_there(true);
    if (had_.there) wish_.start_menu = setup::shortcut_there(false);

    WNDCLASSEXW c{};
    c.cbSize = sizeof(c);
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.hIcon = LoadIconW(c.hInstance, MAKEINTRESOURCEW(1));
    c.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    c.lpszClassName = L"HALBERDSetup";
    c.style = CS_DROPSHADOW;
    RegisterClassExW(&c);
    const HDC screen = GetDC(nullptr);
    scale_ = static_cast<float>(GetDeviceCaps(screen, LOGPIXELSX)) / 96.0f;
    ReleaseDC(nullptr, screen);
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int width = static_cast<int>(kWidth * scale_), height = static_cast<int>(kHeight * scale_);
    CreateWindowExW(WS_EX_APPWINDOW, c.lpszClassName, L"HALBERD Setup", WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX,
                    work.left + (work.right - work.left - width) / 2, work.top + (work.bottom - work.top - height) / 2, width, height, nullptr, nullptr, c.hInstance, this);
    if (window_ == nullptr) return 1;
    const DWORD round = 2;  // DWMWCP_ROUND, for DWMWA_WINDOW_CORNER_PREFERENCE (33): Windows 11
    DwmSetWindowAttribute(window_, 33, &round, sizeof(round));
    go(first());
    if (task_ == Task::kInstallNow) begin(kInstalling);
    else if (task_ != Task::kRemove) look();
    ShowWindow(window_, SW_SHOW);
    SetForegroundWindow(window_);
    SetTimer(window_, 1, 15, nullptr);
    for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (work_.joinable()) work_.join();
    logo_.reset();
    font_.reset();
    return 0;
}

}  // namespace

int show_window(Task task) {
    ULONG_PTR token = 0;
    GdiplusStartupInput input;
    if (GdiplusStartup(&token, &input, nullptr) != Ok) return 1;
    int result;
    {
        Window w(task);
        result = w.run();
    }
    GdiplusShutdown(token);
    return result;
}
