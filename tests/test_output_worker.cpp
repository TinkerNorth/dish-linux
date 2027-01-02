// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// A Direct pad's feedback: producers post to the claim's worker and return at once, the worker
// writes on its own thread through the HID writer seam. The real writer is driven against a pipe,
// which takes a write the way a hidraw node does.

#include "source/usb/HidReportWriter.h"
#include "source/usb/OutputWorker.h"

#include "core/diagnostics/WriteVerdict.h"
#include "core/input/UsbReportParsers.h"
#include "architecture/TrackedMutex.h"

#include <catch2/catch_test_macros.hpp>

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

using dish::input::usbparse::HidParser;
using dish::source::usb::FdReportWriter;
using dish::source::usb::FeatureWrite;
using dish::source::usb::HidReportWriter;
using dish::source::usb::OutputWorker;
using dish::source::usb::writeFeatureWithRetry;
using namespace std::chrono_literals;

namespace {

// A pad that takes `delay` to accept each report, recording what it got and the thread that
// wrote each feature report. It refuses the first `featureRefusals` feature reports and every one
// whose message id is in `refusedMessages`, the way a dongle under load refuses a write; `gone`
// is a pad that was unplugged, whose every feature write says so.
struct SlowPad {
    std::chrono::milliseconds delay{0};
    int featureRefusals = 0;
    std::vector<std::uint8_t> refusedMessages;
    bool gone = false;
    mutable std::mutex mtx;
    std::vector<std::vector<std::uint8_t>> reports;
    std::vector<std::vector<std::uint8_t>> features;
    std::vector<std::thread::id> featureWriters;
    int featureCalls = 0;

    std::vector<std::vector<std::uint8_t>> got() const {
        const std::lock_guard<std::mutex> lock(mtx);
        return reports;
    }
    std::vector<std::vector<std::uint8_t>> gotFeatures() const {
        const std::lock_guard<std::mutex> lock(mtx);
        return features;
    }
    std::vector<std::thread::id> featureWriterIds() const {
        const std::lock_guard<std::mutex> lock(mtx);
        return featureWriters;
    }
    int featureCallCount() const {
        const std::lock_guard<std::mutex> lock(mtx);
        return featureCalls;
    }
};

class SlowWriter final : public HidReportWriter {
  public:
    explicit SlowWriter(SlowPad& pad) : pad_(pad) {}
    bool write(const std::uint8_t* data, std::size_t len) override {
        std::this_thread::sleep_for(pad_.delay);
        const std::lock_guard<std::mutex> lock(pad_.mtx);
        pad_.reports.emplace_back(data, data + len);
        return true;
    }
    FeatureWrite writeFeature(const std::uint8_t* data, std::size_t len) override {
        const std::lock_guard<std::mutex> lock(pad_.mtx);
        ++pad_.featureCalls;
        if (pad_.gone) { return FeatureWrite::PadGone; }
        if (pad_.featureRefusals > 0) {
            --pad_.featureRefusals;
            return FeatureWrite::Refused;
        }
        const bool messageRefused =
            len > 1 && std::find(pad_.refusedMessages.begin(), pad_.refusedMessages.end(),
                                 data[1]) != pad_.refusedMessages.end();
        if (messageRefused) { return FeatureWrite::Refused; }
        pad_.features.emplace_back(data, data + len);
        pad_.featureWriters.push_back(std::this_thread::get_id());
        return FeatureWrite::Taken;
    }

  private:
    SlowPad& pad_;
};

// The 2015 Steam Controller's config reports: report id 0 at 0, the message id at 1.
constexpr std::uint8_t kSteamClearMappings = 0x81;
constexpr std::uint8_t kSteamSetSettings = 0x87;
constexpr std::uint8_t kSteamDefaultMappings = 0x85;
constexpr std::uint8_t kSteamDefaultSettings = 0x8E;

std::vector<std::uint8_t> steamMessages(const std::vector<std::vector<std::uint8_t>>& features) {
    std::vector<std::uint8_t> out;
    for (const auto& feature : features) { out.push_back(feature.size() > 1 ? feature[1] : 0); }
    return out;
}

bool waitFor(const SlowPad& pad, std::size_t count) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pad.got().size() >= count) { return true; }
        std::this_thread::sleep_for(1ms);
    }
    return false;
}

bool waitForFeatures(const SlowPad& pad, std::size_t count) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pad.gotFeatures().size() >= count) { return true; }
        std::this_thread::sleep_for(1ms);
    }
    return false;
}

