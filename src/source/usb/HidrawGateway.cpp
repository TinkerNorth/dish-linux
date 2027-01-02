// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/usb/HidrawGateway.h"

#include "core/Bits.h"
#include "core/input/UsbOutputReports.h"
#include "core/input/VirtualPadFilter.h"
#include "source/system/ThreadPriority.h"
#include "source/usb/UsbSysfs.h"

#include <linux/hidraw.h>
#include <linux/input.h>
#include <linux/netlink.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dish::source::usb {

namespace {

// Bus 0003 in the HID_ID triple; 0005 is Bluetooth.
constexpr std::uint32_t kBusUsb = BUS_USB;

// Xbox pads reach userspace through xpad as evdev only, so they never appear
// here. The VID is skipped anyway so a Microsoft HID peripheral that does
// publish a gamepad collection is never fought over.
constexpr int kVidMicrosoft = 0x045E;

// Fallback poll timeout if eventfd creation ever fails; with a wake eventfd the read
// loop wakes immediately on releaseClaim() and uses a coarse 1 s safety ceiling.
constexpr int kReadPollFallbackTimeoutMs = 100;
constexpr int kReadPollWakeTimeoutMs = 1000;
// Coalesce window for bursts of kernel uevents when a multi-interface USB pad attaches.
constexpr int kUeventCoalesceMs = 50;
// Slow fallback scan interval on the worker thread if AF_NETLINK is unavailable (e.g. a
// tightly restricted container). Never runs on the GUI thread.
constexpr int kNetlinkFallbackPollMs = 5000;
// The poll results that end the read loop: the node errored, hung up or went away.
constexpr std::uint32_t kPollGone = static_cast<std::uint32_t>(POLLERR) |
                                    static_cast<std::uint32_t>(POLLHUP) |
                                    static_cast<std::uint32_t>(POLLNVAL);

void wakeEventFd(int fd) {
    if (fd < 0) { return; }
    const std::uint64_t one = 1;
    ssize_t n = ::write(fd, &one, sizeof(one));
    while (n < 0 && errno == EINTR) { n = ::write(fd, &one, sizeof(one)); }
}

void drainEventFd(int fd) {
    if (fd < 0) { return; }
    std::uint64_t value = 0;
    ssize_t n = ::read(fd, &value, sizeof(value));
    while (n > 0 || (n < 0 && errno == EINTR)) { n = ::read(fd, &value, sizeof(value)); }
}

bool isRelevantUsbHidUevent(const char* buf, std::size_t len) {
    std::size_t pos = 0;
    while (pos < len) {
        const char* start = buf + pos;
        const void* nul = std::memchr(start, '\0', len - pos);
        const std::size_t tokLen =
            nul != nullptr ? static_cast<std::size_t>(static_cast<const char*>(nul) - start)
                           : (len - pos);
        const std::string_view tok(start, tokLen);
        if (tok == "SUBSYSTEM=hidraw" || tok == "SUBSYSTEM=usb") { return true; }
        pos += tokLen + 1;
    }
    return false;
}

int openNetlinkUeventSocket() {
    const int fd =
        ::socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
    if (fd < 0) { return -1; }
    sockaddr_nl addr{};
    addr.nl_family = AF_NETLINK;
    addr.nl_groups = 1;
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

std::string readSysfsLine(const std::string& path) {
    std::ifstream in(path);
    if (!in) { return {}; }
    std::string line;
    std::getline(in, line);
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' ')) {
        line.pop_back();
    }
    return line;
}

// Chunked rather than the istreambuf_iterator pair: GCC 13 cannot see through
// that constructor's inlined sbumpc and reports -Wnull-dereference on
// libstdc++'s own gptr(), which is -Werror here. sysfs files are small, so one
// resize-and-read loop costs nothing.
std::string readSysfsText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { return {}; }
    std::string out;
    std::array<char, 4096> buf{};
    while (in.read(buf.data(), static_cast<std::streamsize>(buf.size())) || in.gcount() > 0) {
        out.append(buf.data(), static_cast<std::size_t>(in.gcount()));
        if (!in) { break; }
    }
    return out;
}

std::optional<int> parseHex(const std::string& s) {
    if (s.empty()) { return std::nullopt; }
    int value = 0;
    const auto* first = s.data();
    const auto* last = s.data() + s.size();
    const auto res = std::from_chars(first, last, value, 16);
    if (res.ec != std::errc{} || res.ptr != last) { return std::nullopt; }
    return value;
}

// report_descriptor is mode 0444 and holds the same bytes HIDIOCGRDESC returns.
// Anything past HID_MAX_DESCRIPTOR_SIZE is not one, since the kernel refuses to
// register a descriptor that large.
constexpr std::size_t kMaxReportDescriptor = 4096;

bool readReportDescriptor(const std::string& path, std::vector<std::uint8_t>& out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { return false; }
    std::array<char, kMaxReportDescriptor + 1> buf{};
    std::size_t total = 0;
    while (total < buf.size()) {
        in.read(buf.data() + total, static_cast<std::streamsize>(buf.size() - total));
        const std::streamsize got = in.gcount();
        if (got <= 0) { break; }
        total += static_cast<std::size_t>(got);
        if (!in) { break; }
    }
    if (total == 0 || total > kMaxReportDescriptor) {
        out.clear();
        return false;
    }
    out.resize(total);
    std::memcpy(out.data(), buf.data(), total);
    return true;
}

