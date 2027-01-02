// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/usb/OutputWorker.h"

#include "core/Bits.h"
#include "architecture/TrackedMutex.h"

#include <chrono>
#include <optional>
#include <utility>

namespace dish::source::usb {

namespace {

// A fresh claim's shadow: every handoff still owed, nothing driven yet.
input::usbout::FeedbackState claimFeedbackState(bool ds5VibrationV2) {
    input::usbout::FeedbackState st;
    st.ds5VibrationV2 = ds5VibrationV2;
    return st;
}

} // namespace

OutputWorker::OutputWorker(input::usbparse::HidParser parser)
    : parser_(parser), cadence_(parser, Clock::now()) {}

OutputWorker::OutputWorker(std::unique_ptr<HidReportWriter> writer,
                           input::usbparse::HidParser parser, bool ds5VibrationV2)
    : OutputWorker(parser) {
    start(std::move(writer), ds5VibrationV2);
}

OutputWorker::~OutputWorker() { stop(); }

void OutputWorker::start(std::unique_ptr<HidReportWriter> writer, bool ds5VibrationV2) {
    writer_ = std::move(writer);
    state_ = claimFeedbackState(ds5VibrationV2);
    thread_ = std::thread([this] { run(); });
}

void OutputWorker::stop() { end(ClaimEnd::PadHandedBack); }

void OutputWorker::abandon() { end(ClaimEnd::PadGone); }

void OutputWorker::end(ClaimEnd how) {
    const bool first = !ending_.exchange(true, std::memory_order_seq_cst);
    if (first) {
        end_.store(how, std::memory_order_seq_cst);
        stopping_.store(true, std::memory_order_seq_cst);
        wake_.notify();
    }
    if (thread_.joinable()) { thread_.join(); }
}

void OutputWorker::postRumble(std::uint16_t strong, std::uint16_t weak) {
    mailbox_.postRumble(strong, weak, 0);
    wake_.notify();
}

void OutputWorker::postLightbar(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    mailbox_.postLightbar(r, g, b);
    wake_.notify();
}

void OutputWorker::postPlayerLeds(std::uint8_t ledMask) {
    mailbox_.postPlayerLeds(ledMask);
    wake_.notify();
}

void OutputWorker::postTriggerEffects(
    const std::array<std::uint8_t, input::usbout::kTriggerEffectBlockBytes>& left,
    const std::array<std::uint8_t, input::usbout::kTriggerEffectBlockBytes>& right) {
    mailbox_.postTriggerEffects(left, right);
    wake_.notify();
}

void OutputWorker::postMicLed(std::uint8_t state) {
    mailbox_.postMicLed(state);
    wake_.notify();
}

void OutputWorker::stopMotors(bool releaseTriggers) {
    if (mailbox_.stopMotors(releaseTriggers)) { wake_.notify(); }
}

void OutputWorker::postPadLink(bool linked) {
    mailbox_.postPadLink(linked);
    wake_.notify();
}

void OutputWorker::run() {
    const thread::ScopedThreadRole role(thread::ThreadRole::Other);
    while (!stopping_.load(std::memory_order_seq_cst)) {
        sleepUntilWorkOrDue();
        const Clock::time_point now = Clock::now();
        if (const auto taken = mailbox_.take()) { writeTaken(*taken, now); }
        writeDueCadence(now);
    }
    switch (end_.load(std::memory_order_seq_cst)) {
    case ClaimEnd::PadHandedBack:
        handBack();
        return;
    case ClaimEnd::PadGone:
        return;
    }
}

bool OutputWorker::hasWork() const {
    return stopping_.load(std::memory_order_seq_cst) || mailbox_.pending();
}

// A family with nothing on a clock sleeps until it has work, as it always has; one that owes its
// pad a write sleeps no later than that write is due.
void OutputWorker::sleepUntilWorkOrDue() {
    const std::optional<Clock::time_point> due = cadence_.nextDue();
    if (!due.has_value()) {
        wake_.sleepUnless([this] { return hasWork(); });
        return;
    }
    wake_.sleepUnlessUntil([this] { return hasWork(); }, *due);
}

// The Switch Pro takes a packet only when its low nibble advances.
std::uint8_t OutputWorker::nextSeq() {
    seq_ = bits::lowByte((bits::u32(seq_) + 1U) & 0x0FU);
    return seq_;
}

void OutputWorker::countWrite(bool wrote) {
    if (wrote) {
        writes_.fetch_add(1, std::memory_order_release);
        return;
    }
    failedWrites_.fetch_add(1, std::memory_order_release);
}

void OutputWorker::writeReport(const std::uint8_t* report, std::size_t n) {
    if (n == 0) {
        countWrite(false);
        return;
    }
    const bool wrote = writer_->write(report, n);
    countWrite(wrote);
    recordVerdict(diagnostics::WriteRoute::InterruptOut, report, n, wrote);
}

void OutputWorker::writeFeatureReport(const std::uint8_t* report, std::size_t n) {
    if (n == 0) {
        countWrite(false);
        return;
    }
    const bool wrote = writer_->writeFeature(report, n) == FeatureWrite::Taken;
    countWrite(wrote);
    recordVerdict(diagnostics::WriteRoute::SetReport, report, n, wrote);
}

void OutputWorker::recordVerdict(diagnostics::WriteRoute route, const std::uint8_t* report,
                                 std::size_t n, bool ok) {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const auto atMs = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
    const diagnostics::WriteVerdict verdict =
        diagnostics::verdictOf(route, report, n, ok, writer_->lastError(), atMs);
    verdictLock_.beginWrite();
    verdict_.store(verdict);
    verdictLock_.endWrite();
}

std::optional<diagnostics::WriteVerdict> OutputWorker::lastWrite() const {
    diagnostics::WriteVerdict copy{};
    const bool whole = verdictLock_.read([this, &copy] { copy = verdict_.load(); });
    if (!whole || !copy.written) { return std::nullopt; }
    return copy;
}

// A rumble write, the host's or the cadence's repeat of it, starts the pad's repeat clock over.
void OutputWorker::writeRumble(std::uint16_t strong, std::uint16_t weak, Clock::time_point now) {
    std::array<std::uint8_t, input::usbout::kMaxOutputReportBytes> report{};
    writeReport(report.data(),
                input::usbout::buildRumbleReport(parser_, state_, strong, weak, nextSeq(),
                                                 report.data(), report.size()));
    rumbleStrong_ = strong;
    rumbleWeak_ = weak;
    const bool running = strong != 0 || weak != 0;
    cadence_.rumbleSent(now, running);
}

// The settings the pad must keep receiving, each a whole feature report.
void OutputWorker::writeKeepalive(Clock::time_point now) {
    std::array<std::uint8_t, input::usbparse::kMaxKeepaliveReportBytes> report{};
    for (int i = 0;; ++i) {
        const std::size_t n =
            input::usbparse::buildKeepaliveReport(parser_, i, report.data(), report.size());
        if (n == 0) { break; }
        writeFeatureReport(report.data(), n);
    }
    cadence_.settingsSent(now);
}

void OutputWorker::writeDueCadence(Clock::time_point now) {
    if (cadence_.settingsDue(now)) { writeKeepalive(now); }
    if (cadence_.rumbleDue(now)) { writeRumble(rumbleStrong_, rumbleWeak_, now); }
}

// A controller that arrives is given the family's settings and holds them; one that leaves took
// them with it (a returning pad has rebooted), so there is nothing to take back.
void OutputWorker::padLinkMoved(bool linked) {
    if (!linked) {
        holdsSettings_ = false;
        return;
    }
    holdsSettings_ = settingsApplied();
}

// What a pad that is there gets: the 2015 pad its quiet sequence, now; a family whose settings
// ride the cadence (the 2026 pad) holds them within a period of arriving with no write of this
// one's. True when the pad holds settings a hand-back must take off again.
bool OutputWorker::settingsApplied() {
    const bool steam2015 = parser_ == input::usbparse::HidParser::SteamController;
    if (steam2015) { return quietSteamPad(); }
    return cadence_.sendsSettings();
}

// A quiet that took part-way is undone at once, so a pad is never left between the two; one whose
// first report never reached the pad changed nothing and has nothing to undo. True while the pad
// holds settings of ours.
bool OutputWorker::quietSteamPad() {
    const ConfigWrite quiet = writeConfig(input::usbparse::SteamConfig::Quiet);
    if (quiet.whole) { return true; }
    if (quiet.taken == 0) { return false; }
    const ConfigWrite restore = writeConfig(input::usbparse::SteamConfig::Restore);
    return !restore.whole;
}

// One config direction, report by report, each offered the family's number of times; the first
// report the pad never took ends the sequence.
OutputWorker::ConfigWrite OutputWorker::writeConfig(input::usbparse::SteamConfig stage) {
    std::array<std::uint8_t, input::usbparse::kMaxConfigReportBytes> report{};
    const int attempts = input::usbparse::configWriteAttempts(parser_);
    ConfigWrite outcome;
    for (int i = 0;; ++i) {
        const std::size_t n =
            input::usbparse::buildPadConfigReport(parser_, stage, i, report.data(), report.size());
        if (n == 0) {
            outcome.whole = true;
            return outcome;
        }
        const bool took = writeFeatureWithRetry(*writer_, report.data(), n, attempts);
        countWrite(took);
        recordVerdict(diagnostics::WriteRoute::SetReport, report.data(), n, took);
        if (!took) { return outcome; }
        ++outcome.taken;
    }
}

// Stops any running motors, lets go of stiff triggers, and takes Steam settings back off the pad
// before the claim ends: a link that moved just before stop still counts (a departed pad gets
// nothing written to it).
void OutputWorker::handBack() {
    const std::optional<input::OutputMailbox::Taken> taken = mailbox_.takeLast();
    if (taken.has_value() && (taken->kinds & input::output::kPadLink) != 0) {
        const bool there = taken->state.padLinked;
        holdsSettings_ = there && (holdsSettings_ || cadence_.sendsSettings());
        if (!there) { return; }
    }
    if (taken.has_value()) {
        if ((taken->kinds & input::output::kRumble) != 0 &&
            input::usbparse::parserHasRumble(parser_)) {
            writeRumble(0, 0, Clock::now());
        }
        if ((taken->kinds & input::output::kTriggerEffects) != 0 &&
            input::usbout::parserHasTriggerEffects(parser_)) {
            std::array<std::uint8_t, input::usbout::kMaxOutputReportBytes> report{};
            writeReport(report.data(),
                        input::usbout::buildTriggerEffectsReport(
                            parser_, state_, taken->state.leftTrigger.data(),
                            taken->state.rightTrigger.data(), report.data(), report.size()));
        }
    }
    if (!holdsSettings_) { return; }
    holdsSettings_ = !writeConfig(input::usbparse::SteamConfig::Restore).whole;
}

// One report per pending kind, in a fixed order, each from the newest state the mailbox held. The
// link first: a pad that just arrived is quieted before anything else reaches it.
void OutputWorker::writeTaken(const input::OutputMailbox::Taken& taken, Clock::time_point now) {
    namespace output = input::output;
    namespace usbout = input::usbout;
    const input::OutputState& s = taken.state;
    std::array<std::uint8_t, usbout::kMaxOutputReportBytes> report{};
    if ((taken.kinds & output::kPadLink) != 0) { padLinkMoved(s.padLinked); }
    if ((taken.kinds & output::kRumble) != 0) { writeRumble(s.strong, s.weak, now); }
    if ((taken.kinds & output::kLightbar) != 0) {
        writeReport(report.data(), usbout::buildLightbarReport(parser_, state_, s.r, s.g, s.b,
                                                               report.data(), report.size()));
    }
    if ((taken.kinds & output::kTriggerEffects) != 0) {
        writeReport(report.data(), usbout::buildTriggerEffectsReport(
                                       parser_, state_, s.leftTrigger.data(), s.rightTrigger.data(),
                                       report.data(), report.size()));
    }
    if ((taken.kinds & output::kPlayerLeds) != 0) {
        writeReport(report.data(),
                    usbout::buildPlayerLedsReport(parser_, state_, s.ledMask, nextSeq(),
                                                  report.data(), report.size()));
    }
    if ((taken.kinds & output::kMicLed) != 0) {
        writeReport(report.data(), usbout::buildMicMuteLedReport(parser_, state_, s.micLedState,
                                                                 report.data(), report.size()));
    }
}

} // namespace dish::source::usb
