// headphones_windows.cpp
// Windows platform layer for the headphone controls: Winsock RFCOMM transport,
// SDP service probing, paired-device and local-adapter enumeration, registry
// settings and the shared controller instance. Never touches the HID/Sensor
// motion path.
#ifdef _WIN32

#include "sony_head_tracker/windows_prelude.hpp"

#include "sony_head_tracker/headphones.hpp"
#include "sony_head_tracker/headphones_session.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cwchar>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace sony::headphones {

namespace {

constexpr wchar_t kRegistryPath[] = L"Software\\SonyHeadTracker\\Headphones";

GUID guidFromBytes(const std::array<std::uint8_t, 16>& b) {
    GUID g{};
    g.Data1 = (static_cast<unsigned long>(b[0]) << 24) | (static_cast<unsigned long>(b[1]) << 16) |
              (static_cast<unsigned long>(b[2]) << 8) | b[3];
    g.Data2 = static_cast<unsigned short>((b[4] << 8) | b[5]);
    g.Data3 = static_cast<unsigned short>((b[6] << 8) | b[7]);
    for (int i = 0; i < 8; ++i) g.Data4[i] = b[static_cast<std::size_t>(8 + i)];
    return g;
}

std::string toUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(std::max(0, n)), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring toWide(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(std::max(0, n)), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string formatAddress(BTH_ADDR addr) {
    char text[18];
    std::snprintf(text, sizeof(text), "%02X:%02X:%02X:%02X:%02X:%02X", static_cast<unsigned>((addr >> 40) & 0xff),
                  static_cast<unsigned>((addr >> 32) & 0xff), static_cast<unsigned>((addr >> 24) & 0xff),
                  static_cast<unsigned>((addr >> 16) & 0xff), static_cast<unsigned>((addr >> 8) & 0xff),
                  static_cast<unsigned>(addr & 0xff));
    return text;
}

bool parseAddress(std::string_view text, BTH_ADDR& out) {
    if (text.size() != 17) return false;
    BTH_ADDR value = 0;
    for (std::size_t i = 0; i < 17; i += 3) {
        unsigned byte = 0;
        for (std::size_t k = 0; k < 2; ++k) {
            const char c = text[i + k];
            byte <<= 4;
            if (c >= '0' && c <= '9') byte |= static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') byte |= static_cast<unsigned>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') byte |= static_cast<unsigned>(c - 'A' + 10);
            else return false;
        }
        if (i + 2 < 17 && text[i + 2] != ':' && text[i + 2] != '-') return false;
        value = (value << 8) | byte;
    }
    out = value;
    return true;
}

void ensureWinsock() {
    static std::once_flag once;
    std::call_once(once, [] {
        WSADATA data{};
        WSAStartup(MAKEWORD(2, 2), &data);
    });
}

bool likelySonyName(const std::wstring& name) {
    std::wstring n = name;
    std::transform(n.begin(), n.end(), n.begin(), [](wchar_t c) { return static_cast<wchar_t>(towlower(c)); });
    for (const wchar_t* key : {L"wh-", L"wf-", L"wi-", L"mdr", L"linkbuds", L"ult wear", L"ult fit", L"inzone", L"sony"})
        if (n.find(key) != std::wstring::npos) return true;
    return false;
}

const char* vendorName(USHORT manufacturer) {
    switch (manufacturer) {
    case 0x0002: return "Intel";
    case 0x0006: return "Microsoft";
    case 0x000a: return "Qualcomm (CSR)";
    case 0x000f: return "Broadcom";
    case 0x001d: return "Qualcomm";
    case 0x0046: return "MediaTek";
    case 0x005d: return "Realtek";
    case 0x0131: return "Cypress";
    default: return nullptr;
    }
}

// --------------------------------------------------------------- transport --
class RfcommTransport final : public Transport {
public:
    explicit RfcommTransport(SOCKET socket) : socket_(socket) {}
    ~RfcommTransport() override { close(); }