// The USB interface directory backing a hidraw node, e.g.
// /sys/class/hidraw/hidraw3/device/.. — empty when the node is not USB-backed.
std::string usbInterfaceDir(const std::string& hidrawName) {
    std::string base = "/sys/class/hidraw/" + hidrawName + "/device/..";
    if (readSysfsLine(base + "/bInterfaceNumber").empty()) { return {}; }
    return base;
}

// The USB interface a hidraw node belongs to, or -1 when it has none to read.
int interfaceNumberOf(const std::string& hidrawName) {
    const std::string ifaceDir = usbInterfaceDir(hidrawName);
    if (ifaceDir.empty()) { return -1; }
    return parseHex(readSysfsLine(ifaceDir + "/bInterfaceNumber")).value_or(-1);
}

// Whether the node carries a pad: every node does but a Steam Controller receiver's keyboard,
// comms and pogo-pin interfaces, whose pads ride its slots only.
bool nodeCarriesPad(const std::string& hidrawName, const dish::controllerdb::PadModel& model) {
    if (!model.isReceiver()) { return true; }
    return model.receiverSlots().holds(interfaceNumberOf(hidrawName));
}

// The kernel's name for the node's HID device, 0003:054C:0CE6.0007: its sequence number is new
// each time the kernel adds the device, so it names one attach. The node's own name stands in
// where sysfs has no link to read.
std::string attachNameOf(const std::string& hidrawName) {
    std::error_code error;
    const std::filesystem::path device =
        std::filesystem::canonical("/sys/class/hidraw/" + hidrawName + "/device", error);
    if (error) { return hidrawName; }
    return device.filename().string();
}

// The USB device directory a node belongs to: every interface of a device sits under it.
std::string usbDeviceDirOf(const std::string& hidrawName) {
    return "/sys/class/hidraw/" + hidrawName + "/device/../..";
}

// The USB device a hidraw node belongs to, by its bus and the chain of ports it is plugged into
// ("1-2.4", the name the kernel gives the device): every interface of a device sits under the same
// one, a re-enumeration on the same port keeps it, and two devices never share it. Empty when the
// node has no USB parent to read.
std::string usbDeviceOf(const std::string& hidrawName) {
    const std::string usbDeviceDir = "/sys/class/hidraw/" + hidrawName + "/device/../..";
    const std::string bus = readSysfsLine(usbDeviceDir + "/busnum");
    const std::string ports = readSysfsLine(usbDeviceDir + "/devpath");
    if (bus.empty() || ports.empty()) { return {}; }
    return bus + "-" + ports;
}

bool nodeIsTheClaimedPad(const std::string& hidrawName, const UsbDeviceInfo& device) {
    return isTheClaimedPad(usbDeviceOf(hidrawName), interfaceNumberOf(hidrawName), device);
}

// bInterval and wMaxPacketSize off the interrupt-IN endpoint, plus whether an
// OUT endpoint exists (which is what gates rumble). Defaults stay when the node
// has no USB parent to read.
void readEndpointInfo(const std::string& ifaceDir, UsbDeviceInfo& info) {
    if (ifaceDir.empty()) { return; }
    DIR* dir = ::opendir(ifaceDir.c_str());
    if (dir == nullptr) { return; }
    info.endpointsRead = true;
    while (dirent* entry = ::readdir(dir)) {
        const std::string name = entry->d_name;
        if (name.rfind("ep_", 0) != 0) { continue; }
        const auto addr = parseHex(name.substr(3));
        if (!addr) { continue; }
        if (bits::anySet(static_cast<std::uint32_t>(*addr), 0x80U)) {
            info.endpointInAddress = *addr;
            std::string endpointDir = ifaceDir;
            endpointDir += '/';
            endpointDir += name;
            if (const auto mp = parseHex(readSysfsLine(endpointDir + "/wMaxPacketSize"))) {
                info.endpointInMaxPacket = *mp;
            }
            const std::string interval = readSysfsLine(endpointDir + "/bInterval");
            if (const auto iv = parseHex(interval)) { info.endpointInInterval = *iv; }
        } else {
            info.hasOutEndpoint = true;
            info.endpointOutAddress = *addr;
        }
    }
    ::closedir(dir);
}

// A 2015 receiver's slot answers with the connect or disconnect event for its controller, on
// the read loop. The one feature write a claim makes; a pad's settings are its output worker's.
bool askSteamReceiverSlot(HidReportWriter& writer) {
    std::array<std::uint8_t, input::usbparse::kSteamFeatureReportBytes> report{};
    const std::size_t n =
        input::usbparse::buildSteamReceiverStateReport(report.data(), report.size());
    const int attempts =
        input::usbparse::configWriteAttempts(input::usbparse::HidParser::SteamController);
    return writeFeatureWithRetry(writer, report.data(), n, attempts);
}