// The 2026 Steam Controller's haptic rumble report: id 0x80, the left (strong) speed at 4..5 and
// the right (weak) one at 7..8, little-endian.
bool isTritonRumbleStop(const std::vector<std::uint8_t>& report) {
    return report.size() == 10 && report[0] == 0x80 && report[4] == 0 && report[5] == 0 &&
           report[7] == 0 && report[8] == 0;
}

bool waitForRumbleStop(const SlowPad& pad) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto reports = pad.got();
        if (!reports.empty() && isTritonRumbleStop(reports.back())) { return true; }
        std::this_thread::sleep_for(1ms);
    }
    return false;
}

// The DualSense rumble report carries the strong motor's high byte at 4.
constexpr std::size_t kStrongByte = 4;

// A pad's node as a pipe: the writer gets the write end, the test reads what reached the pad.
struct PipePad {
    std::array<int, 2> fds{-1, -1};

    PipePad() { REQUIRE(::pipe2(fds.data(), O_CLOEXEC) == 0); }
    ~PipePad() {
        for (const int fd : fds) {
            if (fd >= 0) { ::close(fd); }
        }
    }
    PipePad(const PipePad&) = delete;
    PipePad& operator=(const PipePad&) = delete;
    PipePad(PipePad&&) = delete;
    PipePad& operator=(PipePad&&) = delete;

    int node() const { return fds[1]; }
    int pad() const { return fds[0]; }
};

} // namespace

TEST_CASE("a slow pad never delays the thread posting its feedback", "[output-worker]") {
    SlowPad pad;
    pad.delay = 100ms;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::DualSense);
    auto slowest = std::chrono::steady_clock::duration::zero();
    for (int i = 0; i < 50; ++i) {
        const auto started = std::chrono::steady_clock::now();
        worker.postRumble(static_cast<std::uint16_t>(i << 8), 0);
        slowest = std::max(slowest, std::chrono::steady_clock::now() - started);
    }
    CHECK(slowest < 20ms);
    CHECK(waitFor(pad, 1));
    worker.stop();
}

TEST_CASE("the newest feedback wins over a stale one", "[output-worker]") {
    SlowPad pad;
    pad.delay = 150ms;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::DualSense);
    worker.postRumble(0x1000, 0);
    // The first write is under way now; these two land while the pad is busy.
    std::this_thread::sleep_for(20ms);
    worker.postRumble(0x2000, 0);
    worker.postRumble(0x3000, 0);
    REQUIRE(waitFor(pad, 2));
    std::this_thread::sleep_for(400ms);
    const auto reports = pad.got();
    REQUIRE(reports.size() == 2U);
    CHECK(reports[0][kStrongByte] == 0x10);
    CHECK(reports[1][kStrongByte] == 0x30);
    worker.stop();
}

TEST_CASE("a stopped worker writes nothing more", "[output-worker]") {
    SlowPad pad;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::DualSense);
    worker.stop();
    worker.postLightbar(1, 2, 3);
    std::this_thread::sleep_for(50ms);
    CHECK(pad.got().empty());
    worker.stop();
}

TEST_CASE("a 2026 Steam Controller's worker sends its quiet settings at once",
          "[output-worker][triton]") {
    // The claim sends none itself; the worker owns them, at once and every 3 s.
    SlowPad pad;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::SteamTriton);
    REQUIRE(waitForFeatures(pad, 2));
    const auto features = pad.gotFeatures();
    REQUIRE(features[0].size() == 64U);
    CHECK(features[0][0] == 0x01); // feature report 1
    CHECK(features[0][3] == 9);    // SETTING_LIZARD_MODE
    CHECK(features[0][4] == 0);    // LIZARD_MODE_OFF
    REQUIRE(features[1].size() == 64U);
    CHECK(features[1][3] == 48);   // SETTING_IMU_MODE
    CHECK(features[1][4] == 0x18); // raw accel | raw gyro
    CHECK(pad.got().empty());
    worker.stop();
}

