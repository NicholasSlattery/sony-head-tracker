// headphones_ui.cpp
// Native Win32 "Headphones" window: a modeless, dark, owner-drawn panel over
// the portable headphones::Controller. Every control reflects the controller's
// snapshot (the headset's confirmed state); writes go through the controller,
// which gates them on confirmed capabilities and reads them back.
#ifdef _WIN32

#include "sony_head_tracker/windows_prelude.hpp"

#include "sony_head_tracker/headphones.hpp"
#include "sony_head_tracker/headphones_session.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace sony {

namespace {

using namespace sony::headphones;

// ---------------------------------------------------------------- palette --
constexpr COLORREF kBg = RGB(13, 18, 27);          // #0d121b
constexpr COLORREF kPanel = RGB(23, 31, 44);       // #171f2c
constexpr COLORREF kField = RGB(32, 42, 58);
constexpr COLORREF kFieldHot = RGB(40, 52, 71);
constexpr COLORREF kBorder = RGB(42, 54, 73);
constexpr COLORREF kText = RGB(240, 244, 250);
constexpr COLORREF kMuted = RGB(139, 152, 173);
constexpr COLORREF kAccent = RGB(88, 224, 186);    // #58e0ba
constexpr COLORREF kOnAccent = RGB(9, 24, 20);
constexpr COLORREF kWarn = RGB(255, 196, 86);
constexpr COLORREF kError = RGB(255, 120, 120);

constexpr UINT kMsgUpdate = WM_APP + 41;
constexpr UINT_PTR kTimerTick = 1;
constexpr UINT_PTR kTimerEq = 2;
constexpr UINT_PTR kTimerAmbient = 3;
constexpr wchar_t kClassName[] = L"SonyHeadTrackerHeadphones";

enum Page { pageOverview, pageSound, pageEq, pageSettings, pageSources, pageLegacy, pageCount };

enum Id : int {
    idNav = 100,
    idDevice = 200, idRefreshDevices, idConnect, idAutoReconnect, idShowIds, idCopyDiag, idRefreshSettings,
    idNoiseNc = 300, idNoiseAmbient, idNoiseOff, idAmbientLevel, idVoiceFocus, idDsee,
    idEqPreset = 400, idEqUndo, idEqFlat, idEqBand0 = 410, idClearBass = 430,
    idApo = 500, idSpeakToChat, idAdaptive, idS2cOnConnect,
    idSources = 600, idSourcesRefresh, idSwitch, idPin, idSwitchPin, idRelease, idTwoDevice, idCopyDiag2, idSwitchHere,
    idVpt = 700, idSoundPosition,
};

enum class Kind { nav, primary, secondary, toggle, segment };

struct Card { RECT rc{}; std::wstring title; };

std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(std::max(0, n)), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::wstring hz(int f) {
    if (f >= 1000) {
        const int whole = f / 1000, tenth = (f % 1000) / 100;
        return std::to_wstring(whole) + (tenth ? L"." + std::to_wstring(tenth) : L"") + L"k";
    }
    return std::to_wstring(f);
}

std::wstring signedValue(int v) { return (v > 0 ? L"+" : L"") + std::to_wstring(v); }

// Opts the process into dark common-control rendering where Windows supports
// it (uxtheme ordinals 135/133, used by many native apps). Silently does
// nothing on systems without them.
void allowDarkControls(HWND control) {
    static HMODULE uxtheme = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!uxtheme) return;
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using AllowDarkModeForWindowFn = BOOL(WINAPI*)(HWND, BOOL);
    static auto setMode = reinterpret_cast<SetPreferredAppModeFn>(reinterpret_cast<void*>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(135))));
    static auto allow = reinterpret_cast<AllowDarkModeForWindowFn>(reinterpret_cast<void*>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(133))));
    static bool modeSet = false;
    using RefreshPolicyFn = void(WINAPI*)();
    static auto refresh = reinterpret_cast<RefreshPolicyFn>(reinterpret_cast<void*>(GetProcAddress(uxtheme, MAKEINTRESOURCEA(104))));
    if (setMode && !modeSet) { setMode(1 /*AllowDark*/); if (refresh) refresh(); modeSet = true; }
    if (allow) allow(control, TRUE);
}

void fillRound(HDC dc, const RECT& r, int radius, COLORREF fill, COLORREF border) {
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    auto oldB = SelectObject(dc, brush);
    auto oldP = SelectObject(dc, pen);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
    SelectObject(dc, oldB);
    SelectObject(dc, oldP);
    DeleteObject(brush);
    DeleteObject(pen);
}

void fillRect(HDC dc, const RECT& r, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

void text(HDC dc, const std::wstring& s, RECT r, HFONT font, COLORREF color, UINT flags = DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX) {
    auto old = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, s.c_str(), static_cast<int>(s.size()), &r, flags);
    SelectObject(dc, old);
}

// ----------------------------------------------------------------- window --
class HeadphonesWindow {
public:
    HWND hwnd{};

    static HeadphonesWindow* from(HWND h) { return reinterpret_cast<HeadphonesWindow*>(GetWindowLongPtrW(h, GWLP_USERDATA)); }

    void create(HWND parent);
    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);

private:
    Controller& ctl() { return sharedController(); }
    int px(int v) const { return MulDiv(v, static_cast<int>(dpi_), 96); }

    HWND add(const wchar_t* cls, const wchar_t* label, DWORD style, int id, Page page, Kind kind = Kind::secondary);
    HWND button(const wchar_t* label, int id, Page page, Kind kind) { return add(L"BUTTON", label, BS_OWNERDRAW | WS_TABSTOP, id, page, kind); }
    HWND combo(int id, Page page) {
        return add(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP, id, page);
    }
    HWND slider(int id, Page page, bool vertical) {
        return add(TRACKBAR_CLASSW, L"", TBS_NOTICKS | WS_TABSTOP | (vertical ? TBS_VERT : TBS_HORZ), id, page);
    }

    void buildControls();
    void rebuildFonts();
    void layout();
    void showPage(Page page);
    void applySnapshot();
    void updateVisibility();
    void paint(HDC dc, const RECT& client);
    void paintOverview(HDC dc);
    void paintSound(HDC dc);
    void paintEq(HDC dc);
    void paintSettings(HDC dc);
    void paintSources(HDC dc);
    void paintLegacy(HDC dc);
    void paintCard(HDC dc, const Card& c);
    void paintBatteryCell(HDC dc, RECT r, const wchar_t* label, const BatteryCell& cell, bool showUnsupported);
    void paintKeyValue(HDC dc, int x, int& y, int width, const std::wstring& key, const std::wstring& value);
    void paintNotAvailable(HDC dc, const RECT& r, const wchar_t* message);
    void drawItem(const DRAWITEMSTRUCT& di);
    void drawComboItem(const DRAWITEMSTRUCT& di);
    LRESULT customDrawSlider(NMCUSTOMDRAW& cd);
    void onCommand(int id, int code, HWND control);
    void onSlider(HWND control, int code);
    void sendEqDraft();
    void sendAmbient();
    void copyDiagnostics();
    bool toggleState(int id) const;
    std::wstring sourceLabel(const Source& s, int index) const;
    std::string selectedSourceAddress() const;
    bool editing(std::uint64_t until) const { return GetTickCount64() < until; }

    UINT dpi_{96};
    HFONT font_{}, small_{}, title_{}, section_{}, big_{}, icons_{};
    HBRUSH bgBrush_{}, panelBrush_{}, fieldBrush_{};
    Page page_{pageOverview};
    std::array<std::vector<HWND>, pageCount> pageControls_{};
    std::map<int, Kind> kinds_;
    std::map<int, bool> toggles_;              // device-confirmed toggle states
    std::map<int, bool> optimistic_;           // shown while a write is pending
    std::array<HWND, pageCount> nav_{};
    std::array<std::vector<Card>, pageCount> cards_{};
    Snapshot snap_;
    bool showIds_{};
    std::atomic<bool> updatePosted_{false};

    HWND device_{}, connect_{}, refreshDevices_{}, autoReconnect_{}, showIdsToggle_{}, copyDiag_{}, refreshSettings_{};
    HWND noiseSeg_[3]{}, ambient_{}, voice_{}, dsee_{};
    HWND eqPreset_{}, eqUndo_{}, eqFlat_{}, eqBands_[10]{}, clearBass_{};
    HWND apo_{}, s2c_{}, adaptive_{}, s2cOnConnect_{};
    HWND sources_{}, sourcesRefresh_{}, switch_{}, switchHere_{}, pin_{}, switchPin_{}, release_{}, twoDevice_{}, copyDiag2_{};
    HWND vpt_{}, soundPos_{};

    // Local drafts so dragging is never fought by incoming snapshots.
    std::vector<int> eqDraft_;
    int clearBassDraft_{};
    std::uint64_t eqEditUntil_{}, ambientEditUntil_{};
    int ambientDraft_{1};
    std::vector<std::uint8_t> presetIds_;
    std::vector<std::string> deviceAddresses_;
    std::vector<std::string> sourceAddresses_;
    RECT curveRect_{}, eqBandArea_{}, statusRect_{};
    int sourcesHeaderY_{};
};

std::atomic<HWND> g_window{nullptr};
HHOOK g_hook{};
thread_local HeadphonesWindow* t_pendingWindow = nullptr;   // owned by us until WM_NCCREATE

// Lets Tab / arrow keys / Space navigate the modeless window without touching
// the host application's message loop.
LRESULT CALLBACK messageHook(int code, WPARAM wp, LPARAM lp) {
    if (code >= 0 && wp == PM_REMOVE) {
        auto* msg = reinterpret_cast<MSG*>(lp);
        HWND window = g_window.load();
        if (window && msg->message >= WM_KEYFIRST && msg->message <= WM_KEYLAST &&
            (msg->hwnd == window || IsChild(window, msg->hwnd))) {
            // Let open combo drop-downs handle their own keys.
            wchar_t cls[32]{};
            GetClassNameW(msg->hwnd, cls, 32);
            const bool comboList = wcscmp(cls, L"ComboLBox") == 0;
            if (!comboList && IsDialogMessageW(window, msg)) {
                msg->message = WM_NULL;
                msg->wParam = 0;
                msg->lParam = 0;
            }
        }
    }
    return CallNextHookEx(g_hook, code, wp, lp);
}

LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        auto* self = static_cast<HeadphonesWindow*>(cs->lpCreateParams);
        self->hwnd = hwnd;
        t_pendingWindow = nullptr;   // the window now owns self and deletes it in WM_NCDESTROY
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (auto* self = HeadphonesWindow::from(hwnd)) {
        const LRESULT r = self->handle(msg, wp, lp);
        if (msg == WM_NCDESTROY) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            delete self;
        }
        return r;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void HeadphonesWindow::create(HWND parent) {
    static bool registered = false;
    HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = windowProc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kClassName;
        wc.hIcon = parent ? reinterpret_cast<HICON>(GetClassLongPtrW(parent, GCLP_HICON)) : nullptr;
        wc.hIconSm = parent ? reinterpret_cast<HICON>(GetClassLongPtrW(parent, GCLP_HICONSM)) : nullptr;
        RegisterClassExW(&wc);
        registered = true;
    }
    UINT dpi = parent ? GetDpiForWindow(parent) : 96;
    if (!dpi) dpi = 96;
    CreateWindowExW(WS_EX_CONTROLPARENT, kClassName, L"Headphones", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                    CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(920, static_cast<int>(dpi), 96), MulDiv(680, static_cast<int>(dpi), 96),
                    parent, nullptr, instance, this);
}

HWND HeadphonesWindow::add(const wchar_t* cls, const wchar_t* label, DWORD style, int id, Page page, Kind kind) {
    HWND h = CreateWindowExW(0, cls, label, WS_CHILD | style, 0, 0, 10, 10, hwnd,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font_), FALSE);
    if (page >= 0 && page < pageCount) pageControls_[static_cast<std::size_t>(page)].push_back(h);
    kinds_[id] = kind;
    return h;
}

void HeadphonesWindow::rebuildFonts() {
    for (HFONT f : {font_, small_, title_, section_, big_, icons_}) if (f) DeleteObject(f);
    auto make = [&](int size, int weight, const wchar_t* face) {
        return CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
    };
    font_ = make(15, FW_NORMAL, L"Segoe UI");
    small_ = make(13, FW_NORMAL, L"Segoe UI");
    title_ = make(22, FW_SEMIBOLD, L"Segoe UI");
    section_ = make(12, FW_BOLD, L"Segoe UI");
    big_ = make(28, FW_SEMIBOLD, L"Segoe UI");
    icons_ = make(16, FW_NORMAL, L"Segoe MDL2 Assets");
    EnumChildWindows(hwnd, [](HWND child, LPARAM lp) -> BOOL {
        SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(lp), TRUE);
        return TRUE;
    }, reinterpret_cast<LPARAM>(font_));
    for (HWND c : {device_, eqPreset_, apo_, vpt_, soundPos_})
        if (c) SendMessageW(c, CB_SETITEMHEIGHT, 0, px(26));
}