// The DualSense's firmware-info feature report, which picks its rumble mode. HIDIOCGFEATURE answers
// with the length it read, report id included, which the parse checks; an unanswered read keeps
// the pad on the original mode.
input::usbout::Ds5FirmwareInfo readDs5FirmwareInfo(int fd) {
    std::array<std::uint8_t, input::usbout::kDs5FirmwareInfoReportBytes> buf{};
    buf[0] = input::usbout::kDs5FirmwareInfoReportId;
    const int got = ::ioctl(fd, HIDIOCGFEATURE(static_cast<unsigned>(buf.size())), buf.data());
    if (got < 0) { return input::usbout::Ds5FirmwareInfo{}; }
    return input::usbout::parseDs5FirmwareInfo(buf.data(), static_cast<std::size_t>(got));
}

std::vector<std::string> hidrawNodes() {
    std::vector<std::string> out;
    DIR* dir = ::opendir("/sys/class/hidraw");
    if (dir == nullptr) { return out; }
    while (dirent* entry = ::readdir(dir)) {
        const std::string name = entry->d_name;
        if (name.rfind("hidraw", 0) == 0) { out.push_back(name); }
    }
    ::closedir(dir);
    std::sort(out.begin(), out.end());
    return out;
}

struct ProbedNode {
    std::string node;
    std::string name;
    std::string product;
    std::string manufacturer;
    int vendorId = 0;
    int productId = 0;
    std::vector<std::uint8_t> descriptor;
};

// Probes sysfs, never the node: /dev/hidraw* is 0600 root:root until the udev
// rule lands, so opening it here would drop the device from enumeration
// entirely instead of letting the claim fail PermissionDenied. Both attributes
// read here are world-readable, and HID_ID carries the same bus/VID/PID
// HIDIOCGRAWINFO would have returned.
//
// A Bluetooth-connected pad is skipped by the same BUS_USB rule as before: the
// per-model decoders parse the USB report layout, and the BT layout differs (a
// DS4 streams the short 0x01 report until a feature-report handshake).
std::optional<ProbedNode> probe(const std::string& hidrawName) {
    const std::string sysDir = "/sys/class/hidraw/" + hidrawName + "/device";
    const std::string uevent = readSysfsText(sysDir + "/uevent");
    const auto ids = detail::parseHidIds(uevent);
    if (!ids || ids->bus != kBusUsb) { return std::nullopt; }
    // DESK-EDGE-02 / ERR-WIRE-14: Reject uhid/virtual hidraw nodes lacking a real
    // kernel usb_device sysfs ancestor or carrying a satellite/uhid HID_PHYS.
    const std::string usbDev = usbDeviceOf(hidrawName);
    const std::string hidPhys = detail::ueventValue(uevent, "HID_PHYS");
    const std::string hidName = detail::ueventValue(uevent, "HID_NAME");
    if (dish::input::isVirtualHidrawDevice(!usbDev.empty(), hidPhys, hidName)) {
        return std::nullopt;
    }

    ProbedNode probed;
    probed.node = "/dev/" + hidrawName;
    // The USB device's `product` attribute (iProduct) first: the audio stack
    // derives its card and node names from that same descriptor string, and
    // the pad-to-endpoint matcher (core/audio/PadAudioMatcher.h) keys on
    // exactly that shared fact — it is also what Windows and android
    // enumerate, so the pad shows one name across clients. HID_NAME would not
    // do for either job: the kernel builds it as "<manufacturer> <product>",
    // and the longer string is contained in no endpoint name. It stays as the
    // fallback (the same hid->name string HIDIOCGRAWNAME copies out) for a
    // device with no readable product string.
    probed.product = readSysfsLine(sysDir + "/../../product");
    probed.manufacturer = readSysfsLine(sysDir + "/../../manufacturer");
    probed.name = probed.product;
    if (probed.name.empty()) { probed.name = detail::ueventValue(uevent, "HID_NAME"); }
    probed.vendorId = static_cast<std::uint16_t>(ids->vendorId);
    probed.productId = static_cast<std::uint16_t>(ids->productId);
    // Admission is decided per parser at the call sites, so probe keeps the
    // descriptor and only requires that it declares a top-level collection.
    if (!readReportDescriptor(sysDir + "/report_descriptor", probed.descriptor) ||
        detail::topLevelUsages(probed.descriptor.data(), probed.descriptor.size()).empty()) {
        return std::nullopt;
    }
    return probed;
}

// What one wait on the device came back with. Idle covers a poll timeout, an interrupted call and
// a zero-length read: none is an error and none carries a report. Stop is a device that has gone.
enum class ReadOutcome : std::uint8_t { Report, Idle, Stop };

ReadOutcome readOneReport(std::array<pollfd, 2>& pfds, nfds_t nfds, int timeoutMs,
                          std::array<std::uint8_t, 128>& buf, std::size_t& got) {
    got = 0;
    const int ready = ::poll(pfds.data(), nfds, timeoutMs);
    if (ready < 0) { return errno == EINTR ? ReadOutcome::Idle : ReadOutcome::Stop; }
    if (ready == 0) { return ReadOutcome::Idle; }
    if (nfds > 1 && bits::anySet(bits::u32(static_cast<std::uint16_t>(pfds[1].revents)),
                                 static_cast<std::uint32_t>(POLLIN))) {
        drainEventFd(pfds[1].fd);
        return ReadOutcome::Idle;
    }
    if (bits::anySet(bits::u32(static_cast<std::uint16_t>(pfds[0].revents)), kPollGone)) {
        return ReadOutcome::Stop;
    }
    if (!bits::anySet(bits::u32(static_cast<std::uint16_t>(pfds[0].revents)),
                      static_cast<std::uint32_t>(POLLIN))) {
        return ReadOutcome::Idle;
    }

    const ssize_t n = ::read(pfds[0].fd, buf.data(), buf.size());
    if (n < 0) {
        return (errno == EINTR || errno == EAGAIN) ? ReadOutcome::Idle : ReadOutcome::Stop;
    }
    if (n == 0) { return ReadOutcome::Idle; }
    got = static_cast<std::size_t>(n);
    return ReadOutcome::Report;
}

