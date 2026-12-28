// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.
//
// The controller-audio playout pipeline: one open playback stream per eligible
// slot and lane (the pad's OWN speaker/headset endpoint; on a DualSense a
// second stream on the same endpoint for the haptic lanes). The receive thread
// hands each frame to the engine's own playout thread and returns at once —
// reorder window (core/audio/AudioJitter.h) in, Opus decode with FEC/PLC on
// its gap events, whole 20 ms windows queued to the device, the queue capped
// so it never grows into latency (core/audio/AudioEnginePolicy.h).
//
// The two lanes are two voices, not one: they arrive as independent streams
// (own seq, own silence suppression), so pairing their windows would need a
// clock this push model has not got. Each voice instead opens the endpoint at
// its own channel count and writes only its lane pair, the other pair at zero,
// and the platform mixes the streams. That is also what keeps stereo speaker
// audio off a 4-channel pad's actuator lanes.
//
// Playback starts only once the start cushion is queued (two frames, the same
// 40 ms the reorder window already costs), and a queue that drains mid-stream
// — the satellite suppresses digitally silent windows WITHOUT advancing seq,
// so multi-second holes are normal — is re-cushioned with silence rather than
// re-primed, so a short sound after a quiet stretch is delayed 40 ms instead
// of stranded (core/audio/AudioEnginePolicy.h owns both rules).
//
// A voice is addressed the way the frames arrive: (connectionId, controller
// index), resolved to a slot once per reconcile rather than once per frame —
// 50 frames a second per stream land on the receive thread, and that thread
// must not spend them walking binding tables.

#pragma once

#include "core/audio/AudioCodec.h"
#include "core/audio/AudioEnginePolicy.h"
#include "core/audio/AudioJitter.h"
#include "core/audio/AudioRefusal.h"
#include "core/model/Protocol.h"
#include "core/thread/MpscQueue.h"
#include "core/thread/WorkerWake.h"
#include "source/audio/AudioDeviceGateway.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <semaphore>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace dish::source {
class PriorityRequester;
}

namespace dish::source::audio {

// Which lane pair of the endpoint a voice writes.
enum class PlayoutLane : std::uint8_t { Speaker, Haptic };

// Where a delivered frame is decoded: on the engine's own thread, or before
// deliver() returns (the tests' choice, so a queue is inspectable the moment a
// frame lands).
enum class PlayoutDispatch : std::uint8_t { Inline, Worker };

// One eligible slot's voice: where its frames come from and where they play.
struct SpeakerVoiceTarget {
    std::string connectionId;
    int controllerIndex = 0;
    std::string slotId;
    std::string playbackDeviceName;
    PlayoutLane lane = PlayoutLane::Speaker;
    // The endpoint's channel count to open at: the wire's stereo, or the
    // pad's own 4 (the haptic lane needs 4; the speaker lane opens at 4 on the
    // same pad so its stereo never lands on the actuators).
    int deviceChannels = 2;
};

class SpeakerPlayoutEngine {
  public:
    using DecoderFactory = std::function<std::unique_ptr<dish::audio::IAudioDecoder>()>;

    // The default factory builds the wire's speaker decoder (Opus stereo);
    // tests inject a fake to observe the FEC/PLC dispatch and the queue math.
    explicit SpeakerPlayoutEngine(AudioDeviceGateway* gateway, DecoderFactory decoderFactory = {},
                                  PlayoutDispatch dispatch = PlayoutDispatch::Worker,
                                  const PriorityRequester* priority = nullptr);
    // Drains what the receive thread already handed over, stops the playout
    // thread, then closes every voice.
    ~SpeakerPlayoutEngine();

    SpeakerPlayoutEngine(const SpeakerPlayoutEngine&) = delete;
    SpeakerPlayoutEngine& operator=(const SpeakerPlayoutEngine&) = delete;
    SpeakerPlayoutEngine(SpeakerPlayoutEngine&&) = delete;
    SpeakerPlayoutEngine& operator=(SpeakerPlayoutEngine&&) = delete;

    // Converge on exactly `targets` (main thread). An open the device refuses
    // is recorded (core/audio/AudioRefusal.h) and not asked for again at that
    // endpoint: the descriptor's cap follows the refusal, and a voice asked
    // for on every reconcile would flap under a claim that says it plays. The
    // slots whose refusal appeared or lapsed in this pass come back, so the
    // caller can re-fold their descriptors.
    dish::audio::RefusedSlots reconcile(const std::vector<SpeakerVoiceTarget>& targets);

    // One MSG_SPEAKER_AUDIO or MSG_HAPTIC_AUDIO frame, on the connection's
    // receive thread. The opus bytes are borrowed (the SatelliteClient message
    // contract); they are copied before returning into a cell of the playout
    // thread's queue, kPlayoutPendingFrames deep, with no lock and no
    // allocation. A full queue drops the new frame, as the network would. A
    // frame for a voice that is not held — the caps said so, or the plan moved
    // — is dropped on the playout thread, which is also what a host that
    // ignored the caps deserves.
    void deliver(const std::string& connectionId, int controllerIndex, PlayoutLane lane,
                 std::uint16_t seq, const std::uint8_t* opus, std::size_t opusLen);

