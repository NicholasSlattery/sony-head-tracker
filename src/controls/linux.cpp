#include "platform.hpp"
#include <bluetooth/bluetooth.h>
#include <bluetooth/rfcomm.h>
#include <bluetooth/sdp.h>
#include <bluetooth/sdp_lib.h>
#include <gio/gio.h>
#include <poll.h>
#include <unistd.h>
#include <sys/socket.h>
#include <algorithm>
#include <cerrno>

namespace sony::headphones {
namespace {
class Rfcomm final : public Transport {
    int fd;

  public:
    explicit Rfcomm(int f) : fd(f) {}
    ~Rfcomm() override { ::close(fd); }
    void close() override { ::shutdown(fd, SHUT_RDWR); }
    int send(const std::uint8_t *data, size_t n) override {
        return static_cast<int>(::send(fd, data, n, MSG_NOSIGNAL));
    }
    int receive(std::uint8_t *data, size_t n, int ms) override {
        pollfd f{fd, POLLIN, 0};
        int status = poll(&f, 1, ms);
        if (status <= 0)
            return status;
        auto count = recv(fd, data, n, 0);
        return count > 0 ? static_cast<int>(count) : -1;
    }
};

int channel(sdp_session_t *session, const std::array<uint8_t, 16> &id) {
    uuid_t uuid{};
    sdp_uuid128_create(&uuid, id.data());
    uint32_t range = 0x0000ffff;
    auto search = sdp_list_append(nullptr, &uuid);
    auto attrs = sdp_list_append(nullptr, &range);
    sdp_list_t *records = nullptr;
    int result = 0;
    if (sdp_service_search_attr_req(session, search, SDP_ATTR_REQ_RANGE, attrs, &records) == 0) {
        for (auto node = records; node; node = node->next) {
            auto record = static_cast<sdp_record_t *>(node->data);
            sdp_list_t *protocols = nullptr;
            if (!sdp_get_access_protos(record, &protocols)) {
                int port = sdp_get_proto_port(protocols, RFCOMM_UUID);
                if (port > 0 && port <= 30)
                    result = port;
                for (auto l = protocols; l; l = l->next)
                    sdp_list_free(static_cast<sdp_list_t *>(l->data), nullptr);
                sdp_list_free(protocols, nullptr);
            }
            sdp_record_free(record);
        }
    }
    sdp_list_free(records, nullptr);
    sdp_list_free(search, nullptr);
    sdp_list_free(attrs, nullptr);
    return result;
}
class Bluez final : public ConsolePlatform {
    LocalAdapter local;

  public:
    std::vector<PairedHeadset> pairedHeadsets() override {
        std::vector<PairedHeadset> devices;
        auto *bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, nullptr, nullptr);
        if (!bus)
            return devices;
        auto *result = g_dbus_connection_call_sync(
            bus, "org.bluez", "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", nullptr,
            G_VARIANT_TYPE("(a{oa{sa{sv}}})"), G_DBUS_CALL_FLAGS_NONE, 3000, nullptr, nullptr);
        g_object_unref(bus);
        if (!result)
            return devices;
        auto *objects = g_variant_get_child_value(result, 0);
        GVariantIter iter;
        g_variant_iter_init(&iter, objects);
        const char *path;
        GVariant *interfaces;
        while (g_variant_iter_next(&iter, "{&o@a{sa{sv}}}", &path, &interfaces)) {
            auto *props = g_variant_lookup_value(interfaces, "org.bluez.Device1", G_VARIANT_TYPE_VARDICT);
            if (props) {
                gboolean paired = FALSE, connected = FALSE;
                const char *address = nullptr;
                const char *name = "";
                g_variant_lookup(props, "Paired", "b", &paired);
                g_variant_lookup(props, "Connected", "b", &connected);
                g_variant_lookup(props, "Alias", "&s", &name);
                g_variant_lookup(props, "Address", "&s", &address);
                if (address && paired && connected)
                    devices.push_back({address, name, true, false, 0});
                g_variant_unref(props);
            }
            auto *adapter =
                g_variant_lookup_value(interfaces, "org.bluez.Adapter1", G_VARIANT_TYPE_VARDICT);
            if (adapter) {
                const char *address = nullptr;
                if (g_variant_lookup(adapter, "Address", "&s", &address)) {
                    local.address = address;
                    local.present = true;
                }
                g_variant_unref(adapter);
            }
            g_variant_unref(interfaces);
        }
        g_variant_unref(objects);
        g_variant_unref(result);
        return devices;
    }
    LocalAdapter localAdapter() override { return local; }
    ServiceProbe probeServices(const std::string &address) override {
        ServiceProbe probe;
        bdaddr_t any{}, target{};
        if (str2ba(address.c_str(), &target) != 0)
            return probe;
        if (auto *session = sdp_connect(&any, &target, 0)) {
            probe.queried = true;
            probe.v1Channel = channel(session, kServiceUuidV1);
            probe.v1 = probe.v1Channel > 0;
            probe.v2Channel = channel(session, kServiceUuidV2);
            probe.v2 = probe.v2Channel > 0;
            sdp_close(session);
        }
        return probe;
    }
    std::unique_ptr<Transport> open(const std::string &address, Generation generation,
                                    const ServiceProbe &p, std::string &error) override {
        error = "No usable Sony RFCOMM service on this device.";
        int port = generation == Generation::v1 ? p.v1Channel : p.v2Channel;
        if (!port)
            return {};
        sockaddr_rc remote{};
        remote.rc_family = AF_BLUETOOTH;
        remote.rc_channel = static_cast<uint8_t>(port);
        if (str2ba(address.c_str(), &remote.rc_bdaddr))
            return {};
        int fd = socket(AF_BLUETOOTH, SOCK_STREAM | SOCK_CLOEXEC, BTPROTO_RFCOMM);
        if (fd < 0)
            return {};
        timeval timeout{5, 0};
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
        if (::connect(fd, reinterpret_cast<sockaddr *>(&remote), sizeof(remote)) != 0) {
            ::close(fd);
            return {};
        }
        return std::make_unique<Rfcomm>(fd);
    }
};
} // namespace
std::unique_ptr<Platform> consolePlatform() { return std::make_unique<Bluez>(); }
} // namespace sony::headphones