// Straight field copy: ParsedReport is the decoder's shape and UsbReport is the gateway's.
// micMuted is the latch rather than the button: what the wire's kXusbMicMute bit carries, mirrored
// up so the driver can edge-detect it.
UsbReport toUsbReport(const input::usbparse::ParsedReport& parsed, const bool micMuted) {
    UsbReport report{};
    report.wButtons = parsed.wButtons;
    report.extButtons = parsed.extButtons;
    report.micMuted = micMuted;
    report.lt = parsed.lt;
    report.rt = parsed.rt;
    report.lx = parsed.lx;
    report.ly = parsed.ly;
    report.rx = parsed.rx;
    report.ry = parsed.ry;
    report.motionValid = parsed.motionValid;
    report.gyroX = parsed.gyroX;
    report.gyroY = parsed.gyroY;
    report.gyroZ = parsed.gyroZ;
    report.accelX = parsed.accelX;
    report.accelY = parsed.accelY;
    report.accelZ = parsed.accelZ;
    report.touchpadValid = parsed.touchpadValid;
    report.finger0Active = parsed.finger0Active;
    report.finger0Id = parsed.finger0Id;
    report.finger0X = parsed.finger0X;
    report.finger0Y = parsed.finger0Y;
    report.finger1Active = parsed.finger1Active;
    report.finger1Id = parsed.finger1Id;
    report.finger1X = parsed.finger1X;
    report.finger1Y = parsed.finger1Y;
    report.touchpadButton = parsed.touchpadButton;
    report.touchpadRightButton = parsed.touchpadRightButton;
    report.touchpadScrollV = parsed.touchpadScrollV;
    report.batteryValid = parsed.batteryValid;
    report.batteryLevel = parsed.batteryLevel;
    report.batteryStatus = parsed.batteryStatus;
    return report;
}

} // namespace

HidrawGateway::Claimed::~Claimed() {
    if (wakeFd >= 0) {
        ::close(wakeFd);
        wakeFd = -1;
    }
}

HidrawGateway::HidrawGateway(const dish::controllerdb::PadModelResolver& models,
                             const PriorityRequester* priority)
    : priority_(priority), resolver_(models) {}

HidrawGateway::~HidrawGateway() {
    stopHotplugMonitor();
    // Drained in place rather than snapshotting ids into a vector first: a
    // destructor is implicitly noexcept, so that vector's growth was a live
    // std::terminate path, and bailing out of the drain would leave joinable
    // threads in claimed_ — which terminates just the same. Nothing in this
    // loop allocates. releaseClaim re-takes mtx_, so it is dropped before each
    // call and the reader is joined with the mutex free.
    for (;;) {
        int syntheticId = 0;
        {
            std::lock_guard<thread::TrackedMutex> lock(mtx_);
            if (claimed_.empty()) { break; }
            syntheticId = claimed_.begin()->first;
        }
        releaseClaim(syntheticId);
    }
}

void HidrawGateway::startHotplugMonitor(ScanCallback onScan) {
    if (monitorRunning_.exchange(true, std::memory_order_acq_rel)) { return; }
    monitorWakeFd_ = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    monitorScanRequested_.store(false, std::memory_order_relaxed);
    monitorThread_ = std::thread([this, cb = std::move(onScan)]() { hotplugLoop(cb); });
}

void HidrawGateway::stopHotplugMonitor() {
    if (!monitorRunning_.exchange(false, std::memory_order_acq_rel)) { return; }
    wakeEventFd(monitorWakeFd_);
    if (monitorThread_.joinable()) { monitorThread_.join(); }
    if (monitorWakeFd_ >= 0) {
        ::close(monitorWakeFd_);
        monitorWakeFd_ = -1;
    }
}

void HidrawGateway::requestScan() {
    if (!monitorRunning_.load(std::memory_order_acquire)) { return; }
    monitorScanRequested_.store(true, std::memory_order_release);
    wakeEventFd(monitorWakeFd_);
}

