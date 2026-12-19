// output_udp.cpp
// UDP transport for the OpenTrack + JSON datagrams. Serialisation itself is pure
// (protocol.hpp); this file only owns the socket.
#include "sony_head_tracker/windows_prelude.hpp"

#include "sony_head_tracker/output_udp.hpp"

#include "sony_head_tracker/protocol.hpp"
#include "sony_head_tracker/osc.hpp"

#include <array>
#include <cstdint>
#include <string>

namespace sony {

UdpOutput::UdpOutput() {
    WSADATA data{};
    WSAStartup(MAKEWORD(2, 2), &data);
}
UdpOutput::~UdpOutput() {
    close();
    WSACleanup();
}

bool UdpOutput::open(std::string host, std::uint16_t port) {
    if (!port || port == 65535 || port == oscPort_ || port + 1 == oscPort_)
        return false;
    close();
    socket_ = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (socket_ == INVALID_SOCKET)
        return false;
    destination_.sin_family = AF_INET;
    destination_.sin_port = htons(port);
    if (inet_pton(AF_INET, host.c_str(), &destination_.sin_addr) != 1) {
        close();
        return false;
    }
    // The JSON datagram always goes to port+1; precompute its address once.
    jsonDestination_ = destination_;
    jsonDestination_.sin_port = htons(static_cast<u_short>(port + 1));
    port_ = port;
    return true;
}

void UdpOutput::setDeviceLabel(std::wstring_view name) {
    if (name.empty()) {
        deviceJson_ = "null";
        return;
    }
    const auto bytes = WideCharToMultiByte(CP_UTF8, 0, name.data(), static_cast<int>(name.size()), nullptr,
                                           0, nullptr, nullptr);
    std::string utf8(bytes > 0 ? static_cast<std::size_t>(bytes) : 0, '\0');
    if (bytes > 0)
        WideCharToMultiByte(CP_UTF8, 0, name.data(), static_cast<int>(name.size()), utf8.data(), bytes,
                            nullptr, nullptr);
    deviceJson_ = jsonEscapeString(utf8);
}

void UdpOutput::send(const MotionSample &s) {
    if (socket_ == INVALID_SOCKET)
        return;
    bool sent = false;
    auto emit = [&](const void *data, size_t n, const sockaddr_in &to) {
        if (sendto(socket_, static_cast<const char *>(data), static_cast<int>(n), 0,
                   reinterpret_cast<const sockaddr *>(&to), sizeof(to)) == SOCKET_ERROR)
            ++errors_;
        else
            sent = true;
    };
    if (openTrack_) {
        auto pose = toOpenTrackPose(s);
        for (size_t i = 3; i < 6; i++)
            pose[i] = response(pose[i], gain_, deadZone_);
        emit(pose.data(), sizeof(pose), destination_);
    }
    if (json_) {
        toJsonTo(jsonBuffer_, s, deviceJson_);
        emit(jsonBuffer_.data(), jsonBuffer_.size(), jsonDestination_);
    }
    if (oscPort_) {
        auto dest = destination_;
        dest.sin_port = htons(oscPort_);
        const auto bytes = oscYpr(s);
        emit(bytes.data(), bytes.size(), dest);
    }
    if (sent)
        ++packetsSent_;
}

bool UdpOutput::setOscPort(std::uint16_t port) {
    if (port && port_ && (port == port_ || port == port_ + 1))
        return false;
    oscPort_ = port;
    return true;
}
void UdpOutput::setOutputs(bool ot, bool json) {
    openTrack_ = ot;
    json_ = json;
}

void UdpOutput::close() {
    if (socket_ != INVALID_SOCKET) {
        closesocket(socket_);
        socket_ = INVALID_SOCKET;
    }
}

} // namespace sony