TEST_CASE("a running 2026 rumble is sent again until a stop", "[output-worker][triton]") {
    // The pad's haptics stop on their own about 50 ms after a write, so the
    // worker repeats a running rumble every 40 ms and a stop once.
    SlowPad pad;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::SteamTriton);
    worker.postRumble(0x8000, 0x4000);
    REQUIRE(waitFor(pad, 4));
    for (const auto& report : pad.got()) {
        REQUIRE(report.size() == 10U);
        CHECK(report[0] == 0x80);
        CHECK(report[5] == 0x80); // strong, high byte
        CHECK(report[8] == 0x40); // weak, high byte
    }
    worker.postRumble(0, 0);
    REQUIRE(waitForRumbleStop(pad));
    const std::size_t afterStop = pad.got().size();
    std::this_thread::sleep_for(200ms);
    CHECK(pad.got().size() == afterStop);
    worker.stop();
}

TEST_CASE("a 2015 Steam Controller's worker quiets a pad that is there, off the posting thread",
          "[output-worker][steam]") {
    SlowPad pad;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::SteamController);
    const auto started = std::chrono::steady_clock::now();
    worker.postPadLink(true);
    CHECK(std::chrono::steady_clock::now() - started < 20ms);
    REQUIRE(waitForFeatures(pad, 2));
    const auto features = pad.gotFeatures();
    REQUIRE(features[0].size() == 65U);
    CHECK(features[0][0] == 0x00);
    CHECK(steamMessages(features) ==
          std::vector<std::uint8_t>{kSteamClearMappings, kSteamSetSettings});
    for (const auto& writer : pad.featureWriterIds()) {
        CHECK(writer != std::this_thread::get_id());
    }
    CHECK(pad.got().empty());
    worker.postPadLink(false);
    worker.stop();
}

TEST_CASE("a worker handed back takes the 2015 pad's settings off it", "[output-worker][steam]") {
    SlowPad pad;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::SteamController);
    worker.postPadLink(true);
    REQUIRE(waitForFeatures(pad, 2));
    worker.stop();
    CHECK(steamMessages(pad.gotFeatures()) ==
          std::vector<std::uint8_t>{kSteamClearMappings, kSteamSetSettings, kSteamDefaultMappings,
                                    kSteamDefaultSettings, kSteamSetSettings});
}

TEST_CASE("a controller that left holds nothing to take back", "[output-worker][steam]") {
    SlowPad pad;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::SteamController);
    worker.postPadLink(true);
    REQUIRE(waitForFeatures(pad, 2));
    worker.postPadLink(false);
    worker.stop();
    CHECK(pad.gotFeatures().size() == 2U);
}

TEST_CASE("a slot whose controller never came is written nothing", "[output-worker][steam]") {
    SlowPad pad;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::SteamController);
    std::this_thread::sleep_for(50ms);
    worker.stop();
    CHECK(pad.featureCallCount() == 0);
}

TEST_CASE("a quiet the dongle refuses is offered again", "[output-worker][steam]") {
    SlowPad pad;
    pad.featureRefusals = 2;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::SteamController);
    worker.postPadLink(true);
    REQUIRE(waitForFeatures(pad, 2));
    CHECK(pad.featureCallCount() == 4);
    CHECK(steamMessages(pad.gotFeatures()) ==
          std::vector<std::uint8_t>{kSteamClearMappings, kSteamSetSettings});
    worker.postPadLink(false);
    worker.stop();
}

TEST_CASE("a quiet that took part-way is undone at once, and what the pad refused to take back "
          "is offered again at the hand-back",
          "[output-worker][steam]") {
    // The second report is offered 25 times, 20 ms apart, then the restore sequence goes, whose
    // last report meets the same refusal, so the pad still holds settings of ours and the
    // hand-back offers the restore once more.
    SlowPad pad;
    pad.refusedMessages = {kSteamSetSettings};
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::SteamController);
    worker.postPadLink(true);
    REQUIRE(waitForFeatures(pad, 3));
    CHECK(steamMessages(pad.gotFeatures()) == std::vector<std::uint8_t>{kSteamClearMappings,
                                                                        kSteamDefaultMappings,
                                                                        kSteamDefaultSettings});
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (pad.featureCallCount() < 1 + 25 + 2 + 25 &&
           std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(1ms);
    }
    worker.stop();
    CHECK(pad.featureCallCount() == 1 + 25 + 2 + 25 + 2 + 25);
    CHECK(steamMessages(pad.gotFeatures()) ==
          std::vector<std::uint8_t>{kSteamClearMappings, kSteamDefaultMappings,
                                    kSteamDefaultSettings, kSteamDefaultMappings,
                                    kSteamDefaultSettings});
}