void HeadphonesWindow::buildControls() {
    static const wchar_t* navLabels[pageCount] = {L"Overview", L"Sound", L"Equalizer", L"Settings", L"Sources", L"Legacy"};
    for (int i = 0; i < pageCount; ++i) nav_[static_cast<std::size_t>(i)] = add(L"BUTTON", navLabels[i], BS_OWNERDRAW | WS_TABSTOP | WS_VISIBLE, idNav + i, pageCount, Kind::nav);

    device_ = combo(idDevice, pageOverview);
    refreshDevices_ = button(L"Refresh list", idRefreshDevices, pageOverview, Kind::secondary);
    connect_ = button(L"Connect", idConnect, pageOverview, Kind::primary);
    autoReconnect_ = button(L"Reconnect to this headset automatically", idAutoReconnect, pageOverview, Kind::toggle);
    showIdsToggle_ = button(L"Show identifiers", idShowIds, pageOverview, Kind::toggle);
    copyDiag_ = button(L"Copy diagnostics", idCopyDiag, pageOverview, Kind::secondary);
    refreshSettings_ = button(L"Read headset again", idRefreshSettings, pageOverview, Kind::secondary);

    noiseSeg_[0] = button(L"Noise cancelling", idNoiseNc, pageSound, Kind::segment);
    noiseSeg_[1] = button(L"Ambient sound", idNoiseAmbient, pageSound, Kind::segment);
    noiseSeg_[2] = button(L"Off", idNoiseOff, pageSound, Kind::segment);
    ambient_ = slider(idAmbientLevel, pageSound, false);
    voice_ = button(L"Focus on voice", idVoiceFocus, pageSound, Kind::toggle);
    dsee_ = button(L"DSEE upscaling", idDsee, pageSound, Kind::toggle);

    eqPreset_ = combo(idEqPreset, pageEq);
    eqUndo_ = button(L"Undo", idEqUndo, pageEq, Kind::secondary);
    eqFlat_ = button(L"Flat", idEqFlat, pageEq, Kind::secondary);
    for (int i = 0; i < 10; ++i) eqBands_[i] = slider(idEqBand0 + i, pageEq, true);
    clearBass_ = slider(idClearBass, pageEq, true);

    apo_ = combo(idApo, pageSettings);
    s2c_ = button(L"Speak-to-Chat", idSpeakToChat, pageSettings, Kind::toggle);
    adaptive_ = button(L"Adaptive volume", idAdaptive, pageSettings, Kind::toggle);
    s2cOnConnect_ = button(L"Turn Speak-to-Chat off whenever this headset connects", idS2cOnConnect, pageSettings, Kind::toggle);

    twoDevice_ = button(L"Connect to two devices at once", idTwoDevice, pageSources, Kind::toggle);
    sources_ = add(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOCOLUMNHEADER | WS_TABSTOP, idSources, pageSources);
    switch_ = button(L"Play from selected", idSwitch, pageSources, Kind::primary);
    switchHere_ = button(L"Play from this PC", idSwitchHere, pageSources, Kind::secondary);
    switchPin_ = button(L"Play here and pin", idSwitchPin, pageSources, Kind::secondary);
    pin_ = button(L"Pin current", idPin, pageSources, Kind::secondary);
    release_ = button(L"Release pin", idRelease, pageSources, Kind::secondary);
    sourcesRefresh_ = button(L"Refresh", idSourcesRefresh, pageSources, Kind::secondary);
    copyDiag2_ = button(L"Copy redacted diagnostics", idCopyDiag2, pageSources, Kind::secondary);

    vpt_ = combo(idVpt, pageLegacy);
    soundPos_ = combo(idSoundPosition, pageLegacy);

    for (const auto& o : autoPowerOffOptions()) SendMessageW(apo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(widen(o.name).c_str()));
    for (const auto& o : legacyVptPresets()) SendMessageW(vpt_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(widen(o.name).c_str()));
    for (const auto& o : legacySoundPositions()) SendMessageW(soundPos_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(widen(o.name).c_str()));

    for (HWND c : {device_, eqPreset_, apo_, vpt_, soundPos_}) { allowDarkControls(c); SetWindowTheme(c, L"DarkMode_CFD", nullptr); }
    allowDarkControls(sources_);
    SetWindowTheme(sources_, L"DarkMode_Explorer", nullptr);
    ListView_SetExtendedListViewStyle(sources_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    ListView_SetBkColor(sources_, kField);
    ListView_SetTextBkColor(sources_, kField);
    ListView_SetTextColor(sources_, kText);
    const wchar_t* columns[] = {L"Source", L"Connection", L"Playback", L"Kind"};
    const int widths[] = {220, 130, 110, 120};
    for (int i = 0; i < 4; ++i) {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH;
        col.pszText = const_cast<wchar_t*>(columns[i]);
        col.cx = px(widths[i]);
        ListView_InsertColumn(sources_, i, &col);
    }
    SendMessageW(ambient_, TBM_SETRANGE, TRUE, MAKELPARAM(1, 20));
    for (auto* s : eqBands_) SendMessageW(s, TBM_SETRANGE, TRUE, MAKELPARAM(0, 20));
    SendMessageW(clearBass_, TBM_SETRANGE, TRUE, MAKELPARAM(0, 20));
}

void HeadphonesWindow::layout() {
    RECT client;
    GetClientRect(hwnd, &client);
    const int navW = px(184);
    const int pad = px(20);
    const int x0 = navW + pad;
    const int contentW = std::max(px(420), static_cast<int>(client.right) - x0 - pad);
    const int top = px(76);
    const int rowH = px(32);
    const int statusH = px(40);
    statusRect_ = {navW, client.bottom - statusH, client.right, client.bottom};

    for (int i = 0; i < pageCount; ++i)
        MoveWindow(nav_[static_cast<std::size_t>(i)], px(12), px(76) + i * px(44), navW - px(24), px(38), FALSE);

    for (auto& c : cards_) c.clear();
    auto card = [&](Page p, int x, int y, int w, int h, const wchar_t* t) {
        cards_[static_cast<std::size_t>(p)].push_back(Card{{x, y, x + w, y + h}, t});
        return RECT{x + px(18), y + px(44), x + w - px(18), y + h - px(16)};
    };
    auto place = [&](HWND h, int x, int y, int w, int hgt) { MoveWindow(h, x, y, w, hgt, FALSE); };

    // Overview
    {
        RECT in = card(pageOverview, x0, top, contentW, px(150), L"HEADSET");
        const int btnW = px(118);
        const int comboW = std::max(px(200), static_cast<int>(in.right - in.left) - 2 * btnW - px(20));
        place(device_, in.left, in.top, comboW, px(300));
        place(refreshDevices_, in.left + comboW + px(10), in.top, btnW, rowH);
        place(connect_, in.left + comboW + btnW + px(20), in.top, btnW, rowH);
        place(autoReconnect_, in.left, in.top + px(42), std::min(px(420), static_cast<int>(in.right - in.left)), rowH);
        const int half = (contentW - px(16)) * 2 / 5;
        const int y2 = top + px(166);
        const int h2 = std::max(px(300), static_cast<int>(statusRect_.top) - y2 - px(16));
        card(pageOverview, x0, y2, half, h2, L"BATTERY");
        RECT det = card(pageOverview, x0 + half + px(16), y2, contentW - half - px(16), h2, L"DETAILS");
        place(showIdsToggle_, det.left, det.bottom - rowH * 2 - px(8), det.right - det.left, rowH);
        const int bw = (det.right - det.left - px(10)) / 2;
        place(copyDiag_, det.left, det.bottom - rowH, bw, rowH);
        place(refreshSettings_, det.left + bw + px(10), det.bottom - rowH, bw, rowH);
    }
    // Sound
    {
        RECT in = card(pageSound, x0, top, contentW, px(232), L"NOISE CONTROL");
        const int segW = (in.right - in.left) / 3;
        for (int i = 0; i < 3; ++i) place(noiseSeg_[i], in.left + i * segW, in.top, segW - (i < 2 ? px(2) : 0), px(36));
        place(ambient_, in.left, in.top + px(78), in.right - in.left - px(60), px(30));
        place(voice_, in.left, in.top + px(124), std::min(px(360), static_cast<int>(in.right - in.left)), rowH);
        RECT d = card(pageSound, x0, top + px(248), contentW, px(118), L"AUDIO ENHANCEMENT");
        place(dsee_, d.left, d.top, std::min(px(360), static_cast<int>(d.right - d.left)), rowH);
    }
    // Equalizer
    {
        RECT in = card(pageEq, x0, top, contentW, px(96), L"PRESET");
        place(eqPreset_, in.left, in.top, px(260), px(320));
        place(eqUndo_, in.left + px(272), in.top, px(90), rowH);
        place(eqFlat_, in.left + px(372), in.top, px(90), rowH);
        const int y2 = top + px(112);
        const int h2 = std::max(px(360), static_cast<int>(statusRect_.top) - y2 - px(16));
        RECT c = card(pageEq, x0, y2, contentW, h2, L"CURVE");
        curveRect_ = {c.left, c.top, c.right, c.top + px(110)};
        eqBandArea_ = {c.left, curveRect_.bottom + px(28), c.right, c.bottom - px(22)};
        const int count = snap_.state.eq && snap_.state.eq->layout == EqLayout::tenBand ? 10 : 5;
        const bool bass = snap_.state.eq && snap_.state.eq->layout == EqLayout::fiveBandClearBass;
        const int columns = count + (bass ? 1 : 0);
        const int colW = (eqBandArea_.right - eqBandArea_.left) / std::max(1, columns);
        const int sliderW = px(34);
        for (int i = 0; i < 10; ++i)
            place(eqBands_[i], eqBandArea_.left + i * colW + (colW - sliderW) / 2, eqBandArea_.top, sliderW, eqBandArea_.bottom - eqBandArea_.top);
        place(clearBass_, eqBandArea_.left + count * colW + (colW - sliderW) / 2, eqBandArea_.top, sliderW, eqBandArea_.bottom - eqBandArea_.top);
    }
    // Settings
    {
        RECT p = card(pageSettings, x0, top, contentW, px(104), L"POWER");
        place(apo_, p.left + px(170), p.top, px(240), px(320));
        RECT v = card(pageSettings, x0, top + px(120), contentW, px(236), L"VOICE AND VOLUME");
        const int w = std::min(px(520), static_cast<int>(v.right - v.left));
        place(s2c_, v.left, v.top, w, rowH);
        place(adaptive_, v.left, v.top + px(42), w, rowH);
        place(s2cOnConnect_, v.left, v.top + px(104), w, rowH);
    }
    // Sources
    {
        RECT t = card(pageSources, x0, top, contentW, px(104), L"MULTIPOINT");
        place(twoDevice_, t.left, t.top, std::min(px(420), static_cast<int>(t.right - t.left)), rowH);
        const int y2 = top + px(120);
        const int h2 = std::max(px(330), static_cast<int>(statusRect_.top) - y2 - px(16));
        RECT s = card(pageSources, x0, y2, contentW, h2, L"SOURCES");
        const int buttonsH = rowH * 2 + px(10);
        place(sources_, s.left, s.top + px(26), s.right - s.left, s.bottom - s.top - buttonsH - px(38));
        sourcesHeaderY_ = s.top;
        const int bw = (s.right - s.left - px(30)) / 4;
        const int by = s.bottom - buttonsH;
        place(switch_, s.left, by, bw, rowH);
        place(switchHere_, s.left + (bw + px(10)), by, bw, rowH);
        place(switchPin_, s.left + 2 * (bw + px(10)), by, bw, rowH);
        place(pin_, s.left + 3 * (bw + px(10)), by, bw, rowH);
        place(release_, s.left, by + rowH + px(10), bw, rowH);
        place(sourcesRefresh_, s.left + (bw + px(10)), by + rowH + px(10), bw, rowH);
        place(copyDiag2_, s.left + 2 * (bw + px(10)), by + rowH + px(10), 2 * bw + px(10), rowH);
        ListView_SetColumnWidth(sources_, 0, std::max(px(140), static_cast<int>(s.right - s.left) - px(380)));
    }
    // Legacy
    {
        RECT l = card(pageLegacy, x0, top, contentW, px(230), L"VIRTUAL SURROUND (V1 HEADSETS)");
        place(vpt_, l.left + px(170), l.top, px(240), px(320));
        place(soundPos_, l.left + px(170), l.top + px(46), px(240), px(320));
    }
    InvalidateRect(hwnd, nullptr, FALSE);
}

void HeadphonesWindow::showPage(Page page) {
    page_ = page;
    updateVisibility();
    for (auto h : nav_) InvalidateRect(h, nullptr, FALSE);
    InvalidateRect(hwnd, nullptr, FALSE);
}

void HeadphonesWindow::updateVisibility() {
    const auto& c = snap_.caps;
    const bool up = snap_.link == LinkState::connected;
    const bool eqTen = c.eqTenBand;
    auto shown = [&](HWND h) -> bool {
        const int id = GetDlgCtrlID(h);
        switch (id) {
        case idAmbientLevel: case idVoiceFocus: return up && c.noise && snap_.state.noise && snap_.state.noise->mode == NoiseMode::ambient;
        case idNoiseNc: case idNoiseAmbient: case idNoiseOff: return up && c.noise;
        case idDsee: return up && c.dsee;
        case idEqPreset: case idEqUndo: case idEqFlat: return up && c.eq;
        case idClearBass: return up && c.eq && !eqTen;
        case idApo: return up && c.autoPowerOff;
        case idSpeakToChat: return up && c.speakToChat;
        case idS2cOnConnect: return c.speakToChat || snap_.speakToChatOffOnConnect;
        case idAdaptive: return up && c.adaptiveVolume;
        case idTwoDevice: return up && c.twoDeviceSetting;
        case idSources: case idSourcesRefresh: case idCopyDiag2: return up && snap_.generation == Generation::v2;
        case idSwitch: case idSwitchHere: case idSwitchPin: return up && c.sourceSwitch;
        case idPin: case idRelease: return up && c.pinState;
        case idVpt: return up && c.legacyVpt;
        case idSoundPosition: return up && c.legacySoundPosition;
        case idRefreshSettings: return up;
        default:
            if (id >= idEqBand0 && id < idEqBand0 + 10) return up && c.eq && (id - idEqBand0) < (eqTen ? 10 : 5);
            return true;
        }
    };
    for (int p = 0; p < pageCount; ++p)
        for (HWND h : pageControls_[static_cast<std::size_t>(p)])
            ShowWindow(h, (p == page_ && shown(h)) ? SW_SHOWNA : SW_HIDE);
    const bool busy = snap_.link == LinkState::connecting || snap_.link == LinkState::probing;
    SetWindowTextW(connect_, up || busy ? L"Disconnect" : L"Connect");
    EnableWindow(connect_, TRUE);
}

bool HeadphonesWindow::toggleState(int id) const {
    if (auto it = optimistic_.find(id); it != optimistic_.end()) return it->second;
    if (auto it = toggles_.find(id); it != toggles_.end()) return it->second;
    return false;
}

std::wstring HeadphonesWindow::sourceLabel(const Source& s, int index) const {
    const bool local = snap_.adapter.present && sameAddress(s.address, snap_.adapter.address);
    if (showIds_) {
        std::wstring label = s.name.empty() ? widen(s.address) : widen(s.name) + L"  (" + widen(s.address) + L")";
        return local ? label + L"  - this PC" : label;
    }
    return local ? L"This PC" : L"Source " + std::to_wstring(index);
}

std::string HeadphonesWindow::selectedSourceAddress() const {
    const int sel = ListView_GetNextItem(sources_, -1, LVNI_SELECTED);
    if (sel < 0 || sel >= static_cast<int>(sourceAddresses_.size())) return {};
    return sourceAddresses_[static_cast<std::size_t>(sel)];
}

void HeadphonesWindow::applySnapshot() {
    const auto previousLayout = snap_.state.eq ? std::optional<EqLayout>(snap_.state.eq->layout) : std::nullopt;
    snap_ = ctl().snapshot();
    const auto& st = snap_.state;
    if (snap_.outcome != Outcome::pending) optimistic_.clear();

    // Device list: keep the selection on the same address.
    std::string selected = deviceAddresses_.empty() ? std::string() : [&] {
        const int i = static_cast<int>(SendMessageW(device_, CB_GETCURSEL, 0, 0));
        return (i >= 0 && i < static_cast<int>(deviceAddresses_.size())) ? deviceAddresses_[static_cast<std::size_t>(i)] : std::string();
    }();
    if (!snap_.address.empty() && snap_.link != LinkState::idle) selected = snap_.address;
    if (selected.empty()) selected = snap_.lastAddress;
    std::vector<std::string> addresses;
    for (const auto& p : snap_.paired) addresses.push_back(p.address);
    if (addresses != deviceAddresses_) {
        SendMessageW(device_, CB_RESETCONTENT, 0, 0);
        for (const auto& p : snap_.paired) {
            std::wstring label = widen(p.name.empty() ? p.address : p.name);
            if (p.connected) label += L"  • connected";
            SendMessageW(device_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        deviceAddresses_ = addresses;
    }
    for (std::size_t i = 0; i < deviceAddresses_.size(); ++i)
        if (sameAddress(deviceAddresses_[i], selected)) SendMessageW(device_, CB_SETCURSEL, i, 0);
    if (SendMessageW(device_, CB_GETCURSEL, 0, 0) < 0 && !deviceAddresses_.empty()) SendMessageW(device_, CB_SETCURSEL, 0, 0);

    toggles_[idAutoReconnect] = snap_.autoReconnect;
    toggles_[idShowIds] = showIds_;
    toggles_[idVoiceFocus] = st.noise && st.noise->voiceFocus;
    toggles_[idDsee] = st.dsee.value_or(false);
    toggles_[idSpeakToChat] = st.speakToChat.value_or(false);
    toggles_[idAdaptive] = st.adaptiveVolume.value_or(false);
    toggles_[idS2cOnConnect] = snap_.speakToChatOffOnConnect;
    toggles_[idTwoDevice] = st.multipoint.twoDeviceEnabled.value_or(false);

    const int ambientMax = std::max(1, snap_.ambientMax);
    SendMessageW(ambient_, TBM_SETRANGE, TRUE, MAKELPARAM(1, ambientMax));
    if (st.noise && !editing(ambientEditUntil_)) {
        ambientDraft_ = std::clamp(st.noise->ambientLevel, 1, ambientMax);
        SendMessageW(ambient_, TBM_SETPOS, TRUE, ambientDraft_);
    }

    // Equalizer presets: only those not rejected by this headset, plus the current one.
    if (st.eq) {
        std::vector<std::uint8_t> ids;
        for (const auto& p : knownEqPresets()) {
            const bool rejected = std::find(snap_.rejectedPresets.begin(), snap_.rejectedPresets.end(), p.id) != snap_.rejectedPresets.end();
            const bool custom = p.id == 0xa1 || p.id == 0xa2;
            if ((!rejected && !custom) || p.id == st.eq->preset) ids.push_back(p.id);
        }
        if (std::find(ids.begin(), ids.end(), st.eq->preset) == ids.end()) ids.push_back(st.eq->preset);
        if (ids != presetIds_) {
            SendMessageW(eqPreset_, CB_RESETCONTENT, 0, 0);
            for (auto id : ids) SendMessageW(eqPreset_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(widen(eqPresetName(id)).c_str()));
            presetIds_ = ids;
        }
        for (std::size_t i = 0; i < presetIds_.size(); ++i)
            if (presetIds_[i] == st.eq->preset) SendMessageW(eqPreset_, CB_SETCURSEL, i, 0);
        const auto layoutNow = st.eq->layout;
        const int lo = eqBandMin(layoutNow), hi = eqBandMax(layoutNow);
        for (auto* s : eqBands_) SendMessageW(s, TBM_SETRANGE, TRUE, MAKELPARAM(0, hi - lo));
        if (!editing(eqEditUntil_)) {
            const std::size_t count = layoutNow == EqLayout::tenBand ? 10 : 5;
            eqDraft_.assign(count, eqBandNeutral(layoutNow));
            if (st.eq->bandsKnown)
                for (std::size_t i = 0; i < count && i < st.eq->bands.size(); ++i) eqDraft_[i] = st.eq->bands[i];
            clearBassDraft_ = st.eq->clearBass.value_or(0);
            for (std::size_t i = 0; i < count; ++i) SendMessageW(eqBands_[i], TBM_SETPOS, TRUE, hi - eqDraft_[i]);
            SendMessageW(clearBass_, TBM_SETPOS, TRUE, 10 - clearBassDraft_);
        }
        if (previousLayout != layoutNow) layout();
    }
    if (st.autoPowerOff) SendMessageW(apo_, CB_SETCURSEL, static_cast<WPARAM>(*st.autoPowerOff), 0);
    auto selectLegacy = [](HWND combo, std::span<const LegacyOption> options, std::optional<int> value) {
        if (!value) return;
        for (std::size_t i = 0; i < options.size(); ++i) if (options[i].value == *value) SendMessageW(combo, CB_SETCURSEL, i, 0);
    };
    selectLegacy(vpt_, legacyVptPresets(), st.legacy.vpt);
    selectLegacy(soundPos_, legacySoundPositions(), st.legacy.soundPosition);

    // Sources
    const std::string keepSelection = selectedSourceAddress();
    ListView_DeleteAllItems(sources_);
    sourceAddresses_.clear();
    if (st.multipoint.sources) {
        int index = 0;
        for (const auto& s : *st.multipoint.sources) {
            ++index;
            const auto label = sourceLabel(s, index);
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = index - 1;
            item.pszText = const_cast<wchar_t*>(label.c_str());
            const int row = ListView_InsertItem(sources_, &item);
            std::wstring conn = s.slot ? L"Connected" : L"Paired";
            std::wstring play = s.playing ? (st.multipoint.pinned == true ? L"Playing, pinned" : L"Playing") : L"";
            const int major = s.classOfDevice >= 0 && s.classOfDevice != 0xffffff ? (s.classOfDevice >> 8) & 0x1f : -1;
            std::wstring kind = major == 1 ? L"Computer" : major == 2 ? L"Phone" : major == 4 ? L"Audio" : L"Device";
            ListView_SetItemText(sources_, row, 1, conn.data());
            ListView_SetItemText(sources_, row, 2, play.data());
            ListView_SetItemText(sources_, row, 3, kind.data());
            sourceAddresses_.push_back(s.address);
            if (!keepSelection.empty() && sameAddress(keepSelection, s.address))
                ListView_SetItemState(sources_, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        }
    }

    updateVisibility();
    for (int p = 0; p < pageCount; ++p)
        for (HWND h : pageControls_[static_cast<std::size_t>(p)]) InvalidateRect(h, nullptr, FALSE);
    InvalidateRect(hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------- drawing --
void HeadphonesWindow::paintCard(HDC dc, const Card& c) {
    fillRound(dc, c.rc, px(14), kPanel, kBorder);
    RECT t{c.rc.left + px(18), c.rc.top + px(16), c.rc.right - px(18), c.rc.top + px(36)};
    text(dc, c.title, t, section_, kMuted);
}

void HeadphonesWindow::paintNotAvailable(HDC dc, const RECT& r, const wchar_t* message) {
    text(dc, message, r, font_, kMuted, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
}

void HeadphonesWindow::paintKeyValue(HDC dc, int x, int& y, int width, const std::wstring& key, const std::wstring& value) {
    const int keyW = px(132);
    text(dc, key, RECT{x, y, x + keyW, y + px(22)}, small_, kMuted);
    RECT v{x + keyW, y, x + width, y + px(44)};
    RECT measure = v;
    auto old = SelectObject(dc, font_);
    DrawTextW(dc, value.c_str(), -1, &measure, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    const int h = std::min(static_cast<int>(measure.bottom - measure.top), px(40));
    v.bottom = v.top + std::max(h, px(20));
    text(dc, value, v, font_, kText, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);
    y += std::max(h, px(20)) + px(7);
}

void HeadphonesWindow::paintBatteryCell(HDC dc, RECT r, const wchar_t* label, const BatteryCell& cell, bool showUnsupported) {
    text(dc, label, RECT{r.left, r.top, r.right, r.top + px(20)}, small_, kMuted);
    std::wstring big = L"--";
    std::wstring status;
    COLORREF barColor = kAccent;
    int fill = 0;
    const bool stale = cell.status == CellStatus::valid && snap_.nowMs > cell.updatedMs + 120000;
    switch (cell.status) {
    case CellStatus::valid:
        big = std::to_wstring(cell.level) + L"%";
        fill = cell.level;
        if (cell.level <= 20) barColor = kWarn;
        status = cell.charging ? L"Charging" : L"On battery";
        if (stale) { status = L"Stale - last read " + std::to_wstring((snap_.nowMs - cell.updatedMs) / 60000) + L" min ago"; barColor = kMuted; }
        break;
    case CellStatus::notReporting: status = L"Not reporting (docked, closed or off)"; break;
    case CellStatus::unknown: status = L"Waiting for a reading"; break;
    default:
        if (!showUnsupported) return;
        status = L"Not reported by this headset";
        break;
    }
    text(dc, big, RECT{r.left, r.top + px(18), r.right, r.top + px(56)}, big_, cell.status == CellStatus::valid ? kText : kMuted);
    RECT bar{r.left, r.top + px(60), r.right, r.top + px(68)};
    fillRound(dc, bar, px(8), kField, kField);
    if (fill > 0) {
        RECT f = bar;
        f.right = f.left + std::max(px(8), static_cast<int>((bar.right - bar.left) * fill / 100));
        fillRound(dc, f, px(8), barColor, barColor);
    }
    text(dc, status, RECT{r.left, r.top + px(74), r.right, r.top + px(94)}, small_, stale ? kWarn : kMuted);
}

void HeadphonesWindow::paintOverview(HDC dc) {
    const auto& cards = cards_[pageOverview];
    const auto& head = cards[0].rc;
    // Link status pill in the headset card title row.
    std::wstring status = widen(linkStateName(snap_.link));
    COLORREF dot = snap_.link == LinkState::connected ? kAccent : (snap_.link == LinkState::failed ? kError : kMuted);
    if (snap_.link == LinkState::connecting || snap_.link == LinkState::probing) dot = kWarn;
    if (snap_.link == LinkState::connected) status += L" · control protocol " + widen(generationName(snap_.generation));
    RECT sr{head.left + px(120), head.top + px(14), head.right - px(18), head.top + px(36)};
    text(dc, status, sr, small_, kText, DT_RIGHT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
    SIZE ext{};
    auto old = SelectObject(dc, small_);
    GetTextExtentPoint32W(dc, status.c_str(), static_cast<int>(status.size()), &ext);
    SelectObject(dc, old);
    RECT dotR{sr.right - ext.cx - px(16), sr.top + px(5), sr.right - ext.cx - px(6), sr.top + px(15)};
    HBRUSH dotBrush = CreateSolidBrush(dot);
    auto ob = SelectObject(dc, dotBrush);
    auto op = SelectObject(dc, GetStockObject(NULL_PEN));
    Ellipse(dc, dotR.left, dotR.top, dotR.right, dotR.bottom);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(dotBrush);
    if (snap_.paired.empty()) {
        text(dc, L"No paired Bluetooth headsets found. Pair the headset in Windows Settings, then press Refresh list.",
             RECT{head.left + px(18), head.top + px(122), head.right - px(18), head.top + px(142)}, small_, kMuted);
    } else {
        text(dc, L"Head tracking uses its own connection and keeps running whatever happens here.",
             RECT{head.left + px(18), head.top + px(122), head.right - px(18), head.top + px(142)}, small_, kMuted);
    }

    // Battery
    const auto& bc = cards[1].rc;
    RECT in{bc.left + px(18), bc.top + px(48), bc.right - px(18), bc.bottom - px(16)};
    const auto& b = snap_.state.battery;
    if (snap_.link != LinkState::connected) {
        paintNotAvailable(dc, in, L"Connect a headset to read its battery.");
    } else if (!snap_.caps.battery) {
        paintNotAvailable(dc, in, L"This headset did not report a battery level.");
    } else if (b.dual) {
        const int h = px(104);
        paintBatteryCell(dc, RECT{in.left, in.top, in.right, in.top + h}, L"LEFT", b.left, true);
        paintBatteryCell(dc, RECT{in.left, in.top + h, in.right, in.top + 2 * h}, L"RIGHT", b.right, true);
        paintBatteryCell(dc, RECT{in.left, in.top + 2 * h, in.right, in.top + 3 * h}, L"CASE", b.caseCell, true);
    } else {
        paintBatteryCell(dc, RECT{in.left, in.top, in.right, in.top + px(104)}, L"HEADSET", b.overall, true);
    }

    // Details
    const auto& dc2 = cards[2].rc;
    int x = dc2.left + px(18), y = dc2.top + px(48);
    const int w = dc2.right - dc2.left - px(36);
    const auto& st = snap_.state;
    const int maxY = dc2.bottom - px(16) - px(32) * 2 - px(14);
    auto row = [&](const std::wstring& key, const std::wstring& value) {
        if (y + px(20) <= maxY) paintKeyValue(dc, x, y, w, key, value);
    };
    auto hidden = [&](const std::string& v) { return v.empty() ? std::wstring(L"-") : (showIds_ ? widen(v) : std::wstring(L"Hidden")); };
    row(L"Model", snap_.name.empty() ? L"-" : widen(snap_.name));
    std::wstring proto = L"-";
    if (snap_.generation != Generation::unknown) {
        proto = widen(generationName(snap_.generation));
        if (snap_.generation == Generation::v2) proto += st.multipoint.table2Advertised ? L", source management table" : L", no source table";
    }
    row(L"Control protocol", proto);
    std::wstring sdp = snap_.services.queried ? std::wstring(L"v1 ") + (snap_.services.v1 ? L"yes" : L"no") + L", v2 " + (snap_.services.v2 ? L"yes" : L"no")
                                              : (snap_.address.empty() ? L"-" : L"Not queried");
    row(L"Advertised services", sdp);
    row(L"Firmware", st.firmware ? widen(*st.firmware) : L"-");
    row(L"Codec", st.codec ? widen(codecName(*st.codec)) : L"-");
    row(L"Features", snap_.link == LinkState::connected ? widen(describeCapabilities(snap_.caps)) : L"-");
    row(L"Headset address", hidden(snap_.address));
    std::wstring adapter = L"-";
    if (snap_.adapter.present) {
        adapter = widen(snap_.adapter.manufacturer);
        if (showIds_) adapter += L", " + widen(snap_.adapter.name) + L", " + widen(snap_.adapter.address);
    }
    row(L"This PC's adapter", adapter);
}

void HeadphonesWindow::paintSound(HDC dc) {
    const auto& cards = cards_[pageSound];
    const auto& nc = cards[0].rc;
    RECT in{nc.left + px(18), nc.top + px(48), nc.right - px(18), nc.bottom - px(16)};
    if (snap_.link != LinkState::connected) paintNotAvailable(dc, in, L"Connect a headset to change noise control.");
    else if (!snap_.caps.noise) paintNotAvailable(dc, in, L"Noise control is not available on this headset.");
    else if (snap_.state.noise) {
        const auto& n = *snap_.state.noise;
        if (n.mode == NoiseMode::ambient) {
            text(dc, L"Ambient level", RECT{in.left, in.top + px(54), in.right, in.top + px(74)}, small_, kMuted);
            text(dc, std::to_wstring(ambientDraft_) + L" / " + std::to_wstring(snap_.ambientMax),
                 RECT{in.right - px(56), in.top + px(82), in.right, in.top + px(104)}, font_, kText, DT_RIGHT | DT_TOP | DT_SINGLELINE);
        } else {
            const wchar_t* hint = n.mode == NoiseMode::noiseCancelling ? L"Noise cancelling is on. Choose Ambient sound to adjust the level or focus on voices."
                                                                       : L"Noise control is off.";
            text(dc, hint, RECT{in.left, in.top + px(58), in.right, in.top + px(100)}, small_, kMuted, DT_LEFT | DT_TOP | DT_WORDBREAK);
        }
    }
    const auto& ds = cards[1].rc;
    RECT din{ds.left + px(18), ds.top + px(48), ds.right - px(18), ds.bottom - px(12)};
    if (snap_.link != LinkState::connected) paintNotAvailable(dc, din, L"Connect a headset to see DSEE.");
    else if (!snap_.caps.dsee) paintNotAvailable(dc, din, L"DSEE: unavailable on this headset.");
    else {
        std::wstring s = L"DSEE is ";
        s += snap_.state.dsee.value_or(false) ? L"on" : L"off";
        s += L". Rechecked automatically when the codec changes";
        if (snap_.state.codec) s += std::wstring(L" (now ") + widen(codecName(*snap_.state.codec)) + L")";
        s += L".";
        text(dc, s, RECT{din.left, din.top + px(40), din.right, din.bottom}, small_, kMuted, DT_LEFT | DT_TOP | DT_WORDBREAK);
    }
}

void HeadphonesWindow::paintEq(HDC dc) {
    const auto& cards = cards_[pageEq];
    const auto& pc = cards[0].rc;
    RECT pin{pc.left + px(18), pc.top + px(48), pc.right - px(18), pc.bottom - px(12)};
    if (snap_.link != LinkState::connected || !snap_.caps.eq || !snap_.state.eq) {
        paintNotAvailable(dc, pin, snap_.link != LinkState::connected ? L"Connect a headset to use the equalizer."
                                                                       : L"The equalizer is not available on this headset.");
        return;
    }
    const auto& eq = *snap_.state.eq;
    if (snap_.eqUndo)
        text(dc, L"Undo restores " + widen(eqPresetName(snap_.eqUndo->preset)), RECT{pin.left + px(476), pin.top + px(6), pin.right, pin.top + px(28)}, small_, kMuted);

    // Curve
    const RECT cr = curveRect_;
    fillRound(dc, cr, px(10), kField, kField);
    const int lo = eqBandMin(eq.layout), hi = eqBandMax(eq.layout), mid = eqBandNeutral(eq.layout);
    const auto freqs = eqBandFrequencies(eq.layout);
    const int count = static_cast<int>(std::min(freqs.size(), eqDraft_.size()));
    auto yFor = [&](int v) { return cr.bottom - px(12) - static_cast<int>((v - lo) * (cr.bottom - cr.top - px(24)) / std::max(1, hi - lo)); };
    HPEN grid = CreatePen(PS_SOLID, 1, kBorder);
    auto op = SelectObject(dc, grid);
    MoveToEx(dc, cr.left + px(8), yFor(mid), nullptr);
    LineTo(dc, cr.right - px(8), yFor(mid));
    SelectObject(dc, op);
    DeleteObject(grid);
    if (count > 0 && (eq.bandsKnown || editing(eqEditUntil_))) {
        const double lmin = std::log10(static_cast<double>(freqs.front())), lmax = std::log10(static_cast<double>(freqs.back()));
        std::vector<POINT> pts;
        for (int i = 0; i < count; ++i) {
            const double t = (std::log10(static_cast<double>(freqs[static_cast<std::size_t>(i)])) - lmin) / std::max(1e-9, lmax - lmin);
            pts.push_back(POINT{cr.left + px(24) + static_cast<int>(t * (cr.right - cr.left - px(48))), yFor(eqDraft_[static_cast<std::size_t>(i)])});
        }
        HPEN pen = CreatePen(PS_SOLID, px(3), kAccent);
        op = SelectObject(dc, pen);
        // Smooth with a Catmull-Rom style Bezier through the points.
        std::vector<POINT> bez{pts.front()};
        for (std::size_t i = 0; i + 1 < pts.size(); ++i) {
            const POINT p0 = i ? pts[i - 1] : pts[i], p1 = pts[i], p2 = pts[i + 1], p3 = i + 2 < pts.size() ? pts[i + 2] : pts[i + 1];
            bez.push_back(POINT{p1.x + (p2.x - p0.x) / 6, p1.y + (p2.y - p0.y) / 6});
            bez.push_back(POINT{p2.x - (p3.x - p1.x) / 6, p2.y - (p3.y - p1.y) / 6});
            bez.push_back(p2);
        }
        PolyBezier(dc, bez.data(), static_cast<DWORD>(bez.size()));
        SelectObject(dc, op);
        DeleteObject(pen);
        HBRUSH dotB = CreateSolidBrush(kAccent);
        auto ob = SelectObject(dc, dotB);
        op = SelectObject(dc, GetStockObject(NULL_PEN));
        for (const auto& p : pts) Ellipse(dc, p.x - px(4), p.y - px(4), p.x + px(4), p.y + px(4));
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(dotB);
    } else {
        text(dc, L"The curve appears once the headset reports its band values.", cr, small_, kMuted, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    // Band labels and values
    const bool bass = eq.layout == EqLayout::fiveBandClearBass;
    const int columns = count + (bass ? 1 : 0);
    const int colW = (eqBandArea_.right - eqBandArea_.left) / std::max(1, columns);
    for (int i = 0; i < columns; ++i) {
        const int cx = eqBandArea_.left + i * colW;
        std::wstring value, label;
        if (i < count) {
            const int v = eqDraft_[static_cast<std::size_t>(i)];
            value = eq.layout == EqLayout::tenBand ? signedValue(v - mid) : signedValue(v);
            label = hz(freqs[static_cast<std::size_t>(i)]) + L"Hz";
        } else {
            value = signedValue(clearBassDraft_);
            label = L"Clear Bass";
        }
        text(dc, value, RECT{cx, eqBandArea_.top - px(24), cx + colW, eqBandArea_.top - px(4)}, small_, kText, DT_CENTER | DT_SINGLELINE);
        text(dc, label, RECT{cx, eqBandArea_.bottom + px(2), cx + colW, eqBandArea_.bottom + px(20)}, small_, kMuted, DT_CENTER | DT_SINGLELINE);
    }
    const std::wstring limits = eq.layout == EqLayout::tenBand ? L"Ten bands, -6 to +6 steps" : L"Five bands and Clear Bass, -10 to +10 steps";
    text(dc, limits, RECT{cards[1].rc.left + px(120), cards[1].rc.top + px(16), cards[1].rc.right - px(18), cards[1].rc.top + px(36)}, small_, kMuted, DT_RIGHT | DT_SINGLELINE);
}

void HeadphonesWindow::paintSettings(HDC dc) {
    const auto& cards = cards_[pageSettings];
    const auto& p = cards[0].rc;
    RECT pin{p.left + px(18), p.top + px(48), p.right - px(18), p.bottom - px(12)};
    if (snap_.link != LinkState::connected) paintNotAvailable(dc, pin, L"Connect a headset to change its settings.");
    else if (!snap_.caps.autoPowerOff) paintNotAvailable(dc, pin, L"Automatic power-off is not adjustable on this headset.");
    else {
        text(dc, L"Automatic power-off", RECT{pin.left, pin.top + px(5), pin.left + px(166), pin.top + px(26)}, font_, kText);
        if (snap_.state.autoPowerOff == -1 && snap_.state.autoPowerOffRaw)
            text(dc, L"The headset reports an option this app does not list.", RECT{pin.left + px(420), pin.top + px(5), pin.right, pin.top + px(26)}, small_, kWarn);
    }
    const auto& v = cards[1].rc;
    RECT vin{v.left + px(18), v.top + px(48), v.right - px(18), v.bottom - px(12)};
    if (snap_.link != LinkState::connected) { paintNotAvailable(dc, vin, L"Connect a headset to change voice and volume settings."); return; }
    if (!snap_.caps.speakToChat && !snap_.caps.adaptiveVolume)
        paintNotAvailable(dc, RECT{vin.left, vin.top, vin.right, vin.top + px(40)}, L"Speak-to-Chat and adaptive volume are not available on this headset.");
    if (snap_.caps.speakToChat || snap_.speakToChatOffOnConnect)
        text(dc, L"Off by default. When on, only this headset's Speak-to-Chat is switched off as it connects. It never changes anything else.",
             RECT{vin.left, vin.top + px(140), vin.right, vin.bottom}, small_, kMuted, DT_LEFT | DT_TOP | DT_WORDBREAK);
}

void HeadphonesWindow::paintSources(HDC dc) {
    const auto& cards = cards_[pageSources];
    const auto& t = cards[0].rc;
    RECT tin{t.left + px(18), t.top + px(48), t.right - px(18), t.bottom - px(12)};
    if (snap_.link != LinkState::connected) paintNotAvailable(dc, tin, L"Connect a headset to manage its sources.");
    else if (!snap_.caps.twoDeviceSetting) paintNotAvailable(dc, tin, L"This headset does not report a two-device setting.");
    else text(dc, L"Changing this asks for confirmation; the headset may drop its connections briefly.",
              RECT{tin.left + px(440), tin.top + px(6), tin.right, tin.bottom}, small_, kMuted, DT_LEFT | DT_TOP | DT_WORDBREAK);
    const auto& s = cards[1].rc;
    RECT sin{s.left + px(170), s.top + px(16), s.right - px(18), s.top + px(36)};
    if (snap_.link != LinkState::connected) return;
    if (snap_.generation != Generation::v2) { paintNotAvailable(dc, sin, L"Source management needs a v2 headset."); return; }
    const auto& mp = snap_.state.multipoint;
    std::wstring line;
    if (!mp.table2Advertised) line = L"This headset does not advertise source management.";
    else if (!mp.sources) line = L"The source list has not been reported yet.";
    else {
        line = std::to_wstring(mp.sources->size()) + L" source(s). Playback ";
        line += mp.pinned ? (*mp.pinned ? L"is pinned to its current source." : L"switches freely.") : L"pin state unknown.";
        if (!snap_.adapter.present) line += L" This PC's adapter address is unknown.";
    }
    text(dc, line, sin, small_, kMuted, DT_RIGHT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (!IsWindowVisible(sources_)) return;
    RECT lr;
    GetWindowRect(sources_, &lr);
    MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&lr), 2);
    static const wchar_t* heads[] = {L"SOURCE", L"CONNECTION", L"PLAYBACK", L"KIND"};
    int cx = lr.left + px(6);
    for (int i = 0; i < 4; ++i) {
        const int w = ListView_GetColumnWidth(sources_, i);
        text(dc, heads[i], RECT{cx, sourcesHeaderY_, cx + w, sourcesHeaderY_ + px(20)}, section_, kMuted);
        cx += w;
    }
}

void HeadphonesWindow::paintLegacy(HDC dc) {
    const auto& l = cards_[pageLegacy][0].rc;
    RECT in{l.left + px(18), l.top + px(48), l.right - px(18), l.bottom - px(12)};
    const bool any = snap_.caps.legacyVpt || snap_.caps.legacySoundPosition;
    if (snap_.link != LinkState::connected || !any) {
        paintNotAvailable(dc, in, L"Sound position and VPT surround exist only on some older (v1) headsets, and only after the headset "
                                  L"reports them. These settings are unrelated to head tracking; a headset with these controls is "
                                  L"not implied to support motion.");
        return;
    }
    if (snap_.caps.legacyVpt) text(dc, L"Surround (VPT)", RECT{in.left, in.top + px(5), in.left + px(166), in.top + px(26)}, font_, kText);
    if (snap_.caps.legacySoundPosition) text(dc, L"Sound position", RECT{in.left, in.top + px(51), in.left + px(166), in.top + px(72)}, font_, kText);
    text(dc, L"Only one of these can be active; choosing one switches the other off. Experimental: verified only on legacy headsets. "
             L"Unrelated to head tracking.",
         RECT{in.left, in.top + px(100), in.right, in.bottom}, small_, kWarn, DT_LEFT | DT_TOP | DT_WORDBREAK);
}

void HeadphonesWindow::paint(HDC dc, const RECT& client) {
    fillRect(dc, client, kBg);
    // Sidebar
    RECT side{0, 0, px(184), client.bottom};
    fillRect(dc, side, RGB(10, 14, 21));
    text(dc, L"Headphones", RECT{px(20), px(22), px(184), px(52)}, title_, kText);
    // Page title
    static const wchar_t* titles[pageCount] = {L"Overview", L"Sound", L"Equalizer", L"Settings", L"Sources", L"Legacy surround"};
    text(dc, titles[page_], RECT{px(204), px(22), client.right - px(20), px(56)}, title_, kText);
    if (snap_.link == LinkState::connected && !snap_.name.empty())
        text(dc, widen(snap_.name), RECT{px(204), px(26), client.right - px(24), px(52)}, font_, kMuted, DT_RIGHT | DT_SINGLELINE | DT_END_ELLIPSIS);
    for (const auto& c : cards_[static_cast<std::size_t>(page_)]) paintCard(dc, c);
    switch (page_) {
    case pageOverview: paintOverview(dc); break;
    case pageSound: paintSound(dc); break;
    case pageEq: paintEq(dc); break;
    case pageSettings: paintSettings(dc); break;
    case pageSources: paintSources(dc); break;
    case pageLegacy: paintLegacy(dc); break;
    default: break;
    }
    // Status bar
    RECT st = statusRect_;
    fillRect(dc, st, RGB(16, 22, 33));
    COLORREF color = snap_.messageIsError ? kError : (snap_.outcome == Outcome::pending ? kWarn : (snap_.outcome == Outcome::confirmed ? kAccent : kMuted));
    std::wstring msg = widen(snap_.message);
    if (!snap_.action.empty() && snap_.outcome != Outcome::none) msg = widen(snap_.action) + L": " + msg;
    if (msg.empty()) msg = L"Read-only until you change a setting. Nothing is written on connect.";
    text(dc, msg, RECT{st.left + px(20), st.top, st.right - px(20), st.bottom}, small_, color, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

void HeadphonesWindow::drawItem(const DRAWITEMSTRUCT& di) {
    if (di.CtlType == ODT_COMBOBOX) { drawComboItem(di); return; }
    const int id = static_cast<int>(di.CtlID);
    const Kind kind = kinds_.count(id) ? kinds_.at(id) : Kind::secondary;
    HDC dc = di.hDC;
    RECT r = di.rcItem;
    const bool disabled = (di.itemState & ODS_DISABLED) != 0;
    const bool pressed = (di.itemState & ODS_SELECTED) != 0;
    const bool focus = (di.itemState & ODS_FOCUS) != 0;
    wchar_t label[128]{};
    GetWindowTextW(di.hwndItem, label, 128);
    const COLORREF behind = kind == Kind::nav ? RGB(10, 14, 21) : kPanel;
    fillRect(dc, r, behind);

    if (kind == Kind::nav) {
        const int page = id - idNav;
        const bool active = page == page_;
        if (active || pressed) fillRound(dc, r, px(10), kPanel, kPanel);
        if (active) {
            RECT bar{r.left, r.top + px(9), r.left + px(4), r.bottom - px(9)};
            fillRound(dc, bar, px(4), kAccent, kAccent);
        }
        static const wchar_t* glyphs[pageCount] = {L"", L"", L"", L"", L"", L""};
        text(dc, glyphs[page], RECT{r.left + px(16), r.top, r.left + px(40), r.bottom}, icons_, active ? kAccent : kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        text(dc, label, RECT{r.left + px(46), r.top, r.right - px(8), r.bottom}, font_, active ? kText : kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        if (focus) { RECT f = r; InflateRect(&f, -px(2), -px(2)); fillRound(dc, f, px(10), active ? kPanel : behind, kAccent);
            text(dc, glyphs[page], RECT{r.left + px(16), r.top, r.left + px(40), r.bottom}, icons_, active ? kAccent : kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
            text(dc, label, RECT{r.left + px(46), r.top, r.right - px(8), r.bottom}, font_, active ? kText : kMuted, DT_LEFT | DT_VCENTER | DT_SINGLELINE); }
        return;
    }
    if (kind == Kind::toggle) {
        const bool on = toggleState(id);
        const int sw = px(40), sh = px(22);
        RECT pill{r.right - sw - px(2), r.top + (r.bottom - r.top - sh) / 2, r.right - px(2), r.top + (r.bottom - r.top - sh) / 2 + sh};
        RECT labelR{r.left, r.top, pill.left - px(12), r.bottom};
        text(dc, label, labelR, font_, disabled ? kMuted : kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        const COLORREF track = on ? (disabled ? kMuted : kAccent) : kField;
        fillRound(dc, pill, sh, track, on ? track : kBorder);
        const int knob = sh - px(6);
        const int kx = on ? pill.right - knob - px(3) : pill.left + px(3);
        RECT k{kx, pill.top + px(3), kx + knob, pill.top + px(3) + knob};
        fillRound(dc, k, knob, on ? kOnAccent : kMuted, on ? kOnAccent : kMuted);
        if (optimistic_.count(id)) text(dc, L"…", RECT{pill.left - px(26), r.top, pill.left - px(6), r.bottom}, font_, kWarn, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        if (focus) {
            RECT f = pill;
            InflateRect(&f, px(3), px(3));
            HPEN pen = CreatePen(PS_SOLID, 1, kAccent);
            auto op = SelectObject(dc, pen);
            auto ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
            RoundRect(dc, f.left, f.top, f.right, f.bottom, sh + px(6), sh + px(6));
            SelectObject(dc, op);
            SelectObject(dc, ob);
            DeleteObject(pen);
        }
        return;
    }
    bool selected = false;
    if (kind == Kind::segment && snap_.state.noise) {
        const auto mode = snap_.state.noise->mode;
        selected = (id == idNoiseNc && mode == NoiseMode::noiseCancelling) || (id == idNoiseAmbient && mode == NoiseMode::ambient) ||
                   (id == idNoiseOff && mode == NoiseMode::off);
        if (auto it = optimistic_.find(id); it != optimistic_.end()) selected = it->second;
        else if (!optimistic_.empty() && (optimistic_.count(idNoiseNc) || optimistic_.count(idNoiseAmbient) || optimistic_.count(idNoiseOff)))
            selected = false;
    }
    COLORREF fill = kField, fg = kText, border = kBorder;
    if (kind == Kind::primary || selected) { fill = kAccent; fg = kOnAccent; border = kAccent; }
    if (pressed) fill = kind == Kind::primary || selected ? RGB(70, 196, 160) : kFieldHot;
    if (disabled) { fill = kField; fg = kMuted; border = kBorder; }
    fillRound(dc, r, px(10), fill, focus ? (selected || kind == Kind::primary ? kText : kAccent) : border);
    text(dc, label, r, font_, fg, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

void HeadphonesWindow::drawComboItem(const DRAWITEMSTRUCT& di) {
    HDC dc = di.hDC;
    RECT r = di.rcItem;
    const bool edit = (di.itemState & ODS_COMBOBOXEDIT) != 0;
    const bool sel = (di.itemState & ODS_SELECTED) != 0;
    fillRect(dc, r, sel && !edit ? kFieldHot : kField);
    if (di.itemID == static_cast<UINT>(-1)) return;
    wchar_t buffer[256]{};
    SendMessageW(di.hwndItem, CB_GETLBTEXT, di.itemID, reinterpret_cast<LPARAM>(buffer));
    RECT t = r;
    t.left += px(8);
    text(dc, buffer, t, font_, (di.itemState & ODS_DISABLED) ? kMuted : kText, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (sel && !edit) { RECT bar{r.left, r.top + px(4), r.left + px(3), r.bottom - px(4)}; fillRect(dc, bar, kAccent); }
}

LRESULT HeadphonesWindow::customDrawSlider(NMCUSTOMDRAW& cd) {
    switch (cd.dwDrawStage) {
    case CDDS_PREPAINT: return CDRF_NOTIFYITEMDRAW;
    case CDDS_ITEMPREPAINT: {
        HDC dc = cd.hdc;
        HWND h = cd.hdr.hwndFrom;
        const bool vertical = (GetWindowLongPtrW(h, GWL_STYLE) & TBS_VERT) != 0;
        const bool enabled = IsWindowEnabled(h) != FALSE;
        RECT thumb{};
        SendMessageW(h, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
        if (cd.dwItemSpec == TBCD_CHANNEL) {
            RECT client;
            GetClientRect(h, &client);
            fillRect(dc, client, kPanel);
            RECT ch = cd.rc;
            const int t = px(6);
            if (vertical) { const int cx = (ch.left + ch.right) / 2; ch.left = cx - t / 2; ch.right = cx + t / 2; }
            else { const int cy = (ch.top + ch.bottom) / 2; ch.top = cy - t / 2; ch.bottom = cy + t / 2; }
            fillRound(dc, ch, t, kField, kField);
            RECT f = ch;
            if (vertical) f.top = (thumb.top + thumb.bottom) / 2;
            else f.right = (thumb.left + thumb.right) / 2;
            if ((vertical && f.bottom > f.top) || (!vertical && f.right > f.left)) fillRound(dc, f, t, enabled ? kAccent : kMuted, enabled ? kAccent : kMuted);
            return CDRF_SKIPDEFAULT;
        }
        if (cd.dwItemSpec == TBCD_THUMB) {
            const int d = px(18);
            const int cx = (thumb.left + thumb.right) / 2, cy = (thumb.top + thumb.bottom) / 2;
            RECT k{cx - d / 2, cy - d / 2, cx + d / 2, cy + d / 2};
            const bool focused = GetFocus() == h;
            fillRound(dc, k, d, kText, focused ? kAccent : (enabled ? kAccent : kMuted));
            return CDRF_SKIPDEFAULT;
        }
        return CDRF_SKIPDEFAULT;
    }
    default: return CDRF_DODEFAULT;
    }
}

// ---------------------------------------------------------------- actions --
void HeadphonesWindow::sendAmbient() {
    if (!snap_.state.noise) return;
    ctl().setNoise(NoiseMode::ambient, ambientDraft_, toggleState(idVoiceFocus));
}

void HeadphonesWindow::sendEqDraft() {
    if (!snap_.state.eq) return;
    const auto layout = snap_.state.eq->layout;
    ctl().setEqBands(layout == EqLayout::tenBand ? std::nullopt : std::optional<int>(clearBassDraft_), eqDraft_);
}

void HeadphonesWindow::copyDiagnostics() {
    const auto report = widen(diagnosticsReport(ctl().snapshot()));
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    const std::size_t bytes = (report.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        if (void* p = GlobalLock(mem)) {
            memcpy(p, report.c_str(), bytes);
            GlobalUnlock(mem);
            if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
        } else {
            GlobalFree(mem);
        }
    }
    CloseClipboard();
    MessageBoxW(hwnd, L"Diagnostics copied. Headset and source names and Bluetooth addresses were left out.", L"Headphones", MB_OK | MB_ICONINFORMATION);
}

void HeadphonesWindow::onSlider(HWND control, int code) {
    const int id = GetDlgCtrlID(control);
    const int pos = static_cast<int>(SendMessageW(control, TBM_GETPOS, 0, 0));
    const bool final = code == TB_ENDTRACK || code == TB_THUMBPOSITION;
    if (id == idAmbientLevel) {
        ambientEditUntil_ = GetTickCount64() + 2500;
        ambientDraft_ = pos;
        InvalidateRect(hwnd, nullptr, FALSE);
        if (final) { KillTimer(hwnd, kTimerAmbient); sendAmbient(); }
        else SetTimer(hwnd, kTimerAmbient, 450, nullptr);
        return;
    }
    if (!snap_.state.eq) return;
    const auto layout = snap_.state.eq->layout;
    eqEditUntil_ = GetTickCount64() + 2500;
    if (id == idClearBass) clearBassDraft_ = 10 - pos;
    else if (id >= idEqBand0 && id < idEqBand0 + 10) {
        const std::size_t i = static_cast<std::size_t>(id - idEqBand0);
        if (i < eqDraft_.size()) eqDraft_[i] = eqBandMax(layout) - pos;
    }
    InvalidateRect(hwnd, nullptr, FALSE);
    // Preview locally and coalesce: only the latest values are sent.
    SetTimer(hwnd, kTimerEq, final ? 120 : 400, nullptr);
}

void HeadphonesWindow::onCommand(int id, int code, HWND control) {
    if (id >= idNav && id < idNav + static_cast<int>(pageCount)) { showPage(static_cast<Page>(id - idNav)); return; }
    if (code == CBN_SELCHANGE) {
        const int sel = static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0));
        if (sel < 0) return;
        switch (id) {
        case idEqPreset:
            if (static_cast<std::size_t>(sel) < presetIds_.size()) ctl().setEqPreset(presetIds_[static_cast<std::size_t>(sel)]);
            break;
        case idApo: ctl().setAutoPowerOff(sel); break;
        case idVpt: ctl().setLegacyVpt(legacyVptPresets()[static_cast<std::size_t>(sel)].value); break;
        case idSoundPosition: ctl().setLegacySoundPosition(legacySoundPositions()[static_cast<std::size_t>(sel)].value); break;
        default: break;
        }
        return;
    }
    if (code != BN_CLICKED) return;
    auto flip = [&](int toggleId) { const bool next = !toggleState(toggleId); optimistic_[toggleId] = next; InvalidateRect(control, nullptr, FALSE); return next; };
    switch (id) {
    case idRefreshDevices: ctl().refreshDevices(); break;
    case idConnect: {
        const bool busy = snap_.link == LinkState::connected || snap_.link == LinkState::connecting || snap_.link == LinkState::probing;
        if (busy) { ctl().disconnect(); break; }
        const int sel = static_cast<int>(SendMessageW(device_, CB_GETCURSEL, 0, 0));
        if (sel >= 0 && sel < static_cast<int>(deviceAddresses_.size())) ctl().connect(deviceAddresses_[static_cast<std::size_t>(sel)]);
        break;
    }
    case idAutoReconnect: ctl().setAutoReconnect(!snap_.autoReconnect); break;
    case idShowIds: showIds_ = !showIds_; applySnapshot(); break;
    case idCopyDiag: case idCopyDiag2: copyDiagnostics(); break;
    case idRefreshSettings: ctl().refresh(); break;
    case idNoiseNc: case idNoiseAmbient: case idNoiseOff: {
        optimistic_[idNoiseNc] = id == idNoiseNc;
        optimistic_[idNoiseAmbient] = id == idNoiseAmbient;
        optimistic_[idNoiseOff] = id == idNoiseOff;
        const auto mode = id == idNoiseNc ? NoiseMode::noiseCancelling : id == idNoiseAmbient ? NoiseMode::ambient : NoiseMode::off;
        ctl().setNoise(mode, ambientDraft_, snap_.state.noise ? snap_.state.noise->voiceFocus : false);
        for (HWND h : noiseSeg_) InvalidateRect(h, nullptr, FALSE);
        break;
    }
    case idVoiceFocus: { const bool v = flip(id); ctl().setNoise(NoiseMode::ambient, ambientDraft_, v); break; }
    case idDsee: ctl().setDsee(flip(id)); break;
    case idSpeakToChat: ctl().setSpeakToChat(flip(id)); break;
    case idAdaptive: ctl().setAdaptiveVolume(flip(id)); break;
    case idS2cOnConnect: ctl().setSpeakToChatOffOnConnect(!snap_.speakToChatOffOnConnect); break;
    case idEqUndo: ctl().undoEq(); break;
    case idEqFlat:
        if (snap_.state.eq) {
            eqDraft_.assign(eqDraft_.size(), eqBandNeutral(snap_.state.eq->layout));
            clearBassDraft_ = 0;
            eqEditUntil_ = GetTickCount64() + 2500;
            sendEqDraft();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    case idTwoDevice: {
        const bool next = !toggleState(id);
        const wchar_t* text = next
            ? L"Turn on two-device operation?\n\nThe headset may drop and re-establish its connections, interrupting audio and calls. "
              L"The app reconnects and reads the setting back afterwards."
            : L"Turn off two-device operation?\n\nThe headset may disconnect one of its sources and briefly interrupt audio. "
              L"The app reconnects and reads the setting back afterwards.";
        if (MessageBoxW(hwnd, text, L"Two-device operation", MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) == IDOK) {
            optimistic_[id] = next;
            ctl().setTwoDevice(next);
        }
        break;
    }
    case idSourcesRefresh: ctl().refreshSources(); break;
    case idSwitch: {
        const auto a = selectedSourceAddress();
        if (a.empty()) MessageBoxW(hwnd, L"Select a connected source first.", L"Sources", MB_OK | MB_ICONINFORMATION);
        else ctl().switchSource(a, false);
        break;
    }
    case idSwitchHere: case idSwitchPin:
        if (!snap_.adapter.present) MessageBoxW(hwnd, L"This PC's Bluetooth adapter address is unknown.", L"Sources", MB_OK | MB_ICONWARNING);
        else ctl().switchSource(snap_.adapter.address, id == idSwitchPin);
        break;
    case idPin: ctl().setPinned(true); break;
    case idRelease: ctl().setPinned(false); break;
    case IDCANCEL: DestroyWindow(hwnd); break;
    default: break;
    }
}

LRESULT HeadphonesWindow::handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
        COLORREF caption = kBg;
        DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &caption, sizeof(caption));
        dpi_ = GetDpiForWindow(hwnd);
        if (!dpi_) dpi_ = 96;
        bgBrush_ = CreateSolidBrush(kBg);
        panelBrush_ = CreateSolidBrush(kPanel);
        fieldBrush_ = CreateSolidBrush(kField);
        {
            RECT wr;
            GetWindowRect(hwnd, &wr);
            SetWindowPos(hwnd, nullptr, wr.left, wr.top, px(940), px(700), SWP_NOZORDER | SWP_NOACTIVATE);
        }
        rebuildFonts();
        buildControls();
        rebuildFonts();
        g_window = hwnd;
        if (!g_hook) g_hook = SetWindowsHookExW(WH_GETMESSAGE, messageHook, nullptr, GetCurrentThreadId());
        HWND self = hwnd;
        ctl().setListener([this, self] {
            if (!updatePosted_.exchange(true)) PostMessageW(self, kMsgUpdate, 0, 0);
        });
        applySnapshot();
        layout();
        showPage(pageOverview);
        SetTimer(hwnd, kTimerTick, 1000, nullptr);
        ctl().refreshDevices();
        return 0;
    }
    case kMsgUpdate:
        updatePosted_ = false;
        applySnapshot();
        return 0;
    case WM_TIMER:
        if (wp == kTimerTick) {
            snap_.nowMs = GetTickCount64();
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (wp == kTimerEq) {
            KillTimer(hwnd, kTimerEq);
            sendEqDraft();
        } else if (wp == kTimerAmbient) {
            KillTimer(hwnd, kTimerAmbient);
            sendAmbient();
        }
        return 0;
    case WM_SIZE:
        layout();
        updateVisibility();
        return 0;
    case WM_GETMINMAXINFO: {
        auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
        mm->ptMinTrackSize = POINT{px(820), px(620)};
        return 0;
    }
    case WM_DPICHANGED: {
        dpi_ = HIWORD(wp);
        rebuildFonts();
        const auto* r = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        layout();
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT client;
        GetClientRect(hwnd, &client);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, client.right, client.bottom);
        auto old = SelectObject(mem, bmp);
        paint(mem, client);
        BitBlt(dc, 0, 0, client.right, client.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DRAWITEM:
        drawItem(*reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
        return TRUE;
    case WM_MEASUREITEM: {
        auto* mi = reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
        mi->itemHeight = static_cast<UINT>(px(26));
        return TRUE;
    }
    case WM_CTLCOLORSTATIC: {
        auto dc = reinterpret_cast<HDC>(wp);
        SetBkColor(dc, kPanel);
        SetTextColor(dc, kText);
        return reinterpret_cast<LRESULT>(panelBrush_);
    }
    case WM_CTLCOLORLISTBOX: case WM_CTLCOLOREDIT: {
        auto dc = reinterpret_cast<HDC>(wp);
        SetBkColor(dc, kField);
        SetTextColor(dc, kText);
        return reinterpret_cast<LRESULT>(fieldBrush_);
    }
    case WM_NOTIFY: {
        auto* hdr = reinterpret_cast<NMHDR*>(lp);
        if (hdr->code == NM_CUSTOMDRAW) {
            wchar_t cls[32]{};
            GetClassNameW(hdr->hwndFrom, cls, 32);
            if (wcscmp(cls, TRACKBAR_CLASSW) == 0) return customDrawSlider(*reinterpret_cast<NMCUSTOMDRAW*>(lp));
        }
        if (hdr->idFrom == idSources && hdr->code == NM_DBLCLK) {
            const auto a = selectedSourceAddress();
            if (!a.empty()) ctl().switchSource(a, false);
        }
        return 0;
    }
    case WM_HSCROLL: case WM_VSCROLL:
        if (lp) onSlider(reinterpret_cast<HWND>(lp), LOWORD(wp));
        return 0;
    case WM_COMMAND:
        onCommand(LOWORD(wp), HIWORD(wp), reinterpret_cast<HWND>(lp));
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        ctl().setListener({});
        KillTimer(hwnd, kTimerTick);
        KillTimer(hwnd, kTimerEq);
        KillTimer(hwnd, kTimerAmbient);
        g_window = nullptr;
        if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = nullptr; }
        for (HFONT f : {font_, small_, title_, section_, big_, icons_}) if (f) DeleteObject(f);
        for (HBRUSH b : {bgBrush_, panelBrush_, fieldBrush_}) if (b) DeleteObject(b);
        if (HWND owner = GetWindow(hwnd, GW_OWNER)) SetActiveWindow(owner);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

} // namespace

void showHeadphones(HWND parent) {
    if (HWND existing = g_window.load()) {
        if (IsIconic(existing)) ShowWindow(existing, SW_RESTORE);
        ShowWindow(existing, SW_SHOW);
        SetForegroundWindow(existing);
        return;
    }
    INITCOMMONCONTROLSEX icc{sizeof(icc), static_cast<DWORD>(ICC_BAR_CLASSES) | static_cast<DWORD>(ICC_LISTVIEW_CLASSES) | static_cast<DWORD>(ICC_STANDARD_CLASSES)};
    InitCommonControlsEx(&icc);
    auto* window = new HeadphonesWindow();
    t_pendingWindow = window;
    window->create(parent);
    if (t_pendingWindow) { t_pendingWindow = nullptr; delete window; return; }   // creation never started
    HWND created = g_window.load();
    if (!created) return;   // creation failed after WM_NCCREATE; the window already cleaned up
    ShowWindow(created, SW_SHOW);
    UpdateWindow(created);
}

bool tileHeadphones(HWND parent) {
    showHeadphones(parent);
    HWND panel = g_window.load();
    MONITORINFO info{sizeof(info)};
    if (!panel || !GetMonitorInfoW(MonitorFromWindow(parent, MONITOR_DEFAULTTONEAREST), &info))
        return false;
    auto area = info.rcWork;
    const int width = area.right - area.left, height = area.bottom - area.top;
    const auto px = [dpi = GetDpiForWindow(parent)](int n) { return MulDiv(n, dpi, 96); };
    if (width < px(1500) || height < px(620))
        return false;
    if (IsZoomed(panel))
        ShowWindow(panel, SW_RESTORE);
    // Move to the correct monitor before applying the final size at its DPI.
    SetWindowPos(panel, nullptr, area.left, area.top, 0, 0, SWP_NOZORDER | SWP_NOSIZE);
    const int left = std::min(width - px(820), width / 2);
    SetWindowPos(parent, nullptr, area.left, area.top, left, height, SWP_NOZORDER | SWP_NOACTIVATE);
    SetWindowPos(panel, nullptr, area.left + left, area.top, width - left, height, SWP_NOZORDER);
    return true;
}

} // namespace sony

#endif // _WIN32