void HidrawGateway::hotplugLoop(const ScanCallback& onScan) {
    const thread::ScopedThreadRole role(thread::ThreadRole::Other);
    int nlFd = openNetlinkUeventSocket();

    // Initial off-main-thread scan so pads plugged in before launch are claimed promptly
    // without touching /sys/class/hidraw on the GUI thread.
    if (monitorRunning_.load(std::memory_order_acquire) && onScan) { onScan(enumerate()); }

    std::array<char, 4096> ueventBuf{};
    const auto drainRelevantUevents = [&nlFd, &ueventBuf]() -> bool {
        if (nlFd < 0) { return false; }
        bool relevant = false;
        for (;;) {
            const ssize_t n = ::recv(nlFd, ueventBuf.data(), ueventBuf.size(), MSG_DONTWAIT);
            if (n < 0) {
                if (errno == EINTR) { continue; }
                if (errno == ENOBUFS) {
                    // Kernel uevent queue overflowed: rescan and keep draining.
                    relevant = true;
                    continue;
                }
                break;
            }
            if (n == 0) { break; }
            if (isRelevantUsbHidUevent(ueventBuf.data(), static_cast<std::size_t>(n))) {
                relevant = true;
            }
        }
        return relevant;
    };

    const auto handleNetlinkError = [&nlFd, &drainRelevantUevents]() -> bool {
        if (nlFd < 0) { return false; }
        int sockErr = 0;
        socklen_t errLen = sizeof(sockErr);
        const int rc = ::getsockopt(nlFd, SOL_SOCKET, SO_ERROR, &sockErr, &errLen);
        if (rc == 0 && sockErr == ENOBUFS) {
            drainRelevantUevents();
            return true;
        }
        ::close(nlFd);
        nlFd = -1;
        return true;
    };

    while (monitorRunning_.load(std::memory_order_acquire)) {
        std::array<pollfd, 2> pfds{};
        nfds_t nfds = 0;
        int wakeIdx = -1;
        int nlIdx = -1;
        if (monitorWakeFd_ >= 0) {
            wakeIdx = static_cast<int>(nfds);
            pfds[nfds++] = pollfd{monitorWakeFd_, POLLIN, 0};
        }
        if (nlFd >= 0) {
            nlIdx = static_cast<int>(nfds);
            pfds[nfds++] = pollfd{nlFd, POLLIN, 0};
        }
        const int timeoutMs = nlFd >= 0 ? -1 : kNetlinkFallbackPollMs;
        const int ready =
            nfds > 0 ? ::poll(pfds.data(), nfds, timeoutMs) : ::poll(nullptr, 0, timeoutMs);
        if (!monitorRunning_.load(std::memory_order_acquire)) { break; }
        if (ready < 0) {
            if (errno == EINTR) { continue; }
            break;
        }

        const auto reventsAt = [&pfds](int idx) -> std::uint32_t {
            return bits::u32(
                static_cast<std::uint16_t>(pfds[static_cast<std::size_t>(idx)].revents));
        };

        bool shouldScan = false;
        if (wakeIdx >= 0 && bits::anySet(reventsAt(wakeIdx), static_cast<std::uint32_t>(POLLIN))) {
            drainEventFd(monitorWakeFd_);
            if (monitorScanRequested_.exchange(false, std::memory_order_acq_rel)) {
                shouldScan = true;
            }
        }
        if (nlIdx >= 0) {
            const std::uint32_t nlRevents = reventsAt(nlIdx);
            if (bits::anySet(nlRevents, kPollGone)) {
                if (handleNetlinkError()) { shouldScan = true; }
            } else if (bits::anySet(nlRevents, static_cast<std::uint32_t>(POLLIN))) {
                if (drainRelevantUevents()) {
                    shouldScan = true;
                    // Coalesce multi-interface uevent bursts into a single sysfs scan.
                    if (monitorRunning_.load(std::memory_order_acquire)) {
                        const int burstReady = ::poll(pfds.data(), nfds, kUeventCoalesceMs);
                        if (burstReady > 0) {
                            if (wakeIdx >= 0 && bits::anySet(reventsAt(wakeIdx),
                                                             static_cast<std::uint32_t>(POLLIN))) {
                                drainEventFd(monitorWakeFd_);
                                monitorScanRequested_.store(false, std::memory_order_relaxed);
                            }
                            const std::uint32_t burstNlRevents = reventsAt(nlIdx);
                            if (bits::anySet(burstNlRevents, kPollGone)) {
                                handleNetlinkError();
                            } else if (bits::anySet(burstNlRevents,
                                                    static_cast<std::uint32_t>(POLLIN))) {
                                drainRelevantUevents();
                            }
                        }
                    }
                }
            }
        }
        if (nlFd < 0 && ready == 0) { shouldScan = true; }

        if (shouldScan && monitorRunning_.load(std::memory_order_acquire) && onScan) {
            onScan(enumerate());
        }
    }

    if (nlFd >= 0) { ::close(nlFd); }
}

namespace {

// One admitted node as the scan hands it up, with what its attach pinned.
UsbDeviceInfo deviceInfoOf(const std::string& hidrawName, const ProbedNode& probed,
                           const dish::controllerdb::PadModel& model,
                           const diagnostics::UsbHardwareFacts& hardware) {
    UsbDeviceInfo info;
    info.vendorId = probed.vendorId;
    info.productId = probed.productId;
    if (model.compiledName != nullptr) {
        info.name = model.compiledName;
    } else {
        info.name = probed.name.empty() ? probed.node : probed.name;
    }
    const std::string ifaceDir = usbInterfaceDir(hidrawName);
    if (const auto num = parseHex(readSysfsLine(ifaceDir + "/bInterfaceNumber"))) {
        info.interfaceNumber = *num;
    }
    readEndpointInfo(ifaceDir, info);
    info.product = probed.product;
    info.manufacturer = probed.manufacturer;
    info.model = model;
    info.hardware = hardware;
    info.hasImu = input::usbparse::parserHasImu(model.parser);
    info.devicePath = usbDeviceOf(hidrawName);
    return info;
}

} // namespace