TEST_CASE("a quiet whose first report never reached the pad has nothing to undo",
          "[output-worker][steam]") {
    SlowPad pad;
    pad.refusedMessages = {kSteamClearMappings};
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::SteamController);
    worker.postPadLink(true);
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (pad.featureCallCount() < 25 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(1ms);
    }
    worker.stop();
    CHECK(pad.featureCallCount() == 25);
    CHECK(pad.gotFeatures().empty());
}

TEST_CASE("a 2026 slot's settings are taken back only from a controller that is there",
          "[output-worker][triton]") {
    SECTION("no controller: the settings went to the slot, nothing comes back") {
        SlowPad pad;
        OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::SteamTriton);
        REQUIRE(waitForFeatures(pad, 2));
        worker.stop();
        CHECK(pad.gotFeatures().size() == 2U);
    }
    SECTION("a controller there: the IMU off, then lizard mode back on") {
        SlowPad pad;
        OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::SteamTriton);
        REQUIRE(waitForFeatures(pad, 2));
        worker.postPadLink(true);
        worker.stop();
        const auto features = pad.gotFeatures();
        REQUIRE(features.size() == 4U);
        CHECK(features[2][3] == 48); // SETTING_IMU_MODE
        CHECK(features[2][4] == 0);  // off
        CHECK(features[3][3] == 9);  // SETTING_LIZARD_MODE
        CHECK(features[3][4] == 1);  // on
    }
}

TEST_CASE("what is posted before the worker starts is taken when it does", "[output-worker]") {
    SlowPad pad;
    OutputWorker worker(HidParser::SteamController);
    worker.postPadLink(true);
    std::this_thread::sleep_for(20ms);
    CHECK(pad.featureCallCount() == 0);
    worker.start(std::make_unique<SlowWriter>(pad));
    REQUIRE(waitForFeatures(pad, 2));
    worker.postPadLink(false);
    worker.stop();
}

TEST_CASE("a refused feature write is offered again, and a taken one ends the offers",
          "[output-worker][hid]") {
    SlowPad pad;
    pad.featureRefusals = 2;
    SlowWriter writer(pad);
    const std::array<std::uint8_t, 3> report{0x00, kSteamClearMappings, 0x00};
    CHECK(writeFeatureWithRetry(writer, report.data(), report.size(), 5));
    CHECK(pad.featureCallCount() == 3);
    pad.featureRefusals = 10;
    CHECK_FALSE(writeFeatureWithRetry(writer, report.data(), report.size(), 3));
    CHECK(pad.featureCallCount() == 6);
}

TEST_CASE("a pad that is gone is not offered a feature write again", "[output-worker][hid]") {
    SlowPad pad;
    pad.gone = true;
    SlowWriter writer(pad);
    const std::array<std::uint8_t, 3> report{0x00, kSteamClearMappings, 0x00};
    const auto started = std::chrono::steady_clock::now();
    CHECK_FALSE(writeFeatureWithRetry(writer, report.data(), report.size(), 25));
    CHECK(pad.featureCallCount() == 1);
    CHECK(std::chrono::steady_clock::now() - started < 100ms);
}

TEST_CASE("a worker abandoned with its pad takes nothing back", "[output-worker][steam]") {
    SlowPad pad;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::SteamController);
    worker.postPadLink(true);
    REQUIRE(waitForFeatures(pad, 2));
    worker.abandon();
    CHECK(pad.featureCallCount() == 2);
    // Whichever end is asked for first stands.
    worker.stop();
    CHECK(pad.featureCallCount() == 2);
}

TEST_CASE("a quiet that fails because the pad is gone gives up at once and holds nothing",
          "[output-worker][steam]") {
    // The quiet's first report once: no 25 offers, no 20 ms pauses, and nothing to undo.
    SlowPad pad;
    pad.gone = true;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::SteamController);
    const auto started = std::chrono::steady_clock::now();
    worker.postPadLink(true);
    const auto deadline = started + 3s;
    while (pad.featureCallCount() < 1 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(1ms);
    }
    worker.stop();
    CHECK(pad.featureCallCount() == 1);
    CHECK(std::chrono::steady_clock::now() - started < 500ms);
}

TEST_CASE("a family with nothing on a clock writes only what it is asked", "[output-worker]") {
    SlowPad pad;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::DualSense);
    worker.postRumble(0x8000, 0);
    REQUIRE(waitFor(pad, 1));
    std::this_thread::sleep_for(150ms);
    CHECK(pad.got().size() == 1U);
    CHECK(pad.gotFeatures().empty());
    worker.stop();
}

