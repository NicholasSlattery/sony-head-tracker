// Windows dashboard host. The embedded document never loads network content.
#include "sony_head_tracker/desktop.hpp"
#include "sony_head_tracker/drift.hpp"
#include "sony_head_tracker/bluetooth.hpp"
#include "sony_head_tracker/diagnostics.hpp"
#include "sony_head_tracker/gui.hpp"
#include "sony_head_tracker/headphones.hpp"
#include "sony_head_tracker/headphones_session.hpp"
#include "controls/commands.hpp"
#include "controls/json.hpp"
#include "sony_head_tracker/hid_backend.hpp"
#include "sony_head_tracker/logger.hpp"
#include "sony_head_tracker/orientation.hpp"
#include "sony_head_tracker/osc.hpp"
#include "sony_head_tracker/sensor_api_backend.hpp"
#include "sony_head_tracker/version.hpp"
#include <WebView2.h>
#include <wrl/event.h>
#include <xinput.h>
#include <dbt.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <shlwapi.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <deque>
#include <future>
#include <mutex>
#include <thread>
#include <sstream>
#include <format>
#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "version.lib")
#pragma comment(lib, "xinput.lib")

namespace sony::desktop {
using namespace Microsoft::WRL;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using std::wstring;
constexpr UINT trayMessage = WM_APP + 12, actionMessage = WM_APP + 13;
const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
wstring exe() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return path;
}
std::string resource(int id) {
    auto r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    return {static_cast<const char *>(LockResource(LoadResource(nullptr, r))), SizeofResource(nullptr, r)};
}
void put(const JsonObject &o, winrt::hstring k, std::wstring_view v) {
    o.SetNamedValue(k, JsonValue::CreateStringValue(winrt::hstring(v)));
}
void num(const JsonObject &o, winrt::hstring k, double v) {
    o.SetNamedValue(k, JsonValue::CreateNumberValue(std::isfinite(v) ? v : 0));
}
void flag(const JsonObject &o, winrt::hstring k, bool v) {
    o.SetNamedValue(k, JsonValue::CreateBooleanValue(v));
}
wstring str(const JsonObject &o, winrt::hstring k) { return wstring(o.GetNamedString(k, L"")); }
bool yes(const JsonObject &o, winrt::hstring k) { return o.GetNamedBoolean(k, false); }
wstring choose(HWND owner, bool save, const wchar_t *name, const wchar_t *ext) {
    wchar_t path[MAX_PATH]{};
    wcscpy_s(path, name);
    OPENFILENAMEW f{sizeof(f)};
    f.hwndOwner = owner;
    f.lpstrFile = path;
    f.nMaxFile = MAX_PATH;
    f.lpstrDefExt = ext;
    f.Flags = OFN_NOCHANGEDIR | (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return (save ? GetSaveFileNameW(&f) : GetOpenFileNameW(&f)) ? path : L"";
}
bool selfTest() {
    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET)
        return false;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int len = sizeof(addr);
    DWORD timeout = 400;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&timeout), sizeof(timeout));
    bool ok = false;
    if (!bind(sock, reinterpret_cast<sockaddr *>(&addr), len) &&
        !getsockname(sock, reinterpret_cast<sockaddr *>(&addr), &len)) {
        UdpOutput sender;
        sender.setOutputs(true, false);
        if (sender.open("127.0.0.1", ntohs(addr.sin_port))) {
            MotionSample m;
            m.euler = {25, -12, 7};
            sender.send(m);
            std::array<double, 6> p{};
            ok = recv(sock, reinterpret_cast<char *>(p.data()), sizeof(p), 0) == sizeof(p) &&
                 p == std::array<double, 6>{0, 0, 0, 25, -12, 7};
        }
    }
    closesocket(sock);
    return ok;
}
// A bounded silent stream on one explicitly matched render endpoint. No
// changes to system output selection, endpoint volume or Bluetooth pairing.
wstring wake(wstring name) {
    winrt::init_apartment();
    ComPtr<IMMDeviceEnumerator> e;
    ComPtr<IMMDeviceCollection> list;
    if (name.empty() ||
        FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e))) ||
        FAILED(e->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &list)))
        return L"No active output found. Try playing music on the headset.";
    UINT n{};
    list->GetCount(&n);
    ComPtr<IMMDevice> chosen;
    for (UINT i = 0; i < n; i++) {
        ComPtr<IMMDevice> d;
        ComPtr<IPropertyStore> props;
        PROPVARIANT label{};
        if (FAILED(list->Item(i, &d)) || FAILED(d->OpenPropertyStore(STGM_READ, &props)))
            continue;
        props->GetValue(PKEY_Device_FriendlyName, &label);
        const bool match = label.vt == VT_LPWSTR &&
                           (name == label.pwszVal || wstring(label.pwszVal).ends_with(L"(" + name + L")"));
        PropVariantClear(&label);
        if (match) {
            if (chosen)
                return L"Several outputs match. Play sound on the selected headset instead.";
            chosen = d;
        }
    }
    ComPtr<IAudioClient> client;
    ComPtr<IAudioRenderClient> render;
    if (!chosen || FAILED(chosen->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client)))
        return L"Could not match the stereo endpoint. Try playing music.";
    WAVEFORMATEX *mix{};
    if (FAILED(client->GetMixFormat(&mix)))
        return L"Audio format unavailable.";
    auto hr = mix->nChannels >= 2
                  ? client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 1000000, 0, mix, nullptr)
                  : E_FAIL;
    CoTaskMemFree(mix);
    UINT size{};
    if (FAILED(hr) || FAILED(client->GetBufferSize(&size)) ||
        FAILED(client->GetService(IID_PPV_ARGS(&render))) || FAILED(client->Start()))
        return L"Could not start stereo playback.";
    for (int i = 0; i < 100; i++) {
        BYTE *data{};
        UINT used{};
        if (FAILED(client->GetCurrentPadding(&used)))
            return L"Audio disconnected.";
        if (used < size && SUCCEEDED(render->GetBuffer(size - used, &data)))
            render->ReleaseBuffer(size - used, AUDCLNT_BUFFERFLAGS_SILENT);
        std::this_thread::sleep_for(20ms);
    }
    client->Stop();
    return L"Silent wake finished. Checking for motion…";
}