    int send(const std::uint8_t* data, std::size_t size) override {
        const SOCKET s = socket_.load();
        if (s == INVALID_SOCKET) return -1;
        std::size_t total = 0;
        while (total < size) {
            const int n = ::send(s, reinterpret_cast<const char*>(data + total), static_cast<int>(size - total), 0);
            if (n == SOCKET_ERROR || n == 0) return -1;
            total += static_cast<std::size_t>(n);
        }
        return static_cast<int>(total);
    }

    int receive(std::uint8_t* data, std::size_t size, int timeoutMs) override {
        const SOCKET s = socket_.load();
        if (s == INVALID_SOCKET) return -1;
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(s, &readable);
        timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
        const int ready = ::select(0, &readable, nullptr, nullptr, &tv);
        if (ready == 0) return 0;
        if (ready == SOCKET_ERROR) return socket_.load() == INVALID_SOCKET ? -1 : (WSAGetLastError() == WSAEINTR ? 0 : -1);
        const int n = ::recv(s, reinterpret_cast<char*>(data), static_cast<int>(size), 0);
        if (n <= 0) return -1;
        return n;
    }

    void close() override {
        const SOCKET s = socket_.exchange(INVALID_SOCKET);
        if (s != INVALID_SOCKET) {
            ::shutdown(s, SD_BOTH);
            ::closesocket(s);
        }
    }

private:
    std::atomic<SOCKET> socket_;
};

// SDP lookup for one service class on one device. Returns 1 found, 0 not
// advertised, -1 query failed (device unreachable or stack error).
int sdpLookup(BTH_ADDR address, const GUID& service, int& channel, std::string& error) {
    wchar_t context[24];
    swprintf_s(context, L"(%02X:%02X:%02X:%02X:%02X:%02X)", static_cast<unsigned>((address >> 40) & 0xff),
               static_cast<unsigned>((address >> 32) & 0xff), static_cast<unsigned>((address >> 24) & 0xff),
               static_cast<unsigned>((address >> 16) & 0xff), static_cast<unsigned>((address >> 8) & 0xff),
               static_cast<unsigned>(address & 0xff));
    GUID serviceCopy = service;
    WSAQUERYSETW query{};
    query.dwSize = sizeof(query);
    query.lpServiceClassId = &serviceCopy;
    query.dwNameSpace = NS_BTH;
    query.lpszContext = context;
    HANDLE lookup{};
    if (WSALookupServiceBeginW(&query, LUP_FLUSHCACHE | LUP_RETURN_ADDR, &lookup) != 0) {
        const int e = WSAGetLastError();
        if (e == WSASERVICE_NOT_FOUND || e == WSA_E_NO_MORE || e == WSANO_DATA) return 0;
        error = "SDP query failed (" + std::to_string(e) + ")";
        return -1;
    }
    alignas(8) std::uint8_t buffer[4096];
    auto* result = reinterpret_cast<WSAQUERYSETW*>(buffer);
    DWORD length = sizeof(buffer);
    int found = 0;
    if (WSALookupServiceNextW(lookup, LUP_RETURN_ADDR, &length, result) == 0) {
        found = 1;
        if (result->dwNumberOfCsAddrs > 0 && result->lpcsaBuffer && result->lpcsaBuffer->RemoteAddr.lpSockaddr) {
            const auto* sa = reinterpret_cast<const SOCKADDR_BTH*>(result->lpcsaBuffer->RemoteAddr.lpSockaddr);
            channel = static_cast<int>(sa->port);
        }
    } else {
        const int e = WSAGetLastError();
        if (e != WSA_E_NO_MORE && e != WSAENOMORE && e != WSASERVICE_NOT_FOUND) {
            error = "SDP query failed (" + std::to_string(e) + ")";
            found = -1;
        }
    }
    WSALookupServiceEnd(lookup);
    return found;
}

// ---------------------------------------------------------------- platform --
class WindowsPlatform final : public Platform {
public:
    WindowsPlatform() { ensureWinsock(); }

