// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The Linux hidraw implementation of UsbDeviceGateway: the USB-direct claim
// path for HID gamepads.
//
// Unlike Windows, hidraw hands back the raw report descriptor (HIDIOCGRDESC),
// so generic pads decode through the canonical core/input/UsbHidLayout parser
// rather than a preparsed-data approximation of it. Xbox-class pads are still
// out of reach here, but for a different reason than on Windows: xpad binds
// them as evdev-only and publishes no hidraw node, so they stay on the SDL
// path.
//
// Claiming requires read/write on /dev/hidraw*, which most distributions leave
// root-only; SteamOS tags every hidraw node uaccess itself, so there a claim
// needs no rule of ours. Elsewhere packaging/udev/70-dish-hidraw.rules grants
// the `input` group access to the supported models, and without it every claim
// fails PermissionDenied and the FSM keeps the pad on SDL. Enumeration
// therefore never touches the node: it reads
// the world-readable sysfs attributes instead, so a pad the user cannot open
// still enumerates and the missing rule surfaces as that claim failure rather
// than as a device that silently never appears.

#pragma once

#include "source/usb/UsbDeviceGateway.h"

#include "core/Bits.h"
#include "core/controllerdb/PadModel.h"
#include "core/diagnostics/ReportCapture.h"
#include "core/diagnostics/UsbDescriptors.h"
#include "core/input/UsbHidLayout.h"
#include "core/input/UsbReportParsers.h"
#include "core/thread/TrackedMutex.h"

#include <atomic>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace dish::source {
class PriorityRequester;
} // namespace dish::source