struct Host {
    HWND window{};
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> view;
    NOTIFYICONDATAW tray{sizeof(tray)};
    bool trayInstalled{}, trayV4{}, trayHintShown{}, trayShortcut{};
    bool ready{}, demoMode{}, demoSend{}, paused{}, compact{}, registered{}, fallback{}, holding{},
        initialNavigation{true};
    int repair{-1}, retry{}, reconnects{}, centers{}, resets{}, gaps{};
    DWORD previousButtons{};
    Clock::time_point started = Clock::now(), due{}, last{}, nextCheck{}, nextTooltip{}, centerDue{},
                      connectedAt{};
    JsonObject settings;
    Profile profile;
    wstring selected, name, matched, active, backend, warning;
    JsonArray choices;
    struct Discovery {
        std::vector<DeviceInfo> devices;
        std::vector<SensorInfo> sensors;
    };
    std::future<Discovery> discovery;
    headphones::Snapshot soundView;
    unsigned soundVersion{};
    std::wstring cachedSummary;
    Clock::time_point nextSummary{};
    bool rescan{};
    Clock::time_point nextController{}, nextFrame{};
    std::future<wstring> waking;
    std::future<std::vector<TrackerService>> probing;
    std::vector<wstring> advertised;
    Clock::time_point nextProbe{}, hardwareChanged{};
    bool repairRequested{}, requestingPermission{}, failedStart{};
    HANDLE repairProcess{};
    wstring repairStatus;
    bool missingService{};
    bool repairing() const { return repairRequested || requestingPermission || repairProcess; }
    void probeServices() {
        if (!probing.valid() && !repairProcess && !requestingPermission) {
            probing = std::async(std::launch::async, advertisedTrackers);
            nextProbe = Clock::now() + 15s;
        }
    }
    std::mutex mutex;
    HidBackend hid;
    SensorBackend sensor;
    UdpOutput udp;
    OrientationFilter filter, unfiltered;
    DriftMeasurement measurement;
    bool measuringDuringWarmup{};
    MotionSample latest, raw;
    wstring packet;
    std::deque<std::string> trace;
    bool recording{}, wantCenter{}, wasLive{};
    int hotkey{}, sequence{};
    fs::path file = folder() / L"desktop.json";
    void post(const JsonObject &o) {
        if (view && ready)
            view->PostWebMessageAsJson(o.Stringify().c_str());
    }
    void tell(std::wstring_view s) {
        JsonObject o;
        put(o, L"notice", s);
        post(o);
    }
    bool privateMode() const { return yes(settings, L"privacy"); }
    void sendSettings() {
        JsonObject o;
        o.SetNamedValue(L"settings", settings);
        put(o, L"active", active);
        put(o, L"version", kVersion);
        put(o, L"warning", warning);
        num(o, L"repair", repair);
        if (repair >= 0) {
            put(o, L"beforeRepair", str(settings, L"beforeRepair"));
            if (settings.HasKey(L"beforeRepair")) {
                settings.Remove(L"beforeRepair");
                write(file, settings);
            }
        }
        post(o);
        repair = -1;
    }
    void startup(bool enable) {
        HKEY key{};
        if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0,
                            nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
            tell(L"Unable to update login settings");
            return;
        }
        auto cmd = L"\"" + exe() + L"\" gui --login";
        LONG result = enable ? RegSetValueExW(key, L"SonyHeadTracker", 0, REG_SZ,
                                              reinterpret_cast<const BYTE *>(cmd.c_str()),
                                              static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)))
                             : RegDeleteValueW(key, L"SonyHeadTracker");
        RegCloseKey(key);
        if (result && result != ERROR_FILE_NOT_FOUND)
            tell(L"Windows rejected the login setting.");
    }
    void apply(wstring target, bool reset) {
        auto p = named(settings, target);
        Profile next;
        if (!p || !next.load(p))
            throw std::invalid_argument("profile");
        {
            std::lock_guard lock(mutex);
            if (!next.apply(udp))
                throw std::runtime_error("output");
            udp.setDeviceLabel(privateMode() ? L"" : name);
            if (active != target || reset || profile.filter.axes.source != next.filter.axes.source ||
                profile.filter.axes.sign != next.filter.axes.sign ||
                profile.filter.driftCorrectionPerSecond != next.filter.driftCorrectionPerSecond)
                measurement = {};
            else if (profile.filter.smoothing != next.filter.smoothing)
                measurement.interrupt();
            profile = next;
            active = target;
            auto rawConfig = profile.filter;
            rawConfig.smoothing = 1;
            rawConfig.driftCorrectionPerSecond = 0;
            rawConfig.yawDriftDegreesPerMinute = 0;
            if (reset) {
                filter = OrientationFilter(profile.filter);
                unfiltered = OrientationFilter(rawConfig);
            } else {
                filter.setConfig(profile.filter);
                unfiltered.setConfig(rawConfig);
            }
        }
        auto key = static_cast<int>(settings.GetNamedNumber(L"key", 67.));
        if (key != hotkey || !registered) {
            UnregisterHotKey(window, 1);
            hotkey = key;
            registered = !key || RegisterHotKey(window, 1, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, key);
            warning = registered ? L"" : L"Recenter shortcut is in use. Choose another key in Settings.";
        }
    }
    void load() {
        fs::create_directories(folder());
        try {
            auto saved = read(file);
            if (saved) {
                settings = saved;
                apply(str(settings, L"current"), true);
                return;
            }
        } catch (...) {
        }
        settings = JsonObject();
        if (fs::exists(file))
            CopyFileW(file.c_str(), (file.wstring() + L".bak").c_str(), TRUE);
        auto config = loadAppConfig();
        if (fs::exists(appConfigPath()))
            CopyFileW(appConfigPath().c_str(), (folder() / L"config-v2.backup.json").c_str(), TRUE);
        JsonArray profiles;
        for (auto label : {L"Personal", L"Racing", L"Flight", L"Studio"}) {
            auto p = JsonObject::Parse(winrt::to_hstring(appConfigToJson(config)));
            put(p, L"name", label);
            if (std::wstring_view(label) != L"Personal") {
                num(p, L"smoothing",
                    std::wstring_view(label) == L"Racing"   ? .35
                    : std::wstring_view(label) == L"Flight" ? .14
                                                            : 1.);
            }
            profiles.Append(p);
        }
        settings.SetNamedValue(L"profiles", profiles);
        put(settings, L"current", L"Personal");
        apply(L"Personal", true);
        write(file, settings);
    }
    void accept(MotionSample m) {
        std::lock_guard lock(mutex);
        auto now = m.receivedAt;
        if (last != Clock::time_point{}) {
            if (now - last > 500ms)
                gaps++;
            if (latest.resetCounter != m.resetCounter)
                resets++;
        }
        if (wantCenter) {
            measurement.interrupt();
            filter.recenter();
            unfiltered.recenter();
            wantCenter = false;
            centers++;
        }
        last = now;
        raw = unfiltered.process(m);
        latest = filter.process(m);
        measurement.observe(latest, filter.yawBeforeManualCorrection());
        sequence++;
        if (!paused && (!demoMode || demoSend))
            udp.send(latest);
        if (recording) {
            if (trace.size() >= 15000)
                trace.pop_front();
            auto gyro = m.angularVelocity.value_or(Vec3{});
            trace.push_back(std::format("{:.6f},{},{},{},{},{},{},{},{},{},{},{},{},{}\n",
                                        std::chrono::duration<double>(now - started).count(),
                                        m.rotationVector.x, m.rotationVector.y, m.rotationVector.z,
                                        m.angularVelocity.has_value(), gyro.x, gyro.y, gyro.z,
                                        m.resetCounter, centers, latest.euler.yaw, latest.euler.pitch,
                                        latest.euler.roll, gaps));
        }
    }
    void stop() {
        hid.disconnect();
        sensor.disconnect();
        if (!backend.empty()) {
            advertised.clear();
            nextProbe = {};
        }
        backend.clear();
        last = {};
        packet.clear();
        name.clear();
        matched.clear();
        latest = {};
        raw = {};
        wasLive = false;
    }
    void scan() {
        if (repairing())
            return;
        if (discovery.valid()) {
            rescan = true;
            return;
        }
        stop();
        rescan = false;
        choices = JsonArray();
        selected = str(settings, L"device");
        apply(active, true);
        // HID feature queries and the Sensor API can block for seconds on
        // Bluetooth timeouts. The worker owns all of its handles. Only the
        // window thread ever installs a reader or changes the selected device.
        discovery = std::async(std::launch::async, [] {
            HidBackend rawHid;
            SensorBackend fallbackSensor;
            return Discovery{rawHid.enumerate(), fallbackSensor.enumerate()};
        });
    }
    void finishScan(Discovery result) {
        auto& devices = result.devices;
        auto& sensors = result.sensors;
        for (auto &d : devices)
            if (d.androidHeadTracker) {
                JsonObject item;
                put(item, L"id", d.path);
                put(item, L"name", d.bluetoothName.empty() ? d.product : d.bluetoothName);
                choices.Append(item);
            }
        for (auto &s : sensors)
            if (s.androidHeadTracker) {
                JsonObject item;
                put(item, L"id", s.id);
                put(item, L"name", s.friendlyName);
                choices.Append(item);
            }
        if (selected.empty() && choices.Size() == 1) {
            selected = str(choices.GetObjectAt(0), L"id");
            // Keep the auto-selected target for the session so a disconnect
            // never silently switches to a different paired tracker.
            put(settings, L"device", selected);
            sendSettings();
        }
        auto receive = [this](MotionSample m) { accept(m); };
        for (auto &d : devices)
            if (d.androidHeadTracker && d.path == selected) {
                matched = d.bluetoothName;
                name = matched.empty() ? d.product : matched;
                udp.setDeviceLabel(privateMode() ? L"" : name);
                if (hid.connect(
                        d,
                        [this](const auto &bytes) {
                            std::lock_guard lock(mutex);
                            packet = hexDump(bytes);
                        },
                        receive))
                    backend = L"Raw HID";
                break;
            }
        if (backend.empty())
            for (auto &s : sensors)
                if (s.androidHeadTracker && s.id == selected) {
                    name = s.friendlyName;
                    udp.setDeviceLabel(privateMode() ? L"" : name);
                    if (sensor.connect(s, receive))
                        backend = L"Sensor API";
                    break;
                }
        // A Bluetooth audio connection can exist without a motion collection.
        // Look up the service without writing or elevating on discovery.
        if (backend.empty() && !choices.Size() && Clock::now() >= nextProbe)
            probeServices();
        connectedAt = Clock::now();
        static constexpr int backoff[] = {1, 2, 5, 10, 30};
        due = connectedAt + std::chrono::seconds(backoff[retry]);
        retry = std::min(4, retry + 1);
        JsonObject info;
        info.SetNamedValue(L"choices", choices);
        put(info, L"selected", selected);
        post(info);
    }
    void center() {
        centerDue = {};
        {
            std::lock_guard lock(mutex);
            wantCenter = true;
        }
        if (yes(settings, L"cues"))
            MessageBeep(MB_OK);
        tell(L"Centering on the next sample");
    }
    void pause(bool value) {
        {
            std::lock_guard lock(mutex);
            paused = value;
        }
        if (yes(settings, L"cues"))
            MessageBeep(MB_OK);
    }
    void shortcuts() {
        const auto padCenter = static_cast<DWORD>(settings.GetNamedNumber(L"padCenter", 0.));
        const auto padPause = static_cast<DWORD>(settings.GetNamedNumber(L"padPause", 0.));
        if ((padCenter || padPause) && Clock::now() >= nextController) {
            XINPUT_STATE state{};
            const bool present = XInputGetState(0, &state) == ERROR_SUCCESS;
            if (!present)
                nextController = Clock::now() + 1s;
            DWORD buttons = present ? state.Gamepad.wButtons : 0;
            DWORD pressed = buttons & ~previousButtons;
            previousButtons = buttons;
            if (pressed & padCenter)
                center();
            if (pressed & padPause)
                pause(!paused);
        }
        bool hold = yes(settings, L"hold") && (GetAsyncKeyState(VK_MENU) & 0x8000) &&
                    (GetAsyncKeyState(VK_CONTROL) & 0x8000) && (GetAsyncKeyState(' ') & 0x8000);
        if (hold && !holding && !paused) {
            pause(true);
            holding = true;
        }
        if (!hold && holding) {
            pause(false);
            holding = false;
        }
        if (Clock::now() < nextCheck)
            return;
        nextCheck = Clock::now() + 1s;
        auto target = str(settings, L"current");
        if (yes(settings, L"automatic")) {
            DWORD pid{};
            GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (process) {
                wchar_t path[4096]{};
                DWORD n = 4096;
                if (QueryFullProcessImageNameW(process, 0, path, &n)) {
                    auto app = fs::path(path).filename().wstring();
                    for (auto p : settings.GetNamedArray(L"profiles")) {
                        auto o = p.GetObject();
                        if (!_wcsicmp(app.c_str(), str(o, L"app").c_str())) {
                            target = str(o, L"name");
                            break;
                        }
                    }
                }
                CloseHandle(process);
            }
        }
        if (target != active) {
            apply(target, false);
            sendSettings();
        }
    }
    void tick();
    void action(JsonObject msg);
    void initWeb();
    void soundAction(const JsonObject& msg) {
        namespace hp = sony::headphones;
        auto& controls = hp::sharedController();
        const auto command = str(msg, L"action");
        auto snap = controls.snapshot();
        const bool read = command == L"status";
        if (!read && command != L"devices" && command != L"disconnect" &&
            (msg.GetNamedNumber(L"version", -1.) != soundVersion || snap.session != soundView.session)) {
            tell(L"The headset changed. Review its current settings and try again.");
        } else if (command == L"devices") {
            controls.refreshDevices();
        } else if (command == L"connect") {
            const double index = msg.GetNamedNumber(L"index", -1.);
            if (index >= 0 && index < soundView.paired.size() && std::floor(index) == index)
                controls.connect(soundView.paired[static_cast<size_t>(index)].address);
        } else if (command == L"disconnect") {
            controls.disconnect();
        } else if (!read && snap.link == hp::LinkState::connected) {
            if (command == L"autoOn" || command == L"autoOff")
                controls.setAutoReconnect(command == L"autoOn");
            else if (command == L"speechOff" || command == L"speechDefault")
                controls.setSpeakToChatOffOnConnect(command == L"speechOff");
            else if (!hp::applyControl(controls, winrt::to_string(command), soundView))
                tell(L"That control is unavailable on this headset.");
        }
        snap = controls.snapshot();
        if (snap.session != soundView.session || snap.revision != soundView.revision)
            ++soundVersion;
        soundView = snap;
        const bool privacy = privateMode();
        if (privacy) {
            snap.name = "Headphones";
            snap.message.clear();
            if (snap.state.multipoint.sources) {
                unsigned i = 0;
                for (auto& source : *snap.state.multipoint.sources)
                    source.name = "Source " + std::to_string(++i);
            }
        }
        auto data = JsonObject::Parse(winrt::to_hstring(hp::wire::state(snap)));
        JsonArray list;
        for (auto& d : snap.paired) {
            JsonObject item;
            put(item, L"name", privacy ? L"Headset " + std::to_wstring(list.Size() + 1)
                                      : wstring(winrt::to_hstring(d.name)));
            flag(item, L"connected", d.connected);
            flag(item, L"sony", d.likelySony);
            list.Append(item);
        }
        data.SetNamedValue(L"devices", list);
        num(data, L"version", soundVersion);
        flag(data, L"busy", !controls.idle());
        flag(data, L"auto", snap.autoReconnect);
        flag(data, L"speechOff", snap.speakToChatOffOnConnect);
        flag(data, L"undo", snap.eqUndo.has_value());
        put(data, L"name", winrt::to_hstring(snap.name));
        JsonObject response;
        response.SetNamedValue(L"sound", data);
        post(response);
    }
    void repairFinished(DWORD result) {
        repairStatus = result == 0 ? L"Repair finished. Checking for motion…"
                     : result == 5 ? L"Windows permission was cancelled. Select Repair Tracker to try again."
                     : result == 2 ? L"Connect one compatible headset and try again."
                                   : L"Windows could not restore the motion sensor. Open Diagnostics to review the report.";
        tell(repairStatus);
        JsonObject info;
        put(info, L"repairStatus", repairStatus);
        post(info);
        retry = 0;
        nextProbe = {};
        nextFrame = {};
        scan();
    }
    void launchRepair(const std::vector<TrackerService>& services) {
        repairRequested = false;
        missingService = services.size() != 1;
        if (demoMode || !backend.empty() || choices.Size() != 0) {
            tell(L"Exit demo or select an available motion sensor in Connection.");
            return;
        }
        if (services.size() != 1) {
            repairStatus = services.empty() ? L"No tracking service found. Connect your headset and try again."
                : L"Disconnect the other tracker before repairing. No device was changed.";
            tell(repairStatus);
            return;
        }
        // Only a deliberate click may start this process. Recheck the same
        // address in the elevated worker in case the user switches headsets.
        const auto fileName = exe();
        const auto parameters = std::format(L"repair-connected {}", services.front().address);
        SHELLEXECUTEINFOW request{sizeof(request)};
        request.hwnd = window;
        request.lpVerb = L"runas";
        request.lpFile = fileName.c_str();
        request.lpParameters = parameters.c_str();
        request.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        request.nShow = SW_HIDE;
        requestingPermission = true;
        const BOOL launched = ShellExecuteExW(&request);
        const auto error = GetLastError();
        requestingPermission = false;
        if (!launched || !request.hProcess) {
            repairFinished(!launched && error == ERROR_CANCELLED ? 5 : 4);
            return;
        }
        repairProcess = request.hProcess;
        repairStatus = L"Restoring the Windows motion sensor…";
    }
    void show() {
        ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
        SetForegroundWindow(window);
        nextFrame = {};
    }
    // Explorer can restart or lose an icon while our window is hidden.
    // Verify the registration on each hide, even if the initial add succeeded.
    bool updateTray() {
        if (!tray.hWnd || !tray.hIcon)
            return false;
        if (trayInstalled && Shell_NotifyIconW(NIM_MODIFY, &tray))
            return true;
        trayInstalled = Shell_NotifyIconW(NIM_ADD, &tray) || Shell_NotifyIconW(NIM_MODIFY, &tray);
        if (trayInstalled) {
            tray.uVersion = NOTIFYICON_VERSION_4;
            trayV4 = Shell_NotifyIconW(NIM_SETVERSION, &tray) != FALSE;
        }
        return trayInstalled;
    }
    void hideToTray() {
        if (!updateTray()) {
            show();
            tell(L"Windows could not create a tray icon. The tracker will stay open.");
            return;
        }
        ShowWindow(window, SW_HIDE);
        if (!trayHintShown) {
            auto info = tray;
            info.uFlags = NIF_INFO;
            info.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
            wcscpy_s(info.szInfoTitle, L"Sony Head Tracker is still running");
            wcscpy_s(info.szInfo, trayShortcut
                ? L"Click the headset in the system tray or press Ctrl+Alt+H to reopen."
                : L"Click the headset in the system tray to reopen. Check hidden icons under the arrow.");
            trayHintShown = Shell_NotifyIconW(NIM_MODIFY, &info) != FALSE;
        }
    }
    void menu();
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
};
void Host::tick() {
    if (!ready)
        return;
    auto now = Clock::now();
    if (centerDue != Clock::time_point{} && now >= centerDue)
        center();
    shortcuts();
    // Windows reports a burst of node changes on a power cycle. Coalesce
    // them, then bypass retry backoff only when looking for a lost tracker.
    if (hardwareChanged != Clock::time_point{} && now >= hardwareChanged) {
        hardwareChanged = {};
        if (!demoMode && !repairing() && backend.empty()) {
            due = nextProbe = {};
            retry = 0;
        }
    }
    if (discovery.valid() && discovery.wait_for(0ms) == std::future_status::ready) {
        auto results = discovery.get();
        if (!demoMode && !repairing()) {
            if (rescan)
                scan();
            else
                finishScan(std::move(results));
        }
    }
    if (waking.valid() && waking.wait_for(0ms) == std::future_status::ready) {
        tell(waking.get());
        if (!demoMode)
            scan();
    }
    if (repairProcess && WaitForSingleObject(repairProcess, 0) == WAIT_OBJECT_0) {
        DWORD result = 4;
        GetExitCodeProcess(repairProcess, &result);
        CloseHandle(repairProcess);
        repairProcess = nullptr;
        repairFinished(result);
    }
    if (probing.valid() && probing.wait_for(0ms) == std::future_status::ready) {
        auto services = probing.get();
        if (missingService && services.size() == 1) {
            repairStatus.clear();
            missingService = false;
        }
        advertised.clear();
        failedStart = services.size() == 1 && services.front().failedStart;
        JsonObject info;
        JsonArray names;
        for (const auto &service : services) {
            advertised.push_back(service.name);
            names.Append(JsonValue::CreateStringValue(service.name));
        }
        if (services.size() == 1)
            flag(info, L"hidChild", services.front().hidChildPresent);
        info.SetNamedValue(L"advertised", names);
        post(info);
        if (repairRequested)
            launchRepair(services);
    }
    if (demoMode)
        accept(demo(std::chrono::duration<double>(now - started).count()));
    else if (!discovery.valid() && !repairing() && !hid.connected() && !sensor.connected() && now >= due) {
        ++reconnects;
        scan();
    }
    // Keep sensor output and reconnection at full rate. An idle window
    // only needs occasional status messages, and the tray needs one a second.
    const bool hidden = !IsWindowVisible(window) || IsIconic(window);
    if (hidden && now < nextTooltip)
        return;
    if (!demoMode && backend.empty() && now < nextFrame && !repairing())
        return;
    nextFrame = now + 200ms;
    JsonObject o;
    bool live;
    {
        std::lock_guard lock(mutex);
        auto age = last == Clock::time_point{}
                       ? -1.
                       : std::chrono::duration<double, std::milli>(Clock::now() - last).count();
        live = age >= 0 && age < 1500;
        if (!live)
            measurement.interrupt();
        static constexpr const wchar_t *results[] = {
            L"idle", L"running", L"measured", L"interrupted", L"moved", L"unstable", L"negligible"};
        put(o, L"driftState", results[static_cast<int>(measurement.status)]);
        flag(o, L"driftWarmup", measuringDuringWarmup);
        num(o, L"driftRate", measurement.rate());
        num(o, L"driftRemaining", measurement.remaining());
        num(o, L"driftDelta", measurement.delta());
        num(o, L"driftPeak", measurement.peak());
        num(o, L"age", age);
        num(o, L"seq", sequence);
        num(o, L"hz", live ? latest.packetsPerSecond : 0);
        num(o, L"latency", latest.receiveLatencyMs);
        num(o, L"gaps", gaps);
        num(o, L"resets", resets);
        num(o, L"centers", centers);
        num(o, L"sent", static_cast<double>(udp.packetsSent()));
        num(o, L"errors", static_cast<double>(udp.errors()));
        num(o, L"trace", static_cast<double>(trace.size()));
        flag(o, L"recording", recording);
        put(o, L"packet", packet);
        for (auto [key, m] : {std::pair{L"angles", latest}, std::pair{L"raw", raw}}) {
            JsonArray angles;
            for (double a : {m.euler.yaw, m.euler.pitch, m.euler.roll})
                angles.Append(JsonValue::CreateNumberValue(a));
            o.SetNamedValue(key, angles);
        }
    }
    if (live) {
        retry = 0;
        wasLive = true;
    } else if (wasLive) {
        wasLive = false;
        if (yes(settings, L"cues"))
            MessageBeep(MB_ICONWARNING);
    }
    if (!live && !demoMode && !backend.empty() && now - connectedAt > 12s && !waking.valid()) {
        scan();
        ++reconnects;
        return;
    }
    if (live && !demoMode)
        repairStatus.clear();
    const bool detected = !demoMode && backend.empty() && choices.Size() == 0 && advertised.size() == 1;
    auto state = repairing()       ? L"Repairing tracker"
                 : detected         ? L"Bluetooth connected"
                 : demoMode          ? L"Demo"
                 : live            ? L"Tracking"
                 : backend.empty() ? L"Disconnected"
                                   : L"Waiting for motion";
    swprintf_s(tray.szTip, L"Sony Head Tracker · %s", paused ? L"Paused" : state);
    if (now >= nextSummary) {
        nextSummary = now + 1s;
        cachedSummary = privateMode() ? wstring{} : headphonesSummary();
    }
    if (now >= nextTooltip) {
        nextTooltip = now + 1s;
        auto summary = privateMode() ? wstring{} : cachedSummary;
        if (summary.starts_with(L"Headphones:"))
            summary.clear();
        if (!summary.empty())
            wcsncat_s(tray.szTip, (L" · " + summary).c_str(), _TRUNCATE);
        if (!updateTray() && !IsWindowVisible(window))
            ShowWindow(window, SW_SHOWNA);
    }
    if (!IsWindowVisible(window) || IsIconic(window))
        return;
    put(o, L"state", state);
    put(o, L"name", privateMode() ? L"" : detected ? advertised.front() : name);
    flag(o, L"serviceFound", detected);
    flag(o, L"failedStart", detected && failedStart);
    flag(o, L"repairBusy", repairing());
    flag(o, L"checking", probing.valid() || discovery.valid());
    put(o, L"repairNote", repairStatus);
    put(o, L"backend", backend);
    put(o, L"headphones", privateMode() ? L"" : cachedSummary);
    flag(o, L"live", live);
    flag(o, L"paused", paused);
    flag(o, L"demo", demoMode);
    flag(o, L"send", demoSend);
    flag(o, L"compact", compact);
    num(o, L"retry", std::max(0., ceil(std::chrono::duration<double>(due - now).count())));
    num(o, L"countdown", std::max(0., ceil(std::chrono::duration<double>(centerDue - now).count())));
    num(o, L"duration", std::chrono::duration<double>(now - started).count());
    post(o);
}
void Host::action(JsonObject msg) {
    auto cmd = str(msg, L"cmd");
    if (repairing() && (cmd == L"repair" || cmd == L"wake" || cmd == L"refresh" ||
                        cmd == L"probe" || cmd == L"demo"))
        return;
    if (cmd == L"sound") {
        soundAction(msg);
        return;
    }
    if (cmd == L"ready") {
        ready = true;
        sendSettings();
        scan();
        SetTimer(window, 1, 40, nullptr);
    } else if (cmd == L"measure") {
        const auto seconds = msg.GetNamedNumber(L"seconds", 0.);
        std::lock_guard lock(mutex);
        if (!seconds)
            measurement = {};
        else if (demoMode || Clock::now() - last > 500ms || wantCenter)
            tell(L"Start live tracking and wait for a steady signal.");
        else if (active != str(settings, L"current"))
            tell(L"Return to the selected profile before measuring drift.");
        else if (seconds == 10 || seconds == 30 || seconds == 60 || seconds == 600) {
            measuringDuringWarmup = Clock::now() - connectedAt < 30s;
            measurement.begin(static_cast<int>(seconds));
        }
    } else if (cmd == L"save") {
        auto next = msg.GetNamedObject(L"data");
        for (auto v : next.GetNamedArray(L"profiles")) {
            Profile p;
            if (!p.load(v.GetObject()))
                throw std::invalid_argument("settings");
        }
        auto old = settings;
        auto target = str(next, L"current");
        if (!named(next, target))
            return;
        bool restart = str(next, L"device") != str(old, L"device");
        bool login = yes(old, L"login") != yes(next, L"login");
        settings = next;
        apply(target, false);
        if (login)
            startup(yes(next, L"login"));
        if (!write(file, settings))
            tell(L"Settings changed for this session only. Could not save.");
        sendSettings();
        if (restart && !demoMode)
            scan();
    } else if (cmd == L"refresh") {
        if (!demoMode) {
            nextProbe = {};
            repairStatus.clear();
            retry = 0;
            scan();
        }
    } else if (cmd == L"center")
        center();
    else if (cmd == L"delay")
        centerDue = centerDue == Clock::time_point{} ? Clock::now() + 3s : Clock::time_point{};
    else if (cmd == L"pause")
        pause(!paused);
    else if (cmd == L"resume") {
        center();
        pause(false);
    } else if (cmd == L"demo") {
        stop();
        demoMode = !demoMode;
        demoSend = false;
        pause(false);
        apply(active, true);
        if (!demoMode)
            scan();
        else {
            backend = L"Simulation";
            udp.setDeviceLabel({});
        }
    } else if (cmd == L"send" && demoMode)
        demoSend = !demoSend;
    else if (cmd == L"probe" && !probing.valid()) {
        probeServices();
        tell(L"Checking paired Bluetooth services…");
    } else if (cmd == L"wake" && !waking.valid() && !demoMode) {
        auto n = matched;
        if (n.empty() && advertised.size() == 1)
            n = advertised.front();
        if (n.empty()) {
            tell(L"Check Bluetooth services first. A single matching headset is required.");
            return;
        }
        waking = std::async(std::launch::async, wake, n);
        tell(L"Playing two seconds of silence…");
    } else if (cmd == L"repair" && !demoMode) {
        if (!backend.empty() || choices.Size() || waking.valid()) {
            tell(L"Select a sensor in Connection or try a silent wake first.");
            return;
        }
        repairRequested = true;
        rescan = true;
        repairStatus = L"Checking the connected headset before requesting Windows permission…";
        probeServices();
    } else if (cmd == L"selftest")
        tell(selfTest() ? L"Loopback passed · 48 bytes and all three angles verified"
                        : L"Loopback failed. Check local firewall settings.");
    else if (cmd == L"profileFile") {
        auto path = choose(window, true, L"sony-head-tracker.ini", L"ini");
        if (!path.empty()) {
            std::ofstream out(path, std::ios::binary);
            auto data = resource(204);
            auto port = std::to_string(profile.port);
            for (size_t i = 0; (i = data.find("4242", i)) != std::string::npos; i += port.size())
                data.replace(i, 4, port);
            out << data;
            out.close();
            tell(out ? L"OpenTrack profile saved" : L"Could not save profile");
        }
    } else if (cmd == L"export") {
        auto path = choose(window, true, L"tracking-profile.json", L"json");
        if (!path.empty())
            tell(write(path, named(settings, active)) ? L"Saved profile" : L"Unable to save profile");
    } else if (cmd == L"import") {
        auto path = choose(window, false, L"", L"json");
        if (path.empty())
            return;
        auto p = read(path);
        Profile parsed;
        if (!p || !parsed.load(p)) {
            tell(L"Invalid profile. Check axis order, signs, smoothing and ports.");
            return;
        }
        JsonObject preview;
        preview.SetNamedValue(L"import", p);
        post(preview);
    } else if (cmd == L"trace" || cmd == L"erase") {
        std::lock_guard lock(mutex);
        recording = cmd == L"trace" && !recording;
        if (cmd == L"erase")
            trace.clear();
    } else if (cmd == L"csv") {
        auto path = choose(window, true, L"motion.csv", L"csv");
        if (path.empty())
            return;
        std::deque<std::string> copy;
        {
            std::lock_guard lock(mutex);
            copy = trace;
        }
        std::ofstream out(path);
        out << "seconds,x,y,z,gyroAvailable,gx,gy,gz,reset,centers,yaw,pitch,roll,gaps\n";
        for (auto &line : copy)
            out << line;
        out.close();
        tell(out ? L"Motion trace saved" : L"Save failed");
    } else if (cmd == L"report") {
        DiagnosticsInput in;
        in.appVersion = kVersion;
        in.backend = backend;
        in.windowsBuild = windowsBuildString();
        in.settings = std::format(L"  Smoothing {:.2f}\n  OpenTrack {}   JSON {}   OSC {}",
                                  profile.filter.smoothing, profile.track, profile.json, profile.osc);
        in.destinationPort = std::to_wstring(profile.port);
        in.reconnectionAttempts = reconnects;
        {
            std::lock_guard lock(mutex);
            in.udpPacketsSent = udp.packetsSent();
            in.packetsPerSecond = latest.packetsPerSecond;
            in.angularVelocity = latest.angularVelocity.has_value();
        }
        JsonObject o;
        const auto audio = headphones::diagnosticsReport(headphones::sharedController().snapshot());
        put(o, L"report", redactDiagnostics(formatDiagnostics(in), currentRedactionTokens()) +
                              L"\n\n" + wstring(winrt::to_hstring(audio)));
        post(o);
    } else if (cmd == L"copy") {
        auto text = str(msg, L"text");
        if (!OpenClipboard(window))
            return;
        auto n = (text.size() + 1) * sizeof(wchar_t);
        auto h = GlobalAlloc(GMEM_MOVEABLE, n);
        if (auto data = GlobalLock(h)) {
            memcpy(data, text.c_str(), n);
            GlobalUnlock(h);
            EmptyClipboard();
            if (!SetClipboardData(CF_UNICODETEXT, h))
                GlobalFree(h);
        }
        CloseClipboard();
        tell(L"Copied to clipboard");
    } else if (cmd == L"compact") {
        static RECT before{};
        if (!compact)
            GetWindowRect(window, &before);
        compact = !compact;
        auto scale = GetDpiForWindow(window) / 96.;
        SetWindowPos(window, compact ? HWND_TOPMOST : HWND_NOTOPMOST, before.left, before.top,
                     compact ? int(390 * scale) : before.right - before.left,
                     compact ? int(235 * scale) : before.bottom - before.top, SWP_SHOWWINDOW);
    } else if (cmd == L"tray") {
        hideToTray();
    } else if (cmd == L"quit")
        DestroyWindow(window);
    else if (cmd == L"releases" || cmd == L"bluetooth" || cmd == L"issues")
        ShellExecuteW(window, L"open",
                      cmd == L"bluetooth" ? L"ms-settings:bluetooth"
                      : cmd == L"issues"
                          ? L"https://github.com/NicholasSlattery/sony-head-tracker/issues/new/choose"
                          : L"https://github.com/NicholasSlattery/sony-head-tracker/releases/latest",
                      nullptr, nullptr, SW_SHOWNORMAL);
}
void Host::menu() {
    auto popup = CreatePopupMenu();
    auto add = [&](UINT id, const wchar_t *label) { AppendMenuW(popup, MF_STRING, id, label); };
    add(1, L"Open tracker");
    if (ready && !demoMode && backend.empty() && !choices.Size() && !repairing())
        add(14, L"Repair Tracker…");
    if (!backend.empty()) {
        add(2, L"Recenter");
        add(3, paused ? L"Resume" : L"Pause");
    }
    add(4, L"Reconnect");
    add(5, L"Headphones");
    auto &controllerPanel = headphones::sharedController();
    auto snapshot = controllerPanel.snapshot();
    if (snapshot.link == headphones::LinkState::connected) {
        if (snapshot.caps.noise) {
            add(7, L"Noise cancelling");
            add(8, L"Ambient sound");
            add(9, L"Noise control off");
            if (snapshot.caps.voiceFocus)
                add(10, L"Toggle voice focus");
            if (snapshot.caps.ambientLevel) {
                add(11, L"Ambient level +");
                add(12, L"Ambient level −");
            }
        }
        if (snapshot.caps.pinState)
            add(13,
                snapshot.state.multipoint.pinned.value_or(false) ? L"Release playback" : L"Pin playback");
        if (snapshot.caps.eq) {
            auto eq = CreatePopupMenu();
            for (auto preset : headphones::knownEqPresets())
                AppendMenuW(eq, MF_STRING, 1000 + preset.id, winrt::to_hstring(preset.name).c_str());
            AppendMenuW(popup, MF_POPUP, reinterpret_cast<UINT_PTR>(eq), L"EQ preset");
        }
    }
    auto profiles = settings.GetNamedArray(L"profiles");
    for (unsigned i = 0; i < profiles.Size(); i++) {
        auto label = str(profiles.GetObjectAt(i), L"name");
        AppendMenuW(popup, MF_STRING | (label == active ? MF_CHECKED : 0), 100 + i, label.c_str());
    }
    add(6, L"Quit");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(window);
    int id = TrackPopupMenu(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, window, nullptr);
    DestroyMenu(popup);
    if (id == 1)
        show();
    if (id == 2)
        center();
    if (id == 3)
        pause(!paused);
    if (id == 14 || (id == 4 && !demoMode)) {
        if (id == 14)
            show();
        JsonObject request;
        put(request, L"cmd", id == 14 ? L"repair" : L"refresh");
        action(request);
    }
    if (id == 5) {
        show();
        if (compact) {
            JsonObject expand;
            put(expand, L"cmd", L"compact");
            action(expand);
        }
        JsonObject request;
        flag(request, L"openSound", true);
        post(request);
    }
    if (id == 6)
        DestroyWindow(window);
    if (id >= 100 && id < 1000) {
        auto p = str(profiles.GetObjectAt(id - 100), L"name");
        put(settings, L"current", p);
        apply(p, false);
        write(file, settings);
        sendSettings();
    }
    if ((id >= 7 && id <= 13) || id >= 1000) {
        auto current = controllerPanel.snapshot();
        if (snapshot.session != current.session || current.link != headphones::LinkState::connected)
            return;
        if (id >= 1000)
            controllerPanel.setEqPreset(static_cast<uint8_t>(id - 1000));
        else if (id == 13)
            controllerPanel.setPinned(!current.state.multipoint.pinned.value_or(false));
        else if (current.state.noise) {
            auto n = *current.state.noise;
            auto mode = id == 7   ? headphones::NoiseMode::noiseCancelling
                        : id == 9 ? headphones::NoiseMode::off
                                  : headphones::NoiseMode::ambient;
            controllerPanel.setNoise(mode,
                                     n.ambientLevel + (id == 11   ? 1
                                                       : id == 12 ? -1
                                                                  : 0),
                                     id == 10 ? !n.voiceFocus : n.voiceFocus);
        }
    }
}
void Host::initWeb() {
    auto fail = [this] {
        fallback = true;
        PostMessageW(window, WM_CLOSE, 0, 0);
    };
    auto done = Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
        [this, fail](HRESULT hr, ICoreWebView2Environment *env) -> HRESULT {
            if (FAILED(hr) || !env) {
                fail();
                return S_OK;
            }
            auto cb = Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                [this, fail](HRESULT result, ICoreWebView2Controller *c) -> HRESULT {
                    if (FAILED(result) || !c) {
                        fail();
                        return S_OK;
                    }
                    controller = c;
                    c->get_CoreWebView2(&view);
                    RECT r{};
                    GetClientRect(window, &r);
                    controller->put_Bounds(r);
                    ComPtr<ICoreWebView2Settings> prefs;
                    view->get_Settings(&prefs);
                    prefs->put_AreDefaultContextMenusEnabled(FALSE);
                    prefs->put_AreDevToolsEnabled(FALSE);
                    prefs->put_AreHostObjectsAllowed(FALSE);
                    EventRegistrationToken token{};
                    view->add_NavigationStarting(
                        Callback<ICoreWebView2NavigationStartingEventHandler>(
                            [this](ICoreWebView2 *,
                                   ICoreWebView2NavigationStartingEventArgs *a) -> HRESULT {
                                LPWSTR u{};
                                a->get_Uri(&u);
                                // NavigateToString uses either a data URI or about:blank.
                                // This host issues exactly one navigation and never follows links.
                                if (!initialNavigation || !u ||
                                    !(std::wstring_view(u).starts_with(L"data:text/html") ||
                                      std::wstring_view(u) == L"about:blank"))
                                    a->put_Cancel(TRUE);
                                initialNavigation = false;
                                CoTaskMemFree(u);
                                return S_OK;
                            })
                            .Get(),
                        &token);
                    view->add_NewWindowRequested(
                        Callback<ICoreWebView2NewWindowRequestedEventHandler>(
                            [](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *a) -> HRESULT {
                                a->put_Handled(TRUE);
                                return S_OK;
                            })
                            .Get(),
                        &token);
                    view->add_WebMessageReceived(
                        Callback<ICoreWebView2WebMessageReceivedEventHandler>(
                            [this](ICoreWebView2 *,
                                   ICoreWebView2WebMessageReceivedEventArgs *args) -> HRESULT {
                                LPWSTR data{};
                                if (SUCCEEDED(args->get_WebMessageAsJson(&data))) {
                                    // Defer dialogs and COM work until the WebView callback returns.
                                    if (!PostMessageW(window, actionMessage, 0,
                                                      reinterpret_cast<LPARAM>(data)))
                                        CoTaskMemFree(data);
                                }
                                return S_OK;
                            })
                            .Get(),
                        &token);
                    auto html = resource(201);
                    html.replace(html.find("/*STYLE*/"), 9, resource(202));
                    html.replace(html.find("/*SCRIPT*/"), 10, resource(206) + "\n" + resource(207) + "\n" +
                                 resource(203) + "\n" + resource(205));
                    if (FAILED(view->NavigateToString(winrt::to_hstring(html).c_str())))
                        fail();
                    else
                        SetTimer(window, 7, 15000, nullptr);
                    return S_OK;
                });
            if (FAILED(env->CreateCoreWebView2Controller(window, cb.Get())))
                fail();
            return S_OK;
        });
    if (FAILED(CreateCoreWebView2EnvironmentWithOptions(nullptr, (folder() / L"WebView").c_str(), nullptr,
                                                        done.Get())))
        fail();
}
LRESULT CALLBACK Host::proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_NCCREATE)
        SetWindowLongPtrW(
            w, GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams));
    auto h = reinterpret_cast<Host *>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (!h)
        return DefWindowProcW(w, m, wp, lp);
    try {
        if (taskbarCreated && m == taskbarCreated && h->tray.hWnd) {
            h->trayInstalled = false;
            if (!h->updateTray() && !IsWindowVisible(w))
                ShowWindow(w, SW_SHOWNA);
            return 0;
        }
        switch (m) {
        case WM_GETMINMAXINFO: {
            auto info = reinterpret_cast<MINMAXINFO *>(lp);
            info->ptMinTrackSize = {h->compact ? 320 : 650, h->compact ? 180 : 500};
            return 0;
        }
        case WM_DPICHANGED: {
            auto r = reinterpret_cast<RECT *>(lp);
            SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER);
            return 0;
        }
        case WM_SIZE:
        case WM_SHOWWINDOW:
            if (h->controller) {
                RECT r{};
                GetClientRect(w, &r);
                h->controller->put_Bounds(r);
                h->controller->put_IsVisible(m == WM_SHOWWINDOW ? BOOL(wp) : wp != SIZE_MINIMIZED);
            }
            break;
        case WM_SETFOCUS:
            if (h->controller)
                h->controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
            break;
        case WM_DEVICECHANGE:
            if (wp == DBT_DEVNODES_CHANGED && h->ready && !h->repairing() && h->backend.empty())
                h->hardwareChanged = Clock::now() + 600ms;
            return TRUE;
        case WM_TIMER:
            if (wp == 7) {
                KillTimer(w, 7);
                if (!h->ready) {
                    h->fallback = true;
                    DestroyWindow(w);
                }
                return 0;
            }
            h->tick();
            return 0;
        case WM_HOTKEY:
            if (wp == 1)
                h->center();
            else if (wp == 2)
                h->pause(!h->paused);
            else if (wp == 3) {
                if (IsWindowVisible(w) && !IsIconic(w))
                    h->hideToTray();
                else
                    h->show();
            }
            return 0;
        case actionMessage: {
            auto data = reinterpret_cast<LPWSTR>(lp);
            winrt::hstring s(data);
            CoTaskMemFree(data);
            h->action(JsonObject::Parse(s));
            return 0;
        }
        case trayMessage: {
            const auto event = LOWORD(lp);
            if (event == NIN_SELECT || event == NIN_KEYSELECT || event == NIN_BALLOONUSERCLICK ||
                (!h->trayV4 && event == WM_LBUTTONUP))
                h->show();
            else if (event == WM_CONTEXTMENU || (!h->trayV4 && event == WM_RBUTTONUP))
                h->menu();
            return 0;
        }
        case WM_CLOSE:
            if (!h->fallback && yes(h->settings, L"closeTray") && !wp) {
                h->hideToTray();
                return 0;
            }
            break;
        case WM_DESTROY: {
            KillTimer(w, 1);
            if (h->repairProcess)
                CloseHandle(h->repairProcess);
            Shell_NotifyIconW(NIM_DELETE, &h->tray);
            for (int i = 1; i <= 3; i++)
                UnregisterHotKey(w, i);
            if (!h->compact && !IsIconic(w) && !IsZoomed(w)) {
                RECT r;
                GetWindowRect(w, &r);
                auto cfg = loadAppConfig();
                cfg.window = {r.left, r.top, r.right - r.left, r.bottom - r.top};
                cfg.axes = h->profile.filter.axes;
                cfg.smoothing = h->profile.filter.smoothing;
                cfg.udpPort = static_cast<std::uint16_t>(h->profile.port);
                saveAppConfig(cfg);
            }
            h->stop();
            shutdownHeadphones();
            if (h->controller)
                h->controller->Close();
            PostQuitMessage(0);
            return 0;
        }
        }
    } catch (...) {
        h->tell(L"Could not complete that operation. Check the selected file or settings.");
    }
    return DefWindowProcW(w, m, wp, lp);
}
int start(bool minimized, int result) {
    Host host;
    host.repair = result;
    auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpfnWndProc = Host::proc;
    wc.lpszClassName = L"SonyHeadTrackerWindow";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassW(&wc);
    RECT area{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    auto cfg = loadAppConfig().window;
    auto scale = GetDpiForSystem() / 96.;
    int width = std::min<int>(area.right - area.left, int(1170 * scale)),
        height = std::min<int>(area.bottom - area.top, int(820 * scale));
    RECT pos{cfg.x, cfg.y, cfg.x + cfg.width, cfg.y + cfg.height};
    if (!cfg.valid() || !MonitorFromRect(&pos, MONITOR_DEFAULTTONULL))
        cfg = {area.left + (area.right - area.left - width) / 2,
               area.top + (area.bottom - area.top - height) / 2, width, height};
    auto window = host.window =
        CreateWindowW(wc.lpszClassName, L"Sony Head Tracker", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, cfg.x,
                      cfg.y, cfg.width, cfg.height, nullptr, nullptr, instance, &host);
    if (!window)
        return 1;
    BOOL dark = FALSE;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    host.load();
    host.tray.hWnd = window;
    host.tray.uID = 1;
    host.tray.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
    host.tray.uCallbackMessage = trayMessage;
    host.tray.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    if (!host.tray.hIcon)
        host.tray.hIcon = wc.hIcon;
    wcscpy_s(host.tray.szTip, L"Sony Head Tracker");
    bool hasTray = host.updateTray();
    if (!RegisterHotKey(window, 2, MOD_ALT | MOD_CONTROL | MOD_NOREPEAT, 'P'))
        host.warning += L" Pause shortcut unavailable.";
    host.trayShortcut = RegisterHotKey(window, 3, MOD_ALT | MOD_CONTROL | MOD_NOREPEAT, 'H') != FALSE;
    if (!host.trayShortcut)
        host.warning += L" Show/hide shortcut unavailable.";
    if (!hasTray || (!minimized && (!yes(host.settings, L"minimize") || result >= 0)))
        ShowWindow(window, SW_SHOW);
    host.initWeb();
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    UnregisterClassW(wc.lpszClassName, instance);
    return host.fallback ? -1 : 0;
}
} // namespace sony::desktop

int sony::dashboard(bool minimized, int result) {
    if (auto existing = FindWindowW(L"SonyHeadTrackerWindow", nullptr)) {
        ShowWindow(existing, SW_RESTORE);
        SetForegroundWindow(existing);
        return 0;
    }
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    auto rc = desktop::start(minimized, result);
    winrt::uninit_apartment();
    return rc < 0 ? runGui(GetModuleHandleW(nullptr), SW_SHOWDEFAULT) : rc;
}
