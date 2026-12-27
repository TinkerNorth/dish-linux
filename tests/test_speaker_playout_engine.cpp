// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// SpeakerPlayoutEngine (source/audio/SpeakerPlayoutEngine.h) against the fake
// gateway and a scriptable decoder. The load-bearing claims: frames route by
// (connection, controller index); playback starts only once the two-frame
// cushion is queued; a gap takes the FEC path with the reorder window's
// carrier; a drained queue is re-cushioned with silence; and a voice
// reconciled away is closed.

#include "source/audio/SpeakerPlayoutEngine.h"

#include "FakeAudioGateway.h"
#include "core/audio/AudioEnginePolicy.h"
#include "core/model/Protocol.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

using dish::audio::RefusedSlots;
using dish::source::audio::AudioDeviceGateway;
using dish::source::audio::kNoAudioDevice;
using dish::source::audio::PlayoutDispatch;
using dish::source::audio::PlayoutLane;
using dish::source::audio::SpeakerPlayoutEngine;
using dish::source::audio::SpeakerVoiceTarget;
using dish::test::FakeAudioGateway;

namespace proto = dish::proto;

namespace {

constexpr std::size_t kFrame = static_cast<std::size_t>(proto::kAudioFrameSamples);
constexpr std::size_t kWindowSamples = kFrame * 2; // stereo interleaved

// Fills every decoded window with a marker so the queue contents say which
// path produced them: packet decodes carry the packet's first byte, FEC
// recoveries carry 0x7E00 + carrier length, concealment 0x7C00.
class FakeDecoder : public dish::audio::IAudioDecoder {
  public:
    struct State {
        int decodes = 0;
        int fecs = 0;
        int conceals = 0;
    };
    explicit FakeDecoder(std::shared_ptr<State> state) : state_(std::move(state)) {}

    std::size_t decode(const std::uint8_t* opus, std::size_t opusLen, std::int16_t* pcm,
                       std::size_t maxFrames) override {
        if (opus == nullptr || opusLen == 0 || maxFrames < kFrame) { return 0; }
        state_->decodes++;
        fill(pcm, static_cast<std::int16_t>(opus[0]));
        return kFrame;
    }
    std::size_t conceal(std::int16_t* pcm, std::size_t maxFrames) override {
        if (maxFrames < kFrame) { return 0; }
        state_->conceals++;
        fill(pcm, 0x7C00);
        return kFrame;
    }
    std::size_t decodeFec(const std::uint8_t* opus, std::size_t opusLen, std::int16_t* pcm,
                          std::size_t maxFrames) override {
        if (opus == nullptr || opusLen == 0) { return conceal(pcm, maxFrames); }
        if (maxFrames < kFrame) { return 0; }
        state_->fecs++;
        fill(pcm, static_cast<std::int16_t>(0x7E00 + static_cast<int>(opusLen)));
        return kFrame;
    }

  private:
    static void fill(std::int16_t* pcm, std::int16_t value) {
        for (std::size_t i = 0; i < kWindowSamples; i++) { pcm[i] = value; }
    }
    std::shared_ptr<State> state_;
};

struct Harness {
    FakeAudioGateway gateway;
    std::shared_ptr<FakeDecoder::State> decoderState = std::make_shared<FakeDecoder::State>();
    // Inline: a frame is decoded before deliver() returns, so the queue reads
    // true the moment a frame lands; the playout thread has its own case.
    SpeakerPlayoutEngine engine{&gateway,
                                [this] { return std::make_unique<FakeDecoder>(decoderState); },
                                PlayoutDispatch::Inline};

    static SpeakerVoiceTarget voice(const std::string& conn, int idx, const std::string& slot,
                                    const std::string& device,
                                    PlayoutLane lane = PlayoutLane::Speaker, int channels = 2) {
        SpeakerVoiceTarget t;
        t.connectionId = conn;
        t.controllerIndex = idx;
        t.slotId = slot;
        t.playbackDeviceName = device;
        t.lane = lane;
        t.deviceChannels = channels;
        return t;
    }

    void frame(const std::string& conn, int idx, std::uint16_t seq, std::uint8_t marker,
               PlayoutLane lane = PlayoutLane::Speaker) {
        const std::uint8_t opus[4] = {marker, 1, 2, 3};
        engine.deliver(conn, idx, lane, seq, opus, sizeof(opus));
    }
};

} // namespace

