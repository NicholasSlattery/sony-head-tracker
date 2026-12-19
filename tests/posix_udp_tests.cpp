// posix_udp_tests.cpp
// Loopback tests for the POSIX UDP transport shared by macOS and Linux: the
// OpenTrack, JSON and OSC outputs fan out independently, each can be disabled,
// and the OSC port may not collide with the OpenTrack/JSON pair.
#include "test_framework.hpp"

#include "sony_head_tracker/output_udp.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cstdint>
#include <cstring>

using namespace sony;

namespace {

struct Receiver {
    int fd{-1};
    std::uint16_t port{};
    Receiver() {
        fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        ::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a));
        socklen_t len = sizeof(a);
        ::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len);
        port = ntohs(a.sin_port);
    }
    ~Receiver() { if (fd >= 0) ::close(fd); }
    Receiver(const Receiver&) = delete;
    Receiver& operator=(const Receiver&) = delete;
    // Returns the datagram size, or -1 when nothing arrives within the timeout.
    long receive(unsigned char* buffer, std::size_t size, int timeoutMs = 300) const {
        pollfd p{fd, POLLIN, 0};
        if (::poll(&p, 1, timeoutMs) <= 0) return -1;
        return static_cast<long>(::recv(fd, buffer, size, 0));
    }
};

MotionSample samplePose() {
    MotionSample s;
    s.euler = {30.0, -10.0, 5.0};
    return s;
}

} // namespace

TEST(posix_udp_sends_osc_ypr_as_big_endian_floats) {
    Receiver osc;
    UdpOutput udp;
    // Base port far from the receiver's ephemeral port.
    const std::uint16_t base = osc.port > 20000 ? 15000 : 25000;
    CHECK(udp.open("127.0.0.1", base));
    CHECK(udp.setOscPort(osc.port));
    udp.setOutputs(false, false);
    udp.send(samplePose());
    std::array<unsigned char, 64> buffer{};
    const long n = osc.receive(buffer.data(), buffer.size());
    CHECK(n == 28);
    CHECK(std::memcmp(buffer.data(), "/ypr\0\0\0\0,fff\0\0\0\0", 16) == 0);
    std::uint32_t bits = (std::uint32_t{buffer[16]} << 24) | (std::uint32_t{buffer[17]} << 16)
        | (std::uint32_t{buffer[18]} << 8) | buffer[19];
    float yaw;
    std::memcpy(&yaw, &bits, sizeof(yaw));
    CHECK_NEAR(yaw, 30.0, 1e-5);
    CHECK(udp.packetsSent() == 1);
}

TEST(posix_udp_disabled_outputs_send_nothing) {
    Receiver openTrack;
    UdpOutput udp;
    CHECK(udp.open("127.0.0.1", openTrack.port));
    udp.setOutputs(false, false);
    udp.send(samplePose());
    std::array<unsigned char, 64> buffer{};
    CHECK(openTrack.receive(buffer.data(), buffer.size(), 100) == -1);
    CHECK(udp.packetsSent() == 0);
    udp.setOutputs(true, false);
    udp.send(samplePose());
    CHECK(openTrack.receive(buffer.data(), buffer.size()) == 48);
}

TEST(posix_udp_rejects_osc_port_collisions) {
    UdpOutput udp;
    CHECK(udp.open("127.0.0.1", 4242));
    CHECK(!udp.setOscPort(4242));
    CHECK(!udp.setOscPort(4243));
    CHECK(udp.setOscPort(9000));
    CHECK(!udp.open("127.0.0.1", 8999));   // JSON would land on the OSC port
    CHECK(udp.open("127.0.0.1", 4242));
    CHECK(udp.setOscPort(0));
}