namespace dish::source::usb {

namespace detail {

// The bus/vendor/product a hidraw node's parent HID device publishes in its
// sysfs uevent as HID_ID=<bus>:<vendor>:<product> — the same three fields
// HIDIOCGRAWINFO returns, but readable without opening the node.
// core/input/HidTransport reads the same line for its bus-only Bluetooth
// classification; enumeration needs the vendor and product too.
struct HidIds {
    std::uint32_t bus = 0;
    std::uint32_t vendorId = 0;
    std::uint32_t productId = 0;
};

// The value of `key=` in a uevent's KEY=VALUE text; empty when the key is absent.
inline std::string ueventValue(std::string_view uevent, std::string_view key) {
    for (std::size_t pos = 0; pos < uevent.size();) {
        std::size_t end = uevent.find('\n', pos);
        if (end == std::string_view::npos) { end = uevent.size(); }
        const std::string_view line = uevent.substr(pos, end - pos);
        if (line.rfind(key, 0) == 0 && line.size() > key.size() && line[key.size()] == '=') {
            return std::string(line.substr(key.size() + 1));
        }
        pos = end + 1;
    }
    return {};
}

// nullopt unless all three hex fields are there and well-formed, so a device
// whose identity cannot be read is skipped rather than guessed at.
inline std::optional<HidIds> parseHidIds(std::string_view uevent) {
    const std::string value = ueventValue(uevent, "HID_ID");
    std::string_view rest(value);
    const auto next = [&rest](std::uint32_t& out) {
        const std::size_t sep = rest.find(':');
        const std::string_view token = rest.substr(0, sep);
        // The end of the token is spelled out at the call rather than through a
        // local: from_chars takes a (first, last) pair, so the token's size is
        // what bounds the parse, and nothing here ever treats token.data() as a
        // C string. Reading the two together is also what tells a reader (and
        // the linter) that the pointer never travels without its length.
        const auto res = std::from_chars(token.data(), token.data() + token.size(), out, 16);
        rest = sep == std::string_view::npos ? std::string_view{} : rest.substr(sep + 1);
        return res.ec == std::errc{} && res.ptr == token.data() + token.size();
    };
    HidIds ids;
    if (!next(ids.bus) || !next(ids.vendorId) || !next(ids.productId)) { return std::nullopt; }
    return ids;
}

constexpr std::uint16_t kUsagePageGenericDesktop = 0x01;
constexpr std::uint16_t kUsageJoystick = 0x04;
constexpr std::uint16_t kUsageGamepad = 0x05;
// The Steam Controller's game interface is vendor-defined HID with no gamepad
// usages, so it is admitted by model rather than by shape.
constexpr std::uint16_t kUsagePageVendor = 0xFF00;

// The top-level application collection's usage page + usage, which is what the
// admission rule keys on. Walks short items only; a long item (0xFE) ends the
// scan because nothing we admit uses one.
inline std::vector<std::pair<std::uint16_t, std::uint16_t>> topLevelUsages(const std::uint8_t* desc,
                                                                           std::size_t len) {
    std::vector<std::pair<std::uint16_t, std::uint16_t>> found;
    std::uint32_t page = 0;
    std::uint32_t usage = 0;
    bool sawUsage = false;
    int depth = 0;
    for (std::size_t i = 0; i < len;) {
        const std::uint8_t prefix = desc[i];
        if (prefix == 0xFE) { return found; }
        const std::uint8_t tag = bits::lowByte(bits::u32(prefix) & 0xFCU);
        std::uint8_t size = bits::lowByte(bits::u32(prefix) & 0x03U);
        if (size == 3) { size = 4; }
        if (i + 1 + size > len) { return found; }
        std::uint32_t data = 0;
        for (std::uint8_t b = 0; b < size; b++) {
            data |= bits::u32(desc[i + 1 + b]) << (8U * bits::u32(b));
        }
        switch (tag) {
        case 0x04: // Usage Page (global): survives Main items.
            page = data;
            break;
        case 0x08: // Usage (local)
            if (!sawUsage) {
                usage = data;
                sawUsage = true;
            }
            break;
        case 0xA0: // Collection
            // Application collections only at depth 0: a nested one describes a
            // part of the enclosing device, not a device of its own.
            if (depth == 0 && data == 0x01) {
                found.emplace_back(static_cast<std::uint16_t>(page),
                                   static_cast<std::uint16_t>(usage));
            }
            ++depth;
            sawUsage = false;
            usage = 0;
            break;
        case 0xC0: // End Collection
            if (depth > 0) { --depth; }
            sawUsage = false;
            usage = 0;
            break;
        case 0x80: // Input
        case 0x90: // Output
        case 0xB0: // Feature
            // Locals are consumed by the Main item that follows them, so a
            // Usage spent here must not decide the next collection's identity.
            sawUsage = false;
            usage = 0;
            break;
        default:
            break;
        }
        i += 1u + size;
    }
    return found;
}

// The 2015 Steam Controller's game interface is on page 0xFF00. The 2026 pad's
// is taken to be anywhere on the vendor-defined pages (0xFF00 to 0xFFFF), which
// no pad has confirmed yet: SDL reads it without looking at the page.
inline bool collectionMatchesParser(std::uint16_t page, std::uint16_t usage,
                                    input::usbparse::HidParser parser) {
    if (parser == input::usbparse::HidParser::SteamController) { return page == kUsagePageVendor; }
    if (parser == input::usbparse::HidParser::SteamTriton) { return page >= kUsagePageVendor; }
    return page == kUsagePageGenericDesktop && (usage == kUsageGamepad || usage == kUsageJoystick);
}

// ANY top-level application collection may be the parser's, because hidraw
// publishes one node per USB interface and an interface may declare several.
// Windows never had to care: its HID stack gives each top-level collection its
// own device path, so WinHidGateway is handed the gamepad one directly.
inline bool admitsParser(const std::uint8_t* desc, std::size_t len,
                         input::usbparse::HidParser parser) {
    for (const auto& [page, usage] : topLevelUsages(desc, len)) {
        if (collectionMatchesParser(page, usage, parser)) { return true; }
    }
    return false;
}

} // namespace detail

class HidrawGateway : public UsbDeviceGateway {
  public:
    // What each claim's read thread asks for its priority through as it starts (none asks for
    // nothing), and what a pad's model is resolved through when it attaches (none resolves with no
    // database). Fixed for the gateway's life; both outlive it.
    explicit HidrawGateway(const PriorityRequester* priority = nullptr,
                           const dish::controllerdb::PadModelResolver* models = nullptr);
    ~HidrawGateway() override;

    std::vector<UsbDeviceInfo> enumerate() override;
    ClaimResult claim(const UsbDeviceInfo& device,
                      std::function<void(const UsbReport&)> onReport) override;
    void releaseClaim(int syntheticId) override;
    bool isClaimAlive(int syntheticId) const override;
    bool isPadLinked(int syntheticId) const override;
    std::int64_t completionCount(int syntheticId) const override;
    std::int64_t decodedCount(int syntheticId) const override;
    bool writeOutputReport(int syntheticId, const std::uint8_t* data, std::size_t len) override;
    std::unique_ptr<HidReportWriter> openReportWriter(int syntheticId) override;
    bool setPadMicMuted(int syntheticId, bool muted) override;
    bool setTrackpadPick(int syntheticId, input::usbparse::TrackpadPick pick) override;
    bool armCapture(int syntheticId) override;
    std::vector<diagnostics::CapturedReport> capturedReports(int syntheticId) const override;

    // Off-main-thread hidraw hotplug & scan monitor (Linux NETLINK_KOBJECT_UEVENT).
    // Performs one initial scan on startup and rescans on USB/hidraw kernel uevents
    // (or explicit requestScan()), delivering each snapshot to `onScan` on the worker
    // thread. Never scans /sys/class/hidraw on the GUI thread.
    using ScanCallback = std::function<void(std::vector<UsbDeviceInfo>)>;
    void startHotplugMonitor(ScanCallback onScan);
    void stopHotplugMonitor();
    void requestScan();