TEST_CASE("frames queue on the voice's own device and start at the cushion", "[audio][playout]") {
    Harness h;
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "Speakers (Wireless Controller)")});
    CHECK(h.engine.playingFor("slot"));
    auto* playback = h.gateway.playbackFor("Speakers (Wireless Controller)");
    REQUIRE(playback != nullptr);

    // First frame: queued, but the device stays paused — starting an empty
    // device plays one window and clicks on the underrun.
    h.frame("sat", 0, 0, 0x11);
    CHECK(playback->queued.size() == kWindowSamples);
    CHECK(playback->queued.front() == 0x11);
    CHECK_FALSE(playback->resumed);

    // Second frame reaches the two-window cushion: now it starts.
    h.frame("sat", 0, 1, 0x22);
    CHECK(playback->queued.size() == 2 * kWindowSamples);
    CHECK(playback->resumed);
    CHECK(h.decoderState->decodes == 2);
}

TEST_CASE("a frame for a voice nobody holds is dropped", "[audio][playout]") {
    Harness h;
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk")});
    h.frame("sat", 1, 0, 0x11);   // wrong index
    h.frame("other", 0, 0, 0x11); // wrong connection
    CHECK(h.decoderState->decodes == 0);
    CHECK(h.gateway.playbackFor("spk")->queued.empty());
}

TEST_CASE("a reorder heals and a loss takes the FEC path with the carrier", "[audio][playout]") {
    Harness h;
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk")});
    auto* playback = h.gateway.playbackFor("spk");

    h.frame("sat", 0, 0, 0x10);
    h.frame("sat", 0, 1, 0x11);
    // 2 lost; 3 held (proves nothing yet), 4 declares the loss.
    h.frame("sat", 0, 3, 0x13);
    CHECK(h.decoderState->decodes == 2); // 3 is held, not played
    h.frame("sat", 0, 4, 0x14);
    // Gap for 2 (FEC off packet 3, the 4-byte carrier), then 3 and 4 in order.
    CHECK(h.decoderState->fecs == 1);
    CHECK(h.decoderState->decodes == 4);
    REQUIRE(playback->queued.size() == 5 * kWindowSamples);
    CHECK(playback->queued[2 * kWindowSamples] == static_cast<std::int16_t>(0x7E04));
    CHECK(playback->queued[3 * kWindowSamples] == 0x13);
    CHECK(playback->queued[4 * kWindowSamples] == 0x14);
}

TEST_CASE("a duplicate or late frame queues nothing", "[audio][playout]") {
    Harness h;
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk")});
    h.frame("sat", 0, 5, 0x15);
    h.frame("sat", 0, 5, 0x15); // duplicate: its slot already played
    h.frame("sat", 0, 4, 0x14); // late: behind the stream
    CHECK(h.decoderState->decodes == 1);
    CHECK(h.gateway.playbackFor("spk")->queued.size() == kWindowSamples);
}

TEST_CASE("a drained queue is re-cushioned with silence before the resumed audio",
          "[audio][playout]") {
    // The satellite suppresses digitally silent windows without advancing seq,
    // so a stream goes quiet for seconds and the queue empties. The resumed
    // sound must ride behind a fresh 40 ms cushion of SILENCE — not wait for a
    // second frame that may be another suppression away.
    Harness h;
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk")});
    h.frame("sat", 0, 0, 0x10);
    h.frame("sat", 0, 1, 0x11);
    auto* playback = h.gateway.playbackFor("spk");
    REQUIRE(playback->resumed);

    // The device played everything out during the quiet stretch.
    for (auto& [handle, p] : h.gateway.playbacks) { h.gateway.drain(handle); }
    playback->queued.clear();

    // seq CONTINUES from 2: suppression is not loss, so no gap events fire.
    h.frame("sat", 0, 2, 0x12);
    CHECK(h.decoderState->fecs == 0);
    CHECK(h.decoderState->conceals == 0);
    const std::size_t cushion =
        static_cast<std::size_t>(dish::audio::kPlayoutStartThresholdFrames) * kWindowSamples;
    REQUIRE(playback->queued.size() == cushion + kWindowSamples);
    for (std::size_t i = 0; i < cushion; i++) {
        if (playback->queued[i] != 0) { FAIL("cushion sample " << i << " is not silence"); }
    }
    CHECK(playback->queued[cushion] == 0x12);
}

