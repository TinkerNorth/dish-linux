// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The IO boundary the USB-direct claim driver talks to. The seam exists so the
// FSM and the driver can be tested against a fake device with no real USB or HID
// IO, while production swaps in HidrawGateway.
//
// IO only, no domain state beyond an in-flight claim. The decision of when to
// claim, release or bind belongs to the pure reducer.

#pragma once

#include "core/Bits.h"
#include "core/controllerdb/ExpectCheck.h"
#include "core/controllerdb/PadModel.h"
#include "core/diagnostics/ReportCapture.h"
#include "core/diagnostics/UsbDescriptors.h"
#include "core/input/SteamTrackpads.h"
#include "core/input/UsbOutputReports.h"
#include "core/input/UsbReportParsers.h"
#include "core/reducer/DirectClaimFailure.h"
#include "source/usb/HidReportWriter.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dish::source::usb {

// A gamepad-shaped USB device the gateway found (one interrupt-IN endpoint on a
// HID or vendor-specific interface). Mirrors the fields android reads off
// UsbDevice + the chosen interrupt-IN endpoint.
struct UsbDeviceInfo {
    int vendorId = 0;
    int productId = 0;
    std::string name;             // friendly/product name (or the device path).
    int interfaceNumber = 0;      // the claimed interface's number; a receiver's slot.
    int endpointInMaxPacket = 64; // interrupt-IN wMaxPacketSize.
    int endpointInInterval = 1;   // interrupt-IN bInterval.
    bool hasOutEndpoint = false;  // an interrupt-OUT endpoint exists (for rumble).
    bool hasImu = false;          // the model carries a gyro/accel (DualSense/DS4).
    // The physical device the pad rides, as the gateway names it: one name for every interface of
    // a device and another for each device of the same model, unchanged while it stays plugged in.
    std::string devicePath;
    // The hardware facts Diagnostics and the bundle show (docs/diagnostics-bundle.md): the USB
    // device's own product and manufacturer strings, and the claimed interface's endpoint
    // addresses as sysfs lists them (-1 where it has none, or sysfs was not read), which are what
    // the record's `expect` is checked against.
    std::string product;
    std::string manufacturer;
    bool endpointsRead = false;
    int endpointInAddress = -1;
    int endpointOutAddress = -1;
    // Read once, when the gateway first enumerated the pad, and carried unchanged while it stays:
    // the model it resolved to, which every later decision about the pad reads, and its
    // descriptors.
    dish::controllerdb::PadModel model;
    diagnostics::UsbHardwareFacts hardware;

    int vpKey() const { return bits::packHigh16Low16(vendorId, productId); }
    dish::controllerdb::ObservedHardware observedEndpoints() const;
};

// The result of opening + claiming a device's interface and bringing up its
// read loop. On success a synthetic device id (negative, like android's) is
// handed back; on failure the cause + whether the framework interface was
// stolen (so the FSM knows if it must wait for re-enumeration).
struct ClaimResult {
    bool ok = false;
    int syntheticId = 0;                                                    // valid iff ok.
    reducer::DirectClaimFailure reason = reducer::DirectClaimFailure::Busy; // valid iff !ok.
    bool frameworkStolen = false;                                           // valid iff !ok.
    // Valid iff ok: the DualSense firmware-info report the claim read, which picks the pad's
    // rumble mode. Unread for every other family, and for a pad that did not answer, which keeps
    // the original mode.
    input::usbout::Ds5FirmwareInfo ds5Firmware{};

    static ClaimResult success(int syntheticId, input::usbout::Ds5FirmwareInfo ds5Firmware = {}) {
        return ClaimResult{true, syntheticId, {}, false, ds5Firmware};
    }
    static ClaimResult fail(reducer::DirectClaimFailure reason, bool frameworkStolen) {
        return ClaimResult{false, 0, reason, frameworkStolen, {}};
    }
};

// What a claim's read loop hands up besides decoded reports: a receiver slot's
// controller arriving or leaving. Such a report carries no input. The manager
// has the slot's output worker quiet a controller that arrived, so the read
// thread never writes to a pad; for one that left it publishes a blank input
// and forgets the controller's readings.
enum class PadLinkEvent : std::uint8_t {
    None,
    ControllerArrived,
    ControllerLeft,
};