TEST_CASE("a family without the surface writes nothing and counts the refusal", "[output-worker]") {
    SlowPad pad;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::DualShock4);
    worker.postPlayerLeds(0x01);
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (worker.failedWrites() == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(1ms);
    }
    CHECK(worker.failedWrites() == 1U);
    CHECK(pad.got().empty());
}

TEST_CASE("the fd writer hands the node the report exactly as built", "[output-worker][hid]") {
    PipePad pipe;
    FdReportWriter writer(pipe.node());
    const std::array<std::uint8_t, 3> report{0x05, 0x11, 0x22};
    CHECK(writer.write(report.data(), report.size()));
    CHECK_FALSE(writer.write(report.data(), 0));
    CHECK_FALSE(writer.write(nullptr, report.size()));
    std::array<std::uint8_t, 8> got{};
    const ssize_t read = ::read(pipe.pad(), got.data(), got.size());
    REQUIRE(read == 3);
    CHECK(got == std::array<std::uint8_t, 8>{0x05, 0x11, 0x22, 0, 0, 0, 0, 0});
}

TEST_CASE("the fd writer refuses a node that is not open", "[output-worker][hid]") {
    FdReportWriter writer(-1);
    const std::array<std::uint8_t, 3> report{0x05, 0x11, 0x22};
    CHECK_FALSE(writer.write(report.data(), report.size()));
}

TEST_CASE("a feature write that failed because the device left says the pad is gone",
          "[output-worker][hid]") {
    using dish::source::usb::featureWriteOutcomeOf;
    CHECK(featureWriteOutcomeOf(ENODEV) == FeatureWrite::PadGone);
    CHECK(featureWriteOutcomeOf(ENXIO) == FeatureWrite::PadGone);
    CHECK(featureWriteOutcomeOf(EPIPE) == FeatureWrite::Refused);
    CHECK(featureWriteOutcomeOf(EIO) == FeatureWrite::Refused);
}

TEST_CASE("the fd writer reports a feature write the node refuses", "[output-worker][hid]") {
    // A pipe takes no HIDIOCSFEATURE, the way a node that is no hidraw would not.
    PipePad pipe;
    FdReportWriter writer(pipe.node());
    const std::array<std::uint8_t, 3> report{0x01, 0x87, 0x03};
    CHECK(writer.writeFeature(report.data(), report.size()) == FeatureWrite::Refused);
    CHECK(writer.writeFeature(report.data(), 0) == FeatureWrite::Refused);
    CHECK(writer.writeFeature(nullptr, report.size()) == FeatureWrite::Refused);
    FdReportWriter closed(-1);
    CHECK(closed.writeFeature(report.data(), report.size()) == FeatureWrite::Refused);
}

TEST_CASE("the fd writer keeps the errno of the write that failed", "[output-worker][hid]") {
    PipePad pipe;
    const std::array<std::uint8_t, 3> report{0x05, 0x11, 0x22};
    // The pipe's read end takes no write, the way a node opened for reading would not.
    FdReportWriter readOnly(pipe.pad());
    CHECK_FALSE(readOnly.write(report.data(), report.size()));
    CHECK(readOnly.lastError() == static_cast<std::uint32_t>(EBADF));
    SECTION("a feature report the node is no hidraw for") {
        FdReportWriter writer(pipe.node());
        CHECK(writer.writeFeature(report.data(), report.size()) == FeatureWrite::Refused);
        CHECK(writer.lastError() == static_cast<std::uint32_t>(ENOTTY));
        SECTION("a write that goes clears it") {
            CHECK(writer.write(report.data(), report.size()));
            CHECK(writer.lastError() == 0U);
        }
    }
    SECTION("a call refused before the kernel saw it has no code") {
        CHECK_FALSE(readOnly.write(nullptr, report.size()));
        CHECK(readOnly.lastError() == 0U);
    }
}

namespace {

// A pad that refuses every report the way an unplugged one does.
class RefusingWriter final : public HidReportWriter {
  public:
    bool write(const std::uint8_t* /*data*/, std::size_t /*len*/) override { return false; }
    std::uint32_t lastError() const override { return kDeviceGone; }

    static constexpr std::uint32_t kDeviceGone = ENODEV;
};

std::optional<dish::diagnostics::WriteVerdict> waitForVerdict(const OutputWorker& worker) {
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (std::chrono::steady_clock::now() < deadline) {
        if (const auto verdict = worker.lastWrite()) { return verdict; }
        std::this_thread::sleep_for(1ms);
    }
    return std::nullopt;
}

} // namespace

