#include "platform.hpp"
#import <Foundation/Foundation.h>
#import <IOBluetooth/IOBluetooth.h>
#include <algorithm>
#include <chrono>

@interface SHTChannelReceiver : NSObject <IOBluetoothRFCOMMChannelDelegate> {
  @public
    std::mutex lock;
    std::deque<std::uint8_t> incoming;
    std::atomic<bool> ended;
}
@end

@implementation SHTChannelReceiver
- (void)rfcommChannelClosed:(IOBluetoothRFCOMMChannel *)channel {
    ended = true;
}
- (void)rfcommChannelData:(IOBluetoothRFCOMMChannel *)channel
                     data:(void *)dataPointer
                   length:(size_t)length {
    std::lock_guard guard(lock);
    if (length + incoming.size() > 65536) {
        ended = true;
        return;
    }
    const auto *bytes = static_cast<const std::uint8_t *>(dataPointer);
    incoming.insert(incoming.end(), bytes, bytes + length);
}
@end

namespace sony::headphones {
namespace {
class MacTransport final : public Transport {
  public:
    SHTChannelReceiver *receiver = [SHTChannelReceiver new];
    IOBluetoothRFCOMMChannel *channel = nil;
    ~MacTransport() override {
        @autoreleasepool {
            [channel setDelegate:nil];
            [channel closeChannel];
        }
    }
    void close() override { receiver->ended = true; }
    int send(const std::uint8_t *bytes, size_t n) override {
        @autoreleasepool {
            if (receiver->ended)
                return -1;
            auto count = static_cast<UInt16>(std::min<size_t>(n, [channel getMTU]));
            if (!count)
                return -1;
            return [channel writeSync:const_cast<uint8_t *>(bytes) length:count] == kIOReturnSuccess
                       ? int(count)
                       : -1;
        }
    }
    int receive(std::uint8_t *bytes, size_t n, int ms) override {
        using namespace std::chrono;
        auto until = steady_clock::now() + milliseconds(ms);
        do {
            if (receiver->ended)
                return -1;
            {
                std::lock_guard guard(receiver->lock);
                auto &q = receiver->incoming;
                if (!q.empty()) {
                    auto count = std::min(q.size(), n);
                    std::copy_n(q.begin(), count, bytes);
                    q.erase(q.begin(), q.begin() + count);
                    return static_cast<int>(count);
                }
            }
            @autoreleasepool {
                CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, true);
            }
        } while (steady_clock::now() < until);
        return 0;
    }
};

IOBluetoothDevice *findDevice(const std::string &address) {
    for (IOBluetoothDevice *d in [IOBluetoothDevice pairedDevices])
        if ([d isConnected] && [d addressString] && address == [[d addressString] UTF8String])
            return d;
    return nil;
}
int channelId(IOBluetoothDevice *d, const std::array<uint8_t, 16> &bytes) {
    auto uuid = [IOBluetoothSDPUUID uuidWithBytes:bytes.data() length:16];
    auto record = [d getServiceRecordForUUID:uuid];
    BluetoothRFCOMMChannelID port = 0;
    return record && [record getRFCOMMChannelID:&port] == kIOReturnSuccess ? port : 0;
}
class MacPlatform final : public ConsolePlatform {
  public:
    std::vector<PairedHeadset> pairedHeadsets() override {
        std::vector<PairedHeadset> list;
        @autoreleasepool {
            for (IOBluetoothDevice *d in [IOBluetoothDevice pairedDevices]) {
                if (![d isConnected] || ![d addressString])
                    continue;
                NSString *name = [d nameOrAddress];
                list.push_back({[[d addressString] UTF8String],
                                name ? std::string([name UTF8String] ?: "") : std::string(), true,
                                false, 0});
            }
        }
        return list;
    }
    LocalAdapter localAdapter() override { return {}; }
    ServiceProbe probeServices(const std::string &address) override {
        ServiceProbe p;
        @autoreleasepool {
            auto d = findDevice(address);
            if (!d)
                return p;
            p.queried = true;
            p.v1Channel = channelId(d, kServiceUuidV1);
            p.v2Channel = channelId(d, kServiceUuidV2);
            p.v1 = p.v1Channel != 0;
            p.v2 = p.v2Channel != 0;
        }
        return p;
    }
    std::unique_ptr<Transport> open(const std::string &address, Generation g, const ServiceProbe &p,
                                    std::string &error) override {
        @autoreleasepool {
            error = "No usable Sony RFCOMM service. Reconnect the paired headset and try again.";
            auto d = findDevice(address);
            auto port =
                static_cast<BluetoothRFCOMMChannelID>(g == Generation::v1 ? p.v1Channel : p.v2Channel);
            if (!d || !port)
                return {};
            auto t = std::make_unique<MacTransport>();
            IOBluetoothRFCOMMChannel *channel = nil;
            if ([d openRFCOMMChannelSync:&channel withChannelID:port
                                delegate:t->receiver] != kIOReturnSuccess)
                return {};
            t->channel = channel;
            return t;
        }
    }
};
} // namespace
std::unique_ptr<Platform> consolePlatform() { return std::make_unique<MacPlatform>(); }
} // namespace sony::headphones