TEST_CASE("the queue takes no more than its ceiling until the device drains", "[audio][playout]") {
    // Queued audio is latency: a burst after a stall, or a device clock slower
    // than the stream's, would otherwise pile up and never drain back to the
    // cushion.
    Harness h;
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk")});
    auto* playback = h.gateway.playbackFor("spk");
    REQUIRE(playback != nullptr);
    for (std::uint16_t seq = 0; seq < 10; seq++) { h.frame("sat", 0, seq, 0x10); }
    const std::size_t ceiling =
        static_cast<std::size_t>(dish::audio::kPlayoutQueueCeilingFrames) * kWindowSamples;
    CHECK(playback->queued.size() == ceiling);
    CHECK(h.decoderState->decodes == 10); // decoded, so the window's clock still advanced

    for (auto& [handle, p] : h.gateway.playbacks) { h.gateway.drain(handle); }
    h.frame("sat", 0, 10, 0x16);
    // Drained means re-cushioned, then the window.
    const std::size_t cushion =
        static_cast<std::size_t>(dish::audio::kPlayoutStartThresholdFrames) * kWindowSamples;
    CHECK(playback->queued.size() == ceiling + cushion + kWindowSamples);
}

TEST_CASE("a stream that restarted under a living voice primes a fresh window",
          "[audio][playout]") {
    // The satellite restarts a lane's seq when it re-plugs the pad or heals the
    // session; a voice nothing else changed about outlives that, and its window
    // would read every frame of the new stream as late, for up to ten minutes.
    Harness h;
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk")});
    for (std::uint16_t seq = 100; seq < 105; seq++) { h.frame("sat", 0, seq, 0x10); }
    CHECK(h.decoderState->decodes == 5);
    // The stream restarts at 0: nine late frames prove nothing, the tenth is
    // the restart and plays.
    for (std::uint16_t seq = 0; seq < 9; seq++) { h.frame("sat", 0, seq, 0x20); }
    CHECK(h.decoderState->decodes == 5);
    h.frame("sat", 0, 9, 0x29);
    CHECK(h.decoderState->decodes == 6);
    h.frame("sat", 0, 10, 0x2A);
    CHECK(h.decoderState->decodes == 7);
    // Reordering within the window is not a restart: an in-order frame ends
    // the run.
    h.frame("sat", 0, 9, 0x29);
    h.frame("sat", 0, 11, 0x2B);
    CHECK(h.decoderState->decodes == 8);
}

TEST_CASE("a departed device closes its voices and a reconcile reopens them", "[audio][playout]") {
    Harness h;
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk")});
    h.engine.closeOnDevicesAbsent({"other"});
    CHECK_FALSE(h.engine.playingFor("slot"));
    CHECK(h.gateway.openPlaybackCount() == 0);
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk")});
    CHECK(h.engine.playingFor("slot"));
    h.engine.closeOnDevicesAbsent({"spk"});
    CHECK(h.engine.playingFor("slot"));
}

TEST_CASE("the playout thread decodes the frames the receive thread handed it",
          "[audio][playout][thread]") {
    // The production dispatch: deliver() copies and returns; the engine's own
    // thread decodes and queues. Destruction drains what was handed over, then
    // stops the thread and closes the voice, so everything is read after the
    // join.
    FakeAudioGateway gateway;
    auto state = std::make_shared<FakeDecoder::State>();
    {
        SpeakerPlayoutEngine engine{&gateway,
                                    [state] { return std::make_unique<FakeDecoder>(state); }};
        engine.reconcile({Harness::voice("sat", 0, "slot", "spk")});
        const std::uint8_t opus[4] = {0x11, 1, 2, 3};
        engine.deliver("sat", 0, PlayoutLane::Speaker, 0, opus, sizeof(opus));
        engine.deliver("sat", 0, PlayoutLane::Speaker, 1, opus, sizeof(opus));
    }
    REQUIRE(gateway.playbacks.size() == 1U);
    const auto& playback = gateway.playbacks.begin()->second;
    CHECK(playback.queued.size() == 2 * kWindowSamples);
    CHECK(playback.resumed);
    CHECK_FALSE(playback.open);
    CHECK(state->decodes == 2);
}