TEST_CASE("a worker that has written nothing has no verdict", "[output-worker][diagnostics]") {
    SlowPad pad;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::DualSense);
    CHECK_FALSE(worker.lastWrite().has_value());
    worker.stop();
}

TEST_CASE("the last write's verdict names its route, report id and outcome",
          "[output-worker][diagnostics]") {
    SlowPad pad;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::DualSense);
    worker.postRumble(0x4000, 0);
    REQUIRE(waitFor(pad, 1));
    const auto verdict = waitForVerdict(worker);
    REQUIRE(verdict.has_value());
    CHECK(verdict->route == dish::diagnostics::WriteRoute::InterruptOut);
    CHECK(verdict->reportId == pad.got().front()[0]);
    CHECK(verdict->ok);
    CHECK(verdict->osError == 0U);
    CHECK(verdict->atMs > 0);
    worker.stop();
}

TEST_CASE("a refused write keeps the kernel's errno", "[output-worker][diagnostics]") {
    OutputWorker worker(std::make_unique<RefusingWriter>(), HidParser::DualSense);
    worker.postRumble(0x4000, 0);
    const auto verdict = waitForVerdict(worker);
    REQUIRE(verdict.has_value());
    CHECK_FALSE(verdict->ok);
    CHECK(verdict->osError == RefusingWriter::kDeviceGone);
    CHECK(dish::diagnostics::osErrorName(verdict->osError) == "ENODEV");
    CHECK(worker.failedWrites() >= 1U);
    worker.abandon();
}

TEST_CASE("a feature write's verdict is a SET_REPORT", "[output-worker][diagnostics]") {
    SlowPad pad;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::SteamTriton);
    REQUIRE(waitForFeatures(pad, 1));
    const auto verdict = waitForVerdict(worker);
    REQUIRE(verdict.has_value());
    CHECK(verdict->route == dish::diagnostics::WriteRoute::SetReport);
    CHECK(verdict->ok);
    worker.stop();
}

TEST_CASE("a Direct pad's running motors and stiff triggers stop when its claim ends",
          "[output-worker]") {
    SlowPad pad;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::DualSense);
    std::array<std::uint8_t, dish::input::usbout::kTriggerEffectBlockBytes> stiff{};
    stiff[0] = 0x02;
    stiff[1] = 0x90;
    worker.postRumble(0x8000, 0x4000);
    worker.postTriggerEffects(stiff, stiff);
    REQUIRE(waitFor(pad, 2));
    worker.stop();
    const auto reports = pad.got();
    REQUIRE(reports.size() >= 4U);
    // Rumble stop report (motor bytes 3 & 4 zeroed) followed by released triggers (mode 0 at
    // 11/22).
    const auto& rumbleStop = reports[reports.size() - 2];
    CHECK(rumbleStop.at(3) == 0U);
    CHECK(rumbleStop.at(4) == 0U);
    const auto& triggerRelease = reports.back();
    CHECK(triggerRelease.at(11) == 0U);
    CHECK(triggerRelease.at(22) == 0U);
}

TEST_CASE("OutputWorker::stopMotors halts rumble and optionally releases stiff triggers",
          "[output-worker]") {
    SlowPad pad;
    OutputWorker worker(std::make_unique<SlowWriter>(pad), HidParser::DualSense);
    std::array<std::uint8_t, dish::input::usbout::kTriggerEffectBlockBytes> stiff{};
    stiff[0] = 0x02;
    stiff[1] = 0x90;
    worker.postRumble(0x8000, 0x4000);
    worker.postTriggerEffects(stiff, stiff);
    REQUIRE(waitFor(pad, 2));

    worker.stopMotors(/*releaseTriggers=*/false);
    REQUIRE(waitFor(pad, 3));
    const auto afterRumbleStop = pad.got().back();
    CHECK(afterRumbleStop.at(3) == 0U);
    CHECK(afterRumbleStop.at(4) == 0U);

    worker.stopMotors(/*releaseTriggers=*/true);
    REQUIRE(waitFor(pad, 4));
    const auto afterTriggerRelease = pad.got().back();
    CHECK(afterTriggerRelease.at(11) == 0U);
    CHECK(afterTriggerRelease.at(22) == 0U);
    worker.stop();
}