    std::vector<PairedHeadset> pairedHeadsets() override {
        std::vector<PairedHeadset> out;
        BLUETOOTH_DEVICE_SEARCH_PARAMS search{};
        search.dwSize = sizeof(search);
        search.fReturnAuthenticated = TRUE;
        search.fReturnRemembered = TRUE;
        search.fReturnConnected = TRUE;
        search.fReturnUnknown = FALSE;
        search.fIssueInquiry = FALSE;
        search.cTimeoutMultiplier = 0;
        search.hRadio = nullptr;
        BLUETOOTH_DEVICE_INFO info{};
        info.dwSize = sizeof(info);
        HBLUETOOTH_DEVICE_FIND find = BluetoothFindFirstDevice(&search, &info);
        if (!find) return out;
        do {
            const std::wstring name = info.szName;
            const bool audio = ((info.ulClassofDevice >> 8) & 0x1f) == 0x04;
            const bool sony = likelySonyName(name);
            if ((info.fRemembered || info.fAuthenticated) && (audio || sony)) {
                PairedHeadset h;
                h.address = formatAddress(info.Address.ullLong);
                h.name = toUtf8(name);
                h.connected = info.fConnected != FALSE;
                h.likelySony = sony;
                h.classOfDevice = info.ulClassofDevice;
                if (std::none_of(out.begin(), out.end(), [&](const PairedHeadset& o) { return o.address == h.address; }))
                    out.push_back(std::move(h));
            }
            info = BLUETOOTH_DEVICE_INFO{};
            info.dwSize = sizeof(info);
        } while (BluetoothFindNextDevice(find, &info));
        BluetoothFindDeviceClose(find);
        std::stable_sort(out.begin(), out.end(), [](const PairedHeadset& a, const PairedHeadset& b) {
            if (a.likelySony != b.likelySony) return a.likelySony;
            if (a.connected != b.connected) return a.connected;
            return a.name < b.name;
        });
        return out;
    }

    LocalAdapter localAdapter() override {
        LocalAdapter adapter;
        BLUETOOTH_FIND_RADIO_PARAMS params{sizeof(params)};
        HANDLE radio{};
        HBLUETOOTH_RADIO_FIND find = BluetoothFindFirstRadio(&params, &radio);
        if (!find) return adapter;
        BLUETOOTH_RADIO_INFO info{};
        info.dwSize = sizeof(info);
        if (BluetoothGetRadioInfo(radio, &info) == ERROR_SUCCESS) {
            adapter.present = true;
            adapter.name = toUtf8(info.szName);
            adapter.address = formatAddress(info.address.ullLong);
            if (const char* vendor = vendorName(info.manufacturer)) adapter.manufacturer = vendor;
            else {
                char text[24];
                std::snprintf(text, sizeof(text), "vendor 0x%04X", info.manufacturer);
                adapter.manufacturer = text;
            }
            adapter.subversion = info.lmpSubversion;
        }
        CloseHandle(radio);
        BluetoothFindRadioClose(find);
        return adapter;
    }

    ServiceProbe probeServices(const std::string& address) override {
        ServiceProbe probe;
        BTH_ADDR addr{};
        if (!parseAddress(address, addr)) { probe.error = "invalid address"; return probe; }
        std::string e1, e2;
        const int v1 = sdpLookup(addr, guidFromBytes(kServiceUuidV1), probe.v1Channel, e1);
        const int v2 = sdpLookup(addr, guidFromBytes(kServiceUuidV2), probe.v2Channel, e2);
        probe.queried = v1 >= 0 && v2 >= 0;
        probe.v1 = v1 == 1;
        probe.v2 = v2 == 1;
        probe.error = !e1.empty() ? e1 : e2;
        return probe;
    }