TEST_CASE("reconciling a voice away closes its device", "[audio][playout]") {
    Harness h;
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk")});
    CHECK(h.gateway.openPlaybackCount() == 1);
    h.engine.reconcile({});
    CHECK(h.gateway.openPlaybackCount() == 0);
    CHECK_FALSE(h.engine.playingFor("slot"));
    // Frames after the plan moved are dropped, not decoded.
    h.frame("sat", 0, 0, 0x11);
    CHECK(h.decoderState->decodes == 0);
}

TEST_CASE("a device change reopens the voice; an unchanged one is kept", "[audio][playout]") {
    Harness h;
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk-a")});
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk-a")});
    CHECK(h.gateway.closes == 0);
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk-b")});
    CHECK(h.gateway.closes == 1);
    CHECK(h.gateway.playbackFor("spk-a") == nullptr);
    CHECK(h.gateway.playbackFor("spk-b") != nullptr);
}

TEST_CASE("a refused playback device is not retried on the same endpoint", "[audio][playout]") {
    // The descriptor's cap follows this refusal, and the host streams on the strength of the cap
    // alone: a voice asked for again on every reconcile would flap under a claim that says it
    // plays. The endpoint is asked once, and again only when it changes or the device comes back.
    Harness h;
    h.gateway.refuse = {"spk"};
    CHECK(h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk")}) == RefusedSlots{"slot"});
    CHECK_FALSE(h.engine.playingFor("slot"));
    CHECK(h.engine.playbackRefused("slot", PlayoutLane::Speaker, "spk", 2));
    h.gateway.refuse = {};
    // The standing refusal is not news twice.
    CHECK(h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk")}).empty());
    CHECK_FALSE(h.engine.playingFor("slot"));
    CHECK(h.gateway.openPlaybackCount() == 0);
}

TEST_CASE("a fresh engine holds no refusals", "[audio][playout]") {
    // The ledger is the engine's own, so it dies with it: a restart is a fresh attempt at every
    // endpoint.
    FakeAudioGateway gateway;
    gateway.refuse = {"spk"};
    {
        SpeakerPlayoutEngine refusedOnce{&gateway, {}, PlayoutDispatch::Inline};
        refusedOnce.reconcile({Harness::voice("sat", 0, "slot", "spk")});
        CHECK(refusedOnce.playbackRefused("slot", PlayoutLane::Speaker, "spk", 2));
    }
    gateway.refuse = {};
    SpeakerPlayoutEngine fresh{&gateway, {}, PlayoutDispatch::Inline};
    CHECK_FALSE(fresh.playbackRefused("slot", PlayoutLane::Speaker, "spk", 2));
    CHECK_FALSE(fresh.playbackRefused("slot", PlayoutLane::Haptic, "spk", 2));
    CHECK(fresh.reconcile({Harness::voice("sat", 0, "slot", "spk")}).empty());
    CHECK(fresh.playingFor("slot"));
}

TEST_CASE("a refused voice reopens once its endpoint name changes", "[audio][playout]") {
    // A route that moved to another device is a new attempt: the refusal was that device's.
    Harness h;
    h.gateway.refuse = {"spk-a"};
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk-a")});
    h.gateway.refuse = {};
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk-a")});
    CHECK_FALSE(h.engine.playingFor("slot"));
    // The open at the new device spends the old refusal, and that lapse is reported too.
    CHECK(h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk-b")}) == RefusedSlots{"slot"});
    CHECK(h.engine.playingFor("slot"));
    CHECK(h.gateway.playbackFor("spk-b") != nullptr);
    CHECK_FALSE(h.engine.playbackRefused("slot", PlayoutLane::Speaker, "spk-a", 2));
}

TEST_CASE("a departed and returned device clears its refusal", "[audio][playout]") {
    // A replugged pad enumerates afresh, so the refusal its old enumeration earned is spent.
    Harness h;
    h.gateway.refuse = {"spk"};
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk")});
    h.gateway.refuse = {};
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk")});
    CHECK_FALSE(h.engine.playingFor("slot"));
    // A device still present keeps its refusal; the departure names the slot that lost one.
    CHECK(h.engine.closeOnDevicesAbsent({"spk"}).empty());
    CHECK(h.engine.playbackRefused("slot", PlayoutLane::Speaker, "spk", 2));
    CHECK(h.engine.closeOnDevicesAbsent({}) == RefusedSlots{"slot"});
    CHECK_FALSE(h.engine.playbackRefused("slot", PlayoutLane::Speaker, "spk", 2));
    CHECK(h.engine.reconcile({Harness::voice("sat", 0, "slot", "spk")}).empty());
    CHECK(h.engine.playingFor("slot"));
}

TEST_CASE("a refusal withdraws only its own slot and lane", "[audio][playout]") {
    // One open refused on a 4-channel pad: the lane it was for stays closed, the other lane on
    // the same endpoint and the other slot's voice play, and the next reconcile asks for none of
    // the refused lane again.
    Harness h;
    h.gateway.refuseNextOpens = 1;
    const std::vector<SpeakerVoiceTarget> targets{
        Harness::voice("sat", 0, "slot-a", "ds5", PlayoutLane::Speaker, 4),
        Harness::voice("sat", 0, "slot-a", "ds5", PlayoutLane::Haptic, 4),
        Harness::voice("sat", 1, "slot-b", "spk-b")};
    CHECK(h.engine.reconcile(targets) == RefusedSlots{"slot-a"});
    CHECK_FALSE(h.engine.playingFor("slot-a", PlayoutLane::Speaker));
    CHECK(h.engine.playingFor("slot-a", PlayoutLane::Haptic));
    CHECK(h.engine.playingFor("slot-b", PlayoutLane::Speaker));
    CHECK(h.engine.playbackRefused("slot-a", PlayoutLane::Speaker, "ds5", 4));
    CHECK_FALSE(h.engine.playbackRefused("slot-a", PlayoutLane::Haptic, "ds5", 4));
    CHECK_FALSE(h.engine.playbackRefused("slot-b", PlayoutLane::Speaker, "spk-b", 2));
    CHECK(h.engine.reconcile(targets).empty());
    CHECK_FALSE(h.engine.playingFor("slot-a", PlayoutLane::Speaker));
    CHECK(h.gateway.openPlaybackCount() == 2);
}

TEST_CASE("two voices on one connection route by controller index", "[audio][playout]") {
    Harness h;
    h.engine.reconcile(
        {Harness::voice("sat", 0, "slot-a", "spk-a"), Harness::voice("sat", 1, "slot-b", "spk-b")});
    h.frame("sat", 1, 0, 0x21);
    CHECK(h.gateway.playbackFor("spk-a")->queued.empty());
    CHECK(h.gateway.playbackFor("spk-b")->queued.size() == kWindowSamples);
}

// ── Protocol 3: the haptic lane on a 4-channel endpoint ───────────────────────

TEST_CASE("on a 4-channel endpoint the speaker lane opens at 4 and leaves the actuators at zero",
          "[audio][playout][haptics]") {
    Harness h;
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "ds5", PlayoutLane::Speaker, 4)});
    auto* playback = h.gateway.playbackFor("ds5");
    REQUIRE(playback != nullptr);
    CHECK(playback->channels == 4);

    h.frame("sat", 0, 0, 0x21);
    REQUIRE(playback->queued.size() == kFrame * 4);
    for (std::size_t f = 0; f < kFrame; f++) {
        if (playback->queued[f * 4] != 0x21 || playback->queued[f * 4 + 1] != 0x21) {
            FAIL("frame " << f << " speaker pair is not the decoded window");
        }
        if (playback->queued[f * 4 + 2] != 0 || playback->queued[f * 4 + 3] != 0) {
            FAIL("frame " << f << " leaked speaker audio onto the actuator lanes");
        }
    }
    // The cushion counts device-width windows, not wire-width ones.
    CHECK_FALSE(playback->resumed);
    h.frame("sat", 0, 1, 0x22);
    CHECK(playback->resumed);
}