const diagnostics::UsbHardwareFacts&
HidrawGateway::hardwareFor(const std::string& attach, const std::string& hidrawName,
                           const std::vector<std::uint8_t>& descriptor) {
    const auto read = hardware_.find(attach);
    if (read != hardware_.end()) { return read->second; }
    diagnostics::UsbHardwareFacts facts =
        readUsbHardware(usbDeviceDirOf(hidrawName), interfaceNumberOf(hidrawName), descriptor);
    return hardware_.emplace(attach, std::move(facts)).first->second;
}

// Each node's model is the one its attach pinned: a database that lands while a pad stays
// changes neither its admission nor anything decided about it after, until it comes back.
std::vector<UsbDeviceInfo> HidrawGateway::enumerate() {
    std::lock_guard<thread::TrackedMutex> enumLock(enumMtx_);
    std::vector<UsbDeviceInfo> out;
    std::vector<std::string> seen;
    for (const std::string& hidrawName : hidrawNodes()) {
        const auto probed = probe(hidrawName);
        if (!probed) { continue; }
        if (probed->vendorId == kVidMicrosoft) { continue; }
        const std::string attach = attachNameOf(hidrawName);
        seen.push_back(attach);
        const dish::controllerdb::PadModel& model =
            pins_.pinFor(attach, probed->vendorId, probed->productId, &resolver_);
        if (!detail::admitsParser(probed->descriptor.data(), probed->descriptor.size(),
                                  model.parser)) {
            continue;
        }
        if (!nodeCarriesPad(hidrawName, model)) { continue; }
        out.push_back(deviceInfoOf(hidrawName, *probed, model,
                                   hardwareFor(attach, hidrawName, probed->descriptor)));
    }
    pins_.keepOnly(seen);
    std::erase_if(hardware_, [&seen](const auto& entry) {
        return std::find(seen.begin(), seen.end(), entry.first) == seen.end();
    });
    return out;
}

ClaimResult HidrawGateway::claim(const UsbDeviceInfo& device,
                                 std::function<void(const UsbReport&)> onReport) {
    const auto parser = device.model.parser;

    // enumerate() returned descriptors, not handles, so the claim re-finds the
    // node by VID:PID and device and owns the open. A model can expose several collections
    // under one VID:PID (the Steam Controller's keyboard and mouse ride beside
    // its game interface); only the one the parser decodes is the claim.
    int fd = -1;
    std::vector<std::uint8_t> descriptor;
    bool sawDevice = false;
    bool sawPermissionDenied = false;
    for (const std::string& hidrawName : hidrawNodes()) {
        const auto probed = probe(hidrawName);
        if (!probed || probed->vendorId != device.vendorId ||
            probed->productId != device.productId) {
            continue;
        }
        sawDevice = true;
        if (!detail::admitsParser(probed->descriptor.data(), probed->descriptor.size(), parser)) {
            continue;
        }
        if (!nodeIsTheClaimedPad(hidrawName, device)) { continue; }
        const int opened = ::open(probed->node.c_str(), O_RDWR | O_CLOEXEC);
        if (opened < 0) {
            if (errno == EACCES || errno == EPERM) { sawPermissionDenied = true; }
            continue;
        }
        fd = opened;
        descriptor = probed->descriptor;
        break;
    }

    if (fd < 0) {
        // A device we saw but could not open for write is almost always the
        // missing udev rule, and the distinction drives different UI copy. Any
        // other failure folds to Busy; the framework was never stolen, so the
        // SDL path stays usable either way.
        const auto reason = (sawDevice && sawPermissionDenied)
                                ? reducer::DirectClaimFailure::PermissionDenied
                                : reducer::DirectClaimFailure::Busy;
        return ClaimResult::fail(reason, /*frameworkStolen=*/false);
    }

    // A Steam Controller's settings (lizard mode off, the IMU on) are its output
    // worker's to put on the pad and to take off again, so the claim writes
    // nothing to a pad. A 2015 receiver's slot is asked what it holds, the way
    // SDL's InitDevice and hid-steam's probe start a receiver; the answer is its
    // controller's connect or disconnect event, on the read loop.
    const bool isSteam2015 = parser == input::usbparse::HidParser::SteamController;
    const bool receiverSlot = device.model.isReceiver();
    auto claimed = std::make_unique<Claimed>();
    if (isSteam2015 && receiverSlot) {
        FdReportWriter writer(fd);
        if (!askSteamReceiverSlot(writer)) {
            ::close(fd);
            return ClaimResult::fail(reducer::DirectClaimFailure::InitFailed,
                                     /*frameworkStolen=*/false);
        }
    }

    // Read once at the claim, the way hid-playstation reads it at probe.
    const input::usbout::Ds5FirmwareInfo ds5Firmware =
        parser == input::usbparse::HidParser::DualSense ? readDs5FirmwareInfo(fd)
                                                        : input::usbout::Ds5FirmwareInfo{};

    const int syntheticId = nextSyntheticId_.fetch_sub(1);
    claimed->node = device.name;
    claimed->fd = fd;
    claimed->wakeFd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    claimed->onReport = std::move(onReport);
    claimed->vendorId = device.vendorId;
    claimed->productId = device.productId;
    claimed->parser = parser;
    claimed->sticks.productId = device.productId;
    claimed->linked.store(!receiverSlot);
    if (parser == input::usbparse::HidParser::GenericHid) {
        // The descriptor-derived field map replaces the fixed-offset guess
        // wherever the collection declares real usages; the guess stays as the
        // fallback for a descriptor we cannot parse.
        input::usbhid::parseReportDescriptor(descriptor.data(), descriptor.size(), claimed->layout);
        // From the pinned model, not the descriptor, which the parse above just reset to the
        // western order.
        claimed->layout.order = device.model.order;
    }
    claimed->loop.start();
    Claimed* raw = claimed.get();
    {
        std::lock_guard<thread::TrackedMutex> lock(mtx_);
        claimed_.emplace(syntheticId, std::move(claimed));
    }
    raw->reader = std::thread([this, raw] { readLoop(raw); });
    return ClaimResult::success(syntheticId, ds5Firmware);
}