    std::unique_ptr<Transport> open(const std::string& address, Generation generation, const ServiceProbe& probe,
                                    std::string& error) override {
        BTH_ADDR addr{};
        if (!parseAddress(address, addr)) { error = "invalid address"; return nullptr; }
        SOCKET s = ::socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM);
        if (s == INVALID_SOCKET) { error = "socket " + std::to_string(WSAGetLastError()); return nullptr; }
        ULONG enable = TRUE;
        ::setsockopt(s, SOL_RFCOMM, SO_BTH_AUTHENTICATE, reinterpret_cast<const char*>(&enable), sizeof(enable));
        ::setsockopt(s, SOL_RFCOMM, SO_BTH_ENCRYPT, reinterpret_cast<const char*>(&enable), sizeof(enable));
        pending_.store(s);
        SOCKADDR_BTH sa{};
        sa.addressFamily = AF_BTH;
        sa.btAddr = addr;
        const int channel = generation == Generation::v1 ? probe.v1Channel : probe.v2Channel;
        if (channel > 0 && channel <= 30) sa.port = static_cast<ULONG>(channel);
        else sa.serviceClassId = guidFromBytes(generation == Generation::v1 ? kServiceUuidV1 : kServiceUuidV2);
        const int rc = ::connect(s, reinterpret_cast<const sockaddr*>(&sa), sizeof(sa));
        const int err = rc != 0 ? WSAGetLastError() : 0;
        // If cancelOpen() won the race it already closed the socket.
        if (pending_.exchange(INVALID_SOCKET) != s) { error = "cancelled"; return nullptr; }
        if (rc != 0) {
            error = std::string(generationName(generation)) + " connect " + std::to_string(err);
            ::closesocket(s);
            return nullptr;
        }
        return std::make_unique<RfcommTransport>(s);
    }

    void cancelOpen() override {
        const SOCKET s = pending_.exchange(INVALID_SOCKET);
        if (s != INVALID_SOCKET) ::closesocket(s);
    }

    std::string loadSetting(std::string_view key) override {
        const auto name = toWide(key);
        wchar_t buffer[512];
        DWORD size = sizeof(buffer);
        if (RegGetValueW(HKEY_CURRENT_USER, kRegistryPath, name.c_str(), RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS)
            return {};
        return toUtf8(buffer);
    }

    void saveSetting(std::string_view key, std::string_view value) override {
        const auto name = toWide(key);
        const auto data = toWide(value);
        RegSetKeyValueW(HKEY_CURRENT_USER, kRegistryPath, name.c_str(), REG_SZ, data.c_str(),
                        static_cast<DWORD>((data.size() + 1) * sizeof(wchar_t)));
    }

    std::uint64_t nowMs() override { return GetTickCount64(); }

private:
    std::atomic<SOCKET> pending_{INVALID_SOCKET};
};

std::mutex g_controllerMutex;
std::unique_ptr<Controller> g_controller;

} // namespace

Controller& sharedController() {
    std::lock_guard lock(g_controllerMutex);
    if (!g_controller) g_controller = std::make_unique<Controller>(std::make_unique<WindowsPlatform>());
    return *g_controller;
}

void installSharedController(std::unique_ptr<Controller> controller) {
    std::unique_ptr<Controller> previous;
    {
        std::lock_guard lock(g_controllerMutex);
        previous = std::move(g_controller);
        g_controller = std::move(controller);
    }
    previous.reset();
}

} // namespace sony::headphones

namespace sony {

std::wstring headphonesSummary() {
    const auto line = headphones::summaryLine(headphones::sharedController().snapshot());
    return headphones::toWide(line);
}

void shutdownHeadphones() {
    std::unique_ptr<headphones::Controller> doomed;
    {
        std::lock_guard lock(headphones::g_controllerMutex);
        doomed = std::move(headphones::g_controller);
    }
    doomed.reset();
}

} // namespace sony

#endif // _WIN32