TEST_CASE("the haptic lane is its own stream on the same endpoint, written to the actuator pair",
          "[audio][playout][haptics]") {
    Harness h;
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "ds5", PlayoutLane::Speaker, 4),
                        Harness::voice("sat", 0, "slot", "ds5", PlayoutLane::Haptic, 4)});
    CHECK(h.gateway.openPlaybackCount() == 2);
    CHECK(h.engine.playingFor("slot", PlayoutLane::Speaker));
    CHECK(h.engine.playingFor("slot", PlayoutLane::Haptic));
    auto* speaker = h.gateway.playbackFor("ds5", 0);
    auto* haptic = h.gateway.playbackFor("ds5", 1);
    REQUIRE(speaker != nullptr);
    REQUIRE(haptic != nullptr);

    h.frame("sat", 0, 0, 0x31, PlayoutLane::Haptic);
    // The haptic frame reached only the haptic stream, on channels 3/4.
    CHECK(speaker->queued.empty());
    REQUIRE(haptic->queued.size() == kFrame * 4);
    for (std::size_t f = 0; f < kFrame; f++) {
        if (haptic->queued[f * 4] != 0 || haptic->queued[f * 4 + 1] != 0) {
            FAIL("frame " << f << " haptics leaked onto the speaker pair");
        }
        if (haptic->queued[f * 4 + 2] != 0x31 || haptic->queued[f * 4 + 3] != 0x31) {
            FAIL("frame " << f << " actuator pair is not the decoded window");
        }
    }
    // Each lane keeps its own seq timeline: a speaker frame numbered 0 after a
    // haptic frame numbered 0 is not a duplicate.
    h.frame("sat", 0, 0, 0x32, PlayoutLane::Speaker);
    CHECK(h.decoderState->decodes == 2);
    CHECK(speaker->queued.size() == kFrame * 4);
}