// A decoded controller report from the claimed device's read loop, already
// normalised to the XUSB axis/trigger scale (the gateway owns the per-model HID
// report parse via core/input/UsbReportParsers). `wButtons` is the XUSB button
// word the decoders emit directly (GamepadButtonLayouts kXusb* bits) — the driver
// publishes it straight to GamepadInputProcessor with NO further conversion, so
// the decode->publish path stays allocation-free. The IMU + touchpad fields carry
// the in-band motion / touchpad surface for the pads that have them (DS4 /
// DualSense / Switch Pro); `motionValid` / `touchpadValid` gate whether the
// manager forwards a MOTION / TOUCHPAD packet for this report.
struct UsbReport {
    // A link event rather than a report, when not None; every other field is then blank.
    PadLinkEvent linkEvent = PadLinkEvent::None;

    std::uint16_t wButtons = 0;   // XUSB button bits (already mapped by the decoder).
    std::uint32_t extButtons = 0; // The protocol 4 extended-buttons word.
    std::uint8_t lt = 0;
    std::uint8_t rt = 0;
    std::int16_t lx = 0;
    std::int16_t ly = 0;
    std::int16_t rx = 0;
    std::int16_t ry = 0;

    // IMU (wire int16 scale). Forwarded as MSG_MOTION only when motionValid.
    bool motionValid = false;
    std::int16_t gyroX = 0;
    std::int16_t gyroY = 0;
    std::int16_t gyroZ = 0;
    std::int16_t accelX = 0;
    std::int16_t accelY = 0;
    std::int16_t accelZ = 0;

    // Touchpad (DS4 / DualSense). Forwarded as MSG_TOUCHPAD only when touchpadValid.
    bool touchpadValid = false;
    bool finger0Active = false;
    std::uint8_t finger0Id = 0;
    std::int16_t finger0X = 0;
    std::int16_t finger0Y = 0;
    bool finger1Active = false;
    std::uint8_t finger1Id = 0;
    std::int16_t finger1X = 0;
    std::int16_t finger1Y = 0;
    bool touchpadButton = false;
    // The pointer frame's right button and wheel: a Steam Controller's trackpads
    // composed as a mouse (usbparse::routeSteamTrackpads).
    bool touchpadRightButton = false;
    std::int16_t touchpadScrollV = 0;

    // The decoder's mic-mute LATCH state (DualSense only; false elsewhere).
    // Already folded into wButtons as kXusbMicMute by the decoder — this field
    // exists so the driver can mirror the state up as an edge without
    // re-reading button bits.
    bool micMuted = false;

    // The pad's own charge, where the family's report carries it
    // (usbparse::kPadBattery*). Mirrored up on change like the mute latch.
    bool batteryValid = false;
    std::uint8_t batteryLevel = 0xFF;
    std::uint8_t batteryStatus = 0;
};

// Whether a node the claim walks past is the pad it was asked for. A receiver's claim takes the
// slot it was asked for; any other model's, the first node of its device that carries its pad.
inline bool isTheClaimedPad(const std::string& nodeDevice, int nodeInterface,
                            const UsbDeviceInfo& device) {
    if (nodeDevice != device.devicePath) { return false; }
    if (!device.model.isReceiver()) { return true; }
    return nodeInterface == device.interfaceNumber;
}

// The claimed interface's endpoints, as Android's expect check reads them; nothing where sysfs
// was not read.
inline dish::controllerdb::ObservedHardware UsbDeviceInfo::observedEndpoints() const {
    constexpr int kNoEndpoint = -1;
    if (!endpointsRead) { return dish::controllerdb::ObservedHardware{}; }
    return dish::controllerdb::ObservedHardware{endpointInAddress != kNoEndpoint,
                                                endpointOutAddress != kNoEndpoint};
}

inline UsbReport padLinkReport(PadLinkEvent event) {
    UsbReport report;
    report.linkEvent = event;
    return report;
}

class UsbDeviceGateway {
  public:
    virtual ~UsbDeviceGateway() = default;

    // Enumerate the gamepad-shaped USB/HID devices present right now. Empty if
    // none. Xbox-class pads are NOT returned: xpad publishes no hidraw node for
    // them, so they stay on the SDL path.
    virtual std::vector<UsbDeviceInfo> enumerate() = 0;

    // Open + claim the device's interrupt interface and start its read loop,
    // returning a ClaimResult. `onReport` is invoked from the gateway's read
    // thread for each decoded report and for a receiver slot's link events
    // (UsbReport::linkEvent) — plain C++, no allocation per call on the hot
    // path. The synthetic id in a successful result is what the driver binds
    // and later passes to releaseClaim/markTransitioning.
    virtual ClaimResult claim(const UsbDeviceInfo& device,
                              std::function<void(const UsbReport&)> onReport) = 0;