// True when the packet was a dongle event rather than input, and the loop should take the next
// report. Connect and disconnect interleave with input on the Steam dongle.
bool HidrawGateway::handleSteamWirelessEvent(Claimed* c, const std::uint8_t* data,
                                             std::size_t len) {
    switch (input::usbparse::checkWirelessEvent(c->parser, data, len)) {
    case input::usbparse::WirelessEvent::Connect:
        controllerArrived(c);
        return true;
    case input::usbparse::WirelessEvent::Disconnect:
        controllerLeft(c);
        return true;
    case input::usbparse::WirelessEvent::None:
        return false;
    }
    return false;
}

// A returning pad has rebooted, so its settings are gone: the manager has the slot's output
// worker put them back, off this thread, which only says the pad is there.
void HidrawGateway::controllerArrived(Claimed* c) {
    c->linked.store(true, std::memory_order_release);
    if (c->onReport) { c->onReport(padLinkReport(PadLinkEvent::ControllerArrived)); }
}

// What a controller's leaving means for its last input, its readings and its settings is the
// manager's (UsbGamepadManager's publisher, and the slot's output worker).
void HidrawGateway::controllerLeft(Claimed* c) {
    c->linked.store(false, std::memory_order_release);
    if (c->onReport) { c->onReport(padLinkReport(PadLinkEvent::ControllerLeft)); }
}

// A descriptor-driven layout wins where the device published one; everything else goes through the
// per-model decoder chosen at claim time.
bool HidrawGateway::decodeOneReport(Claimed* c, const std::uint8_t* data, std::size_t len,
                                    input::usbparse::ParsedReport& parsed) {
    if (c->layout.valid) { return input::usbhid::decodeFromLayout(data, len, parsed, c->layout); }
    c->sticks.trackpadPick =
        static_cast<input::usbparse::TrackpadPick>(c->trackpadPick.load(std::memory_order_relaxed));
    return input::usbparse::decodeReport(c->parser, data, len, parsed, c->sticks, &c->micMute);
}

bool HidrawGateway::setTrackpadPick(int syntheticId, input::usbparse::TrackpadPick pick) {
    std::lock_guard<thread::TrackedMutex> lock(mtx_);
    const auto it = claimed_.find(syntheticId);
    if (it == claimed_.end()) { return false; }
    const bool isASteamPad = it->second->parser == input::usbparse::HidParser::SteamController ||
                             it->second->parser == input::usbparse::HidParser::SteamTriton;
    if (!isASteamPad) { return false; }
    it->second->trackpadPick.store(static_cast<std::uint8_t>(pick), std::memory_order_relaxed);
    return true;
}

// Plain C++ on its own thread, no Qt and no allocation per report: the read buffer and the
// ParsedReport scratch live on this stack and are reused every iteration, and the decoders are
// pure functions over them that mutate the device's stick auto-range state in place. The loop's
// word is loaded once per report; a capture armed while the read waited keeps the next one.
void HidrawGateway::readLoop(Claimed* c) {
    const thread::ScopedThreadRole role(thread::ThreadRole::UsbReader);
    if (priority_ != nullptr) { priority_->request(thread::ThreadRole::UsbReader); }
    std::array<std::uint8_t, 128> buf{};
    std::array<pollfd, 2> pfds{};
    pfds[0] = pollfd{c->fd, POLLIN, 0};
    nfds_t nfds = 1;
    int timeoutMs = kReadPollFallbackTimeoutMs;
    if (c->wakeFd >= 0) {
        pfds[1] = pollfd{c->wakeFd, POLLIN, 0};
        nfds = 2;
        timeoutMs = kReadPollWakeTimeoutMs;
    }

    for (;;) {
        const std::uint8_t word = c->loop.load();
        if (!diagnostics::ReadLoopWord::running(word)) { break; }
        std::size_t len = 0;
        const ReadOutcome outcome = readOneReport(pfds, nfds, timeoutMs, buf, len);
        if (outcome == ReadOutcome::Stop) { break; }
        if (outcome == ReadOutcome::Idle) { continue; }
        c->completions.fetch_add(1);

        const std::uint8_t* data = buf.data();
        if (diagnostics::ReadLoopWord::capturing(word)) {
            c->capture.offer(c->loop, data, len, diagnostics::captureClockMs());
        }
        if (input::usbparse::parserHasWirelessEvents(c->parser) &&
            handleSteamWirelessEvent(c, data, len)) {
            continue;
        }

        // A report that does not match the family's shape (wrong id, too short) is skipped rather
        // than published as noise.
        input::usbparse::ParsedReport parsed{};
        if (!decodeOneReport(c, data, len, parsed)) { continue; }
        c->decoded.fetch_add(1);
        // A report means a controller is there, its connect event missed or not.
        if (!c->linked.load(std::memory_order_relaxed)) { controllerArrived(c); }
        if (c->onReport) {
            c->onReport(toUsbReport(parsed, c->micMute.muted.load(std::memory_order_relaxed)));
        }
    }
    c->alive.store(false);
}