TEST_CASE("a haptic voice needs a 4-channel endpoint; a stereo one refuses it",
          "[audio][playout][haptics]") {
    Harness h;
    const RefusedSlots moved =
        h.engine.reconcile({Harness::voice("sat", 0, "slot", "ds4", PlayoutLane::Speaker, 2),
                            Harness::voice("sat", 0, "slot", "ds4", PlayoutLane::Haptic, 2)});
    CHECK(h.gateway.openPlaybackCount() == 1);
    CHECK(h.engine.playingFor("slot", PlayoutLane::Speaker));
    CHECK_FALSE(h.engine.playingFor("slot", PlayoutLane::Haptic));
    // Too narrow is not a refusal: the matcher already withdrew the haptic route from a stereo
    // endpoint, so there is no cap left to take off and nothing to re-fold.
    CHECK(moved.empty());
    CHECK_FALSE(h.engine.playbackRefused("slot", PlayoutLane::Haptic, "ds4", 2));
    // A haptic frame for the missing voice is dropped, never decoded onto the
    // speaker stream.
    h.frame("sat", 0, 0, 0x41, PlayoutLane::Haptic);
    CHECK(h.decoderState->decodes == 0);
}

TEST_CASE("a changed endpoint width reopens the voice", "[audio][playout][haptics]") {
    Harness h;
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "ds5", PlayoutLane::Speaker, 2)});
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "ds5", PlayoutLane::Speaker, 4)});
    CHECK(h.gateway.closes == 1);
    auto* playback = h.gateway.playbackFor("ds5");
    REQUIRE(playback != nullptr);
    CHECK(playback->channels == 4);
}

TEST_CASE("a refused voice reopens once its endpoint width changes", "[audio][playout][haptics]") {
    // The same device at another width is a re-enumerated endpoint, so the refusal at the old
    // width is spent.
    Harness h;
    h.gateway.refuse = {"ds5"};
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "ds5", PlayoutLane::Speaker, 2)});
    h.gateway.refuse = {};
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "ds5", PlayoutLane::Speaker, 2)});
    CHECK_FALSE(h.engine.playingFor("slot"));
    CHECK(h.engine.playbackRefused("slot", PlayoutLane::Speaker, "ds5", 2));
    CHECK_FALSE(h.engine.playbackRefused("slot", PlayoutLane::Speaker, "ds5", 4));
    h.engine.reconcile({Harness::voice("sat", 0, "slot", "ds5", PlayoutLane::Speaker, 4)});
    CHECK(h.engine.playingFor("slot"));
    auto* playback = h.gateway.playbackFor("ds5");
    REQUIRE(playback != nullptr);
    CHECK(playback->channels == 4);
}