    // Stop the read loop and release the interface for a claimed synthetic id.
    // Idempotent; a no-op for an unknown id.
    virtual void releaseClaim(int syntheticId) = 0;

    // Whether the claim's read loop is still running. False once the device has
    // left the bus, which a re-enumerating pad does without ever leaving
    // enumerate(), and false for an unknown id.
    virtual bool isClaimAlive(int syntheticId) const = 0;

    // Whether a controller is there to read on the claim: a wireless receiver's
    // slot (usbparse::isReceiver) from its controller's connect event, or its
    // first report, until its disconnect event. The default is right for every
    // other pad, which is there for as long as its claim is.
    virtual bool isPadLinked(int /*syntheticId*/) const { return true; }

    // The model's current measured completion count (URB/transfer count) for the
    // poll-rate sampler. 0 if unknown / not claimed.
    virtual std::int64_t completionCount(int syntheticId) const = 0;

    // How many of those completions decoded into input. 0 if unknown / not claimed.
    virtual std::int64_t decodedCount(int syntheticId) const = 0;

    // Write one OUT report to a claimed device: rumble, a lightbar colour,
    // player LEDs, trigger effects. `data[0]` is the report id and the buffer is
    // the whole report exactly as core/input/UsbOutputReports.h built it; the
    // gateway adds only framing the platform itself demands and never reasons
    // about the contents. Returns false for an unknown id, a device with no OUT
    // path, or a failed write.
    //
    // Callable from any thread and from inside a report callback: feedback
    // arrives on the network receive thread while the read loop is mid-transfer.
    virtual bool writeOutputReport(int syntheticId, const std::uint8_t* data, std::size_t len) = 0;

    // Overwrite the claimed device's mic-mute latch (the state the DualSense
    // decoder folds onto the wire), so the app's mute control and the pad's
    // own button stay one state. False for an unknown id or a family with no
    // latch. Default no-op so fakes that never touch audio need no override.
    virtual bool setPadMicMuted(int /*syntheticId*/, bool /*muted*/) { return false; }

    // Hand a claimed Steam Controller the slot's trackpad pick, which its decoder
    // routes the pads by from the next report. False for an unknown id or a
    // family with no trackpads. Default no-op so fakes need no override.
    virtual bool setTrackpadPick(int /*syntheticId*/, input::usbparse::TrackpadPick /*pick*/) {
        return false;
    }

    // The claim's OUT reports for its output worker. The default writes through
    // writeOutputReport; a gateway with the handle at hand returns a writer on it.
    virtual std::unique_ptr<HidReportWriter> openReportWriter(int syntheticId);

    // "Capture this controller": the claim's read loop keeps its next input reports, as they
    // arrive, then stops keeping them. False for an unknown id, or one already capturing. Default
    // no-op, so fakes that never capture need no override.
    virtual bool armCapture(int /*syntheticId*/) { return false; }
    // What the claim's capture kept so far, on the loop's clock (steadyClockMs).
    virtual std::vector<diagnostics::CapturedReport> capturedReports(int /*syntheticId*/) const {
        return {};
    }

    // Off-main-thread hotplug & scan monitor. Performs an initial scan on startup
    // and rescans on device changes or requestScan(), delivering each snapshot to
    // `onScan`. Default no-ops so fakes that drive reconcile() directly need none.
    using ScanCallback = std::function<void(std::vector<UsbDeviceInfo>)>;
    virtual void startHotplugMonitor(const ScanCallback& /*onScan*/) {}
    virtual void stopHotplugMonitor() {}
    virtual void requestScan() {}
};

// writeOutputReport, as a writer.
class GatewayReportWriter final : public HidReportWriter {
  public:
    GatewayReportWriter(UsbDeviceGateway& gateway, int syntheticId)
        : gateway_(gateway), syntheticId_(syntheticId) {}
    bool write(const std::uint8_t* data, std::size_t len) override {
        return gateway_.writeOutputReport(syntheticId_, data, len);
    }

  private:
    UsbDeviceGateway& gateway_;
    int syntheticId_;
};

inline std::unique_ptr<HidReportWriter> UsbDeviceGateway::openReportWriter(int syntheticId) {
    return std::make_unique<GatewayReportWriter>(*this, syntheticId);
}

} // namespace dish::source::usb