void HidrawGateway::releaseClaim(int syntheticId) {
    std::unique_ptr<Claimed> claimed;
    {
        std::lock_guard<thread::TrackedMutex> lock(mtx_);
        const auto it = claimed_.find(syntheticId);
        if (it == claimed_.end()) { return; }
        claimed = std::move(it->second);
        claimed_.erase(it);
    }
    claimed->loop.stop();
    wakeEventFd(claimed->wakeFd);
    if (claimed->reader.joinable()) { claimed->reader.join(); }
    // The settings the pad held of ours came off it when the manager stopped the claim's output
    // worker, before this; nothing is written to the pad here.
    if (claimed->wakeFd >= 0) {
        ::close(claimed->wakeFd);
        claimed->wakeFd = -1;
    }
    if (claimed->fd >= 0) {
        ::close(claimed->fd);
        claimed->fd = -1;
    }
}

bool HidrawGateway::armCapture(int syntheticId) {
    std::lock_guard<thread::TrackedMutex> lock(mtx_);
    const auto it = claimed_.find(syntheticId);
    if (it == claimed_.end()) { return false; }
    return it->second->capture.arm(it->second->loop);
}

std::vector<diagnostics::CapturedReport> HidrawGateway::capturedReports(int syntheticId) const {
    std::lock_guard<thread::TrackedMutex> lock(mtx_);
    const auto it = claimed_.find(syntheticId);
    if (it == claimed_.end()) { return {}; }
    return it->second->capture.kept();
}

bool HidrawGateway::isClaimAlive(int syntheticId) const {
    std::lock_guard<thread::TrackedMutex> lock(mtx_);
    const auto it = claimed_.find(syntheticId);
    if (it == claimed_.end()) { return false; }
    return it->second->alive.load();
}

bool HidrawGateway::isPadLinked(int syntheticId) const {
    std::lock_guard<thread::TrackedMutex> lock(mtx_);
    const auto it = claimed_.find(syntheticId);
    if (it == claimed_.end()) { return false; }
    return it->second->linked.load(std::memory_order_acquire);
}

std::int64_t HidrawGateway::completionCount(int syntheticId) const {
    std::lock_guard<thread::TrackedMutex> lock(mtx_);
    const auto it = claimed_.find(syntheticId);
    if (it == claimed_.end()) { return 0; }
    return it->second->completions.load();
}

std::int64_t HidrawGateway::decodedCount(int syntheticId) const {
    std::lock_guard<thread::TrackedMutex> lock(mtx_);
    const auto it = claimed_.find(syntheticId);
    if (it == claimed_.end()) { return 0; }
    return it->second->decoded.load();
}

bool HidrawGateway::setPadMicMuted(int syntheticId, bool muted) {
    std::lock_guard<thread::TrackedMutex> lock(mtx_);
    const auto it = claimed_.find(syntheticId);
    if (it == claimed_.end()) { return false; }
    if (it->second->parser != input::usbparse::HidParser::DualSense) { return false; }
    // The latch alone, never `held`: a UI toggle is not a button press, and
    // touching the edge tracker could swallow or double a real press racing in.
    it->second->micMute.muted.store(muted, std::memory_order_relaxed);
    return true;
}

HidrawGateway::Claimed* HidrawGateway::claimedFor(int syntheticId) const {
    // The claim map's lock is released before any write: a write can block on a sleeping pad, and
    // holding mtx_ across it would stall reconcile(). Safe because releaseClaim() joins the reader
    // and erases the entry only from the owner thread, after the manager stopped the claim's
    // output worker.
    std::lock_guard<thread::TrackedMutex> lock(mtx_);
    const auto it = claimed_.find(syntheticId);
    return it == claimed_.end() ? nullptr : it->second.get();
}

// The claim's own node; the manager stops the worker that holds the writer before
// it releases the claim, which is what closes the node.
std::unique_ptr<HidReportWriter> HidrawGateway::openReportWriter(int syntheticId) {
    Claimed* c = claimedFor(syntheticId);
    if (c == nullptr || c->fd < 0) { return UsbDeviceGateway::openReportWriter(syntheticId); }
    return std::make_unique<FdReportWriter>(c->fd);
}

bool HidrawGateway::writeOutputReport(int syntheticId, const std::uint8_t* data, std::size_t len) {
    Claimed* c = claimedFor(syntheticId);
    if (c == nullptr) { return false; }
    return FdReportWriter(c->fd).write(data, len);
}

} // namespace dish::source::usb