TEST_CASE("Worker dispatch: concurrent reconcile add/remove cycles and frame delivery stay UAF- "
          "and deadlock-free",
          "[audio][playout][worker][stress]") {
    class ConcurrentGateway final : public AudioDeviceGateway {
      public:
        std::vector<std::string> captureDeviceNames() override { return {}; }
        std::vector<std::string> playbackDeviceNames() override { return {"ds5"}; }
        int playbackDeviceChannels(const std::string&) override { return 4; }
        int openCapture(const std::string&,
                        std::function<void(const std::int16_t*, std::size_t)>) override {
            return kNoAudioDevice;
        }
        void closeCapture(int) override {}
        int openPlayback(const std::string&, int) override {
            return nextHandle_.fetch_add(1, std::memory_order_relaxed);
        }
        void closePlayback(int) override { closes_.fetch_add(1U, std::memory_order_relaxed); }
        bool queuePlayback(int, const std::int16_t*, std::size_t) override {
            queued_.fetch_add(1U, std::memory_order_relaxed);
            return true;
        }
        std::size_t queuedPlaybackBytes(int) override { return 3840U; }
        void resumePlayback(int) override {}

        std::uint64_t queued() const noexcept { return queued_.load(std::memory_order_relaxed); }
        std::uint64_t closes() const noexcept { return closes_.load(std::memory_order_relaxed); }

      private:
        std::atomic<int> nextHandle_{1};
        std::atomic<std::uint64_t> queued_{0U};
        std::atomic<std::uint64_t> closes_{0U};
    };

    class FastDecoder final : public dish::audio::IAudioDecoder {
      public:
        std::size_t decode(const std::uint8_t*, std::size_t, std::int16_t* pcmOut,
                           std::size_t maxFrames) override {
            const auto target = static_cast<std::size_t>(dish::proto::kAudioFrameSamples);
            const std::size_t frames = maxFrames < target ? maxFrames : target;
            std::memset(pcmOut, 0, frames * 2U * sizeof(std::int16_t));
            return frames;
        }
        std::size_t conceal(std::int16_t* pcmOut, std::size_t maxFrames) override {
            return decode(nullptr, 0U, pcmOut, maxFrames);
        }
        std::size_t decodeFec(const std::uint8_t* opus, std::size_t opusLen, std::int16_t* pcmOut,
                              std::size_t maxFrames) override {
            return decode(opus, opusLen, pcmOut, maxFrames);
        }
    };

    ConcurrentGateway gw;
    SpeakerPlayoutEngine engine(
        &gw,
        []() -> std::unique_ptr<dish::audio::IAudioDecoder> {
            return std::make_unique<FastDecoder>();
        },
        PlayoutDispatch::Worker);

    const SpeakerVoiceTarget speaker =
        Harness::voice("sat", 0, "slot", "ds5", PlayoutLane::Speaker, 4);
    const SpeakerVoiceTarget haptic =
        Harness::voice("sat", 0, "slot", "ds5", PlayoutLane::Haptic, 4);

    std::atomic<bool> stopProducers{false};
    const std::array<std::uint8_t, 24> opus{0xF8U, 0x01U, 0x02U};
    auto producerFn = [&](PlayoutLane lane) {
        std::uint16_t seq = 1U;
        while (!stopProducers.load(std::memory_order_acquire)) {
            engine.deliver("sat", 0, lane, seq++, opus.data(), opus.size());
            std::this_thread::yield();
        }
    };
    std::thread speakerRx(producerFn, PlayoutLane::Speaker);
    std::thread hapticRx(producerFn, PlayoutLane::Haptic);

    // Rapid add/remove ControlOp handoffs across the stack-allocated ControlOp
    // + MpscQueue + WorkerWake path under concurrent frame delivery.
    for (int i = 0; i < 150; ++i) {
        engine.reconcile({speaker, haptic});
        engine.reconcile({speaker});
        engine.reconcile({});
    }
    engine.reconcile({speaker, haptic});

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (gw.queued() < 10U && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    stopProducers.store(true, std::memory_order_release);
    speakerRx.join();
    hapticRx.join();
    engine.reconcile({});

    CHECK(gw.closes() >= 300U);
    CHECK(gw.queued() >= 10U);
}