    // The platform dropped a device: its voices close now, so a replug that
    // lands between two route resolves reopens on the fresh handle instead of
    // writing to a dead one, and its refusals leave with it, since the device
    // enumerates afresh when it returns. The slots that lost a refusal come
    // back. Main thread.
    dish::audio::RefusedSlots closeOnDevicesAbsent(const std::vector<std::string>& presentDevices);

    // Whether a playback stream is open for the slot's lane right now
    // (UI/tests).
    bool playingFor(const std::string& slotId, PlayoutLane lane = PlayoutLane::Speaker) const;

    // Whether the lane's open at this endpoint was refused and the refusal
    // still stands, which is what takes the lane's cap off the descriptor.
    // Main thread.
    bool playbackRefused(const std::string& slotId, PlayoutLane lane, const std::string& deviceName,
                         int channels) const;

  private:
    // Every voice, at teardown (after worker_ has joined).
    void closeEverything();

    struct Voice {
        std::string connectionId;
        int controllerIndex = 0;
        int handle = kNoAudioDevice;
        std::string slotId;
        std::string deviceName;
        PlayoutLane lane = PlayoutLane::Speaker;
        int channels = 2;
        dish::audio::AudioJitterWindow window;
        std::unique_ptr<dish::audio::IAudioDecoder> decoder;
        bool started = false;
        // Late frames in a row: a restarted stream under a living voice.
        int lateRun = 0;
        // Pre-allocated silence window and channel-spread buffer so hot playout
        // allocates nothing on the Playout thread.
        std::vector<std::int16_t> silence;
        std::vector<std::int16_t> spread;
    };

    // Main-thread shadow of open voices so reconcile / closeOnDevicesAbsent /
    // playingFor never touch worker_-owned voices_ or take a mutex.
    struct ActiveRecord {
        std::string connectionId;
        int controllerIndex = 0;
        PlayoutLane lane = PlayoutLane::Speaker;
        int handle = kNoAudioDevice;
        std::string slotId;
        std::string deviceName;
        int channels = 2;
    };

    // Synchronous control handoff from main thread to worker_ over lock-free
    // MPSC queue: worker_ exclusively owns voices_, taking zero locks on Playout.
    enum class ControlKind : std::uint8_t { AddVoice, RemoveVoice };
    struct ControlOp {
        ControlKind kind = ControlKind::AddVoice;
        Voice* addVoice = nullptr;
        int removeHandle = kNoAudioDevice;
        std::unique_ptr<Voice> removedVoice;
        std::binary_semaphore ack{0};
    };

    void dispatchControl(ControlOp& op);
    void applyControl(ControlOp& op);
    void drainControlOnWorker();
    void detachAndCloseHandles(const std::vector<int>& handles);

    // The whole per-frame pipeline, on the playout thread (or inline).
    void decodeAndQueue(std::string_view connectionId, int controllerIndex, PlayoutLane lane,
                        std::uint16_t seq, const std::uint8_t* opus, std::size_t opusLen);
    void workerLoop();

    // One frame as the receive thread handed it over, in a fixed cell. A connection id longer than
    // the cell is dropped with its frame.
    static constexpr std::size_t kMaxConnectionIdBytes = 96;
    static constexpr std::size_t kControlQueueCapacity = 32;
    static constexpr std::size_t kMaxVoices = 32;
    // Maximum Opus frame duration is 120 ms at 48 kHz = 5760 samples/channel.
    static constexpr std::size_t kMaxOpusFrameSamples = 5760;
    static constexpr std::size_t kMaxVoiceChannels = 8;
    struct PendingFrame {
        std::array<char, kMaxConnectionIdBytes> connectionId{};
        std::size_t connectionIdLength = 0;
        int controllerIndex = 0;
        PlayoutLane lane = PlayoutLane::Speaker;
        std::uint16_t seq = 0;
        std::size_t opusLength = 0;
        std::array<std::uint8_t, dish::proto::kAudioWireMaxOpusBytes> opus{};
    };

    AudioDeviceGateway* gateway_;
    DecoderFactory decoderFactory_;
    PlayoutDispatch dispatch_;
    const PriorityRequester* const priority_;
    // The hand-off: the receive threads push, the playout thread pops and sleeps on wake_ when
    // there is nothing to pop.
    thread::MpscQueue<PendingFrame, static_cast<std::size_t>(dish::audio::kPlayoutPendingFrames)>
        pending_;
    thread::MpscQueue<ControlOp*, kControlQueueCapacity> controlQueue_;
    thread::WorkerWake wake_;
    std::atomic<bool> stopping_{false};
    std::thread worker_;
    // Owned exclusively by worker_ while running (or main thread when Inline / joined):
    // fixed array guarantees zero heap allocations on Playout even with 20+ voices.
    std::array<std::unique_ptr<Voice>, kMaxVoices> voices_{};
    // Main thread only: tracks live voices and refusals for reconcile / caps fold.
    std::vector<ActiveRecord> activeRecords_;
    dish::audio::AudioRefusalLedger refusals_;
};

} // namespace dish::source::audio