  private:
    struct Claimed {
        std::string node;
        int fd = -1;
        // eventfd signalled by releaseClaim() to wake ::poll() immediately instead of
        // blocking the caller up to the poll timeout.
        int wakeFd = -1;
        std::thread reader;
        // Whether the reader keeps reading, and whether a capture is armed: the one word it loads
        // per report.
        diagnostics::ReadLoopWord loop;
        // Fixed with the claim, before anything can arm it.
        diagnostics::ReportCapture capture;
        // Cleared by the reader as it exits, whatever ended it.
        std::atomic<bool> alive{true};
        // Whether a controller is there: from the claim for a model's own pad, and for a
        // receiver's slot from its controller's connect event or first report until its
        // disconnect event. Written by the reader, read by isPadLinked.
        std::atomic<bool> linked{true};
        std::atomic<std::int64_t> completions{0};
        std::atomic<std::int64_t> decoded{0};
        std::function<void(const UsbReport&)> onReport;
        int vendorId = 0;
        int productId = 0;
        // Reader-thread-only: the reader is sole owner once started and is
        // joined before this is destroyed, so neither needs a lock.
        input::usbparse::HidParser parser = input::usbparse::HidParser::None;
        input::usbparse::StickAutoRangeState sticks;
        input::usbhid::HidLayout layout;
        // The DualSense mic-mute latch. Atomics, because it is the one piece
        // of decode state a second thread touches: the read loop flips it on
        // the button edge, setPadMicMuted overwrites it when the user toggles
        // mute in the UI, and both must land on the wire's next report.
        input::usbparse::MicMuteLatch micMute;
        // The slot's trackpad pick, written by setTrackpadPick on the app thread
        // and copied into `sticks` by the read loop before each decode: one
        // relaxed load per report, no lock.
        std::atomic<std::uint8_t> trackpadPick{
            static_cast<std::uint8_t>(input::usbparse::TrackpadPick::Stick)};
        // Serialises writers against each other. The reader is untouched: a
        // hidraw fd carries independent read and write paths, so an OUT report
        // never waits on the blocking read.
        // Claimed hidraw output writes are single-writer (handshake before
        // publishing, then exclusively the claim's OutputWorker), so no mutex
        // is held across blocking hidraw I/O.

        ~Claimed();
    };

    // The live claim for an id, or null. Looked up under mtx_, used after it.
    Claimed* claimedFor(int syntheticId) const;
    void readLoop(Claimed* c);
    // readLoop's two decisions about one report: whether it was a dongle event rather than input,
    // and which decoder reads it. Neither arm writes to the pad: the read thread only says
    // whether a controller is there.
    bool handleSteamWirelessEvent(Claimed* c, const std::uint8_t* data, std::size_t len);
    void controllerArrived(Claimed* c);
    void controllerLeft(Claimed* c);
    static bool decodeOneReport(Claimed* c, const std::uint8_t* data, std::size_t len,
                                input::usbparse::ParsedReport& parsed);

    // The hardware an admitted node's attach read, read now if the attach is new.
    const diagnostics::UsbHardwareFacts& hardwareFor(const std::string& attach,
                                                     const std::string& hidrawName,
                                                     const std::vector<std::uint8_t>& descriptor);
    void hotplugLoop(const ScanCallback& onScan);

    // Negative and decreasing, mirroring the android synthetic-id space so they
    // never collide with positive SDL ids.
    std::atomic<int> nextSyntheticId_{-1000};
    const PriorityRequester* const priority_;
    const dish::controllerdb::PadModelResolver* const resolver_;
    // enumerate()'s own, by the HID device's name: the model each attach pinned, and the hardware
    // read for it once it was admitted. Protected by enumMtx_ because the hotplug worker runs
    // enumerate() off the GUI thread while trackPresent() may still call it synchronously.
    mutable thread::TrackedMutex enumMtx_{"hid.enum"};
    dish::controllerdb::ModelPins pins_;
    std::map<std::string, diagnostics::UsbHardwareFacts> hardware_;

    // Off-main-thread NETLINK_KOBJECT_UEVENT hotplug monitor state.
    std::atomic<bool> monitorRunning_{false};
    std::atomic<bool> monitorScanRequested_{false};
    int monitorWakeFd_ = -1;
    std::thread monitorThread_;

    mutable thread::TrackedMutex mtx_{"hid.claims"};
    std::map<int, std::unique_ptr<Claimed>> claimed_;
};

} // namespace dish::source::usb
