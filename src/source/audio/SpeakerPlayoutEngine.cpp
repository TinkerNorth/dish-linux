// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/audio/SpeakerPlayoutEngine.h"

#include "core/audio/AudioEnginePolicy.h"
#include "core/model/Protocol.h"
#include "architecture/TrackedMutex.h"
#include "source/audio/OpusAudioCodec.h"
#include "source/system/ThreadPriority.h"

#include <QLoggingCategory>

#include <algorithm>
#include <array>
#include <exception>
#include <utility>

namespace dish::source::audio {

namespace {

Q_LOGGING_CATEGORY(lcDishAudio, "dish.audio")

// One decoded 20 ms stereo window, interleaved. Both lanes are stereo on the
// wire.
static_assert(proto::kAudioHapticChannels == proto::kAudioSpeakerChannels,
              "both lanes decode to one window shape");
constexpr std::size_t kWindowSamples = static_cast<std::size_t>(proto::kAudioFrameSamples) *
                                       static_cast<std::size_t>(proto::kAudioSpeakerChannels);

// Where a lane's stereo pair sits in the endpoint's channel order: speaker
// first, then haptics, which is the DualSense's own layout.
constexpr int laneOffset(PlayoutLane lane) {
    return lane == PlayoutLane::Speaker ? 0 : proto::kAudioSpeakerChannels;
}

// One window's byte size at the device's channel count, for the cushion math.
constexpr std::size_t frameBytesFor(int channels) {
    return static_cast<std::size_t>(proto::kAudioFrameSamples) *
           static_cast<std::size_t>(channels) * sizeof(std::int16_t);
}

// The ledger's lane for a voice's: the microphone is never a voice.
constexpr dish::audio::AudioLane ledgerLaneOf(PlayoutLane lane) {
    switch (lane) {
    case PlayoutLane::Speaker:
        return dish::audio::AudioLane::Speaker;
    case PlayoutLane::Haptic:
        return dish::audio::AudioLane::Haptic;
    }
    return dish::audio::AudioLane::Speaker;
}

} // namespace

SpeakerPlayoutEngine::SpeakerPlayoutEngine(AudioDeviceGateway* gateway,
                                           DecoderFactory decoderFactory, PlayoutDispatch dispatch,
                                           const PriorityRequester* priority)
    : gateway_(gateway), decoderFactory_(std::move(decoderFactory)), dispatch_(dispatch),
      priority_(priority) {
    if (!decoderFactory_) {
        // One decoder shape serves both lanes: the haptic stream is the
        // speaker's format on the wire.
        decoderFactory_ = [] {
            return std::unique_ptr<dish::audio::IAudioDecoder>(
                dish::audio::OpusStreamDecoder::create(dish::audio::Stream::Speaker));
        };
    }
    if (dispatch_ == PlayoutDispatch::Worker) {
        worker_ = std::thread([this] { workerLoop(); });
    }
}

SpeakerPlayoutEngine::~SpeakerPlayoutEngine() {
    stopping_.store(true, std::memory_order_seq_cst);
    wake_.notify();
    if (worker_.joinable()) { worker_.join(); }
    try {
        closeEverything();
    } catch (const std::exception& e) {
        // Same rule as the capture engine: nowhere to report a teardown
        // failure, and the handles die with the process anyway; logged so a
        // repeating one is visible.
        qCWarning(lcDishAudio) << "speaker playout teardown failed:" << e.what();
    } catch (...) { qCWarning(lcDishAudio) << "speaker playout teardown failed"; }
}

void SpeakerPlayoutEngine::dispatchControl(ControlOp& op) {
    if (dispatch_ == PlayoutDispatch::Inline) {
        applyControl(op);
        op.ack.acquire();
        return;
    }
    while (!controlQueue_.push([&](ControlOp*& slot) { slot = &op; })) {
        wake_.notify();
        std::this_thread::yield();
    }
    wake_.notify();
    op.ack.acquire();
}

void SpeakerPlayoutEngine::applyControl(ControlOp& op) {
    if (op.kind == ControlKind::AddVoice) {
        if (op.addVoice != nullptr) {
            bool placed = false;
            for (auto& slot : voices_) {
                if (slot == nullptr) {
                    slot.reset(op.addVoice);
                    op.addVoice = nullptr;
                    placed = true;
                    break;
                }
            }
            if (!placed) {
                // Return unplaced voice to caller so deallocation happens off Playout.
                op.removedVoice.reset(op.addVoice);
                op.addVoice = nullptr;
            }
        }
    } else if (op.kind == ControlKind::RemoveVoice) {
        for (auto& slot : voices_) {
            if (slot != nullptr && slot->handle == op.removeHandle) {
                op.removedVoice = std::move(slot);
                break;
            }
        }
    }
    // Must be the worker's final access to `op`: caller may immediately return
    // and pop `op` from its stack once ack.acquire() unblocks.
    op.ack.release();
}

void SpeakerPlayoutEngine::drainControlOnWorker() {
    ControlOp* op = nullptr;
    while (controlQueue_.pop(op)) {
        if (op != nullptr) { applyControl(*op); }
    }
}

void SpeakerPlayoutEngine::detachAndCloseHandles(const std::vector<int>& handles) {
    for (const int handle : handles) {
        ControlOp op;
        op.kind = ControlKind::RemoveVoice;
        op.removeHandle = handle;
        dispatchControl(op);
        if (handle != kNoAudioDevice) { gateway_->closePlayback(handle); }
    }
}

dish::audio::RefusedSlots
SpeakerPlayoutEngine::reconcile(const std::vector<SpeakerVoiceTarget>& targets) {
    dish::audio::RefusedSlots moved;
    if (gateway_ == nullptr) { return moved; }

    // Narrowing before widening, the same order the capture engine uses, so a
    // voice that moved endpoints is never open on two devices at once.
    std::vector<int> handlesToClose;
    for (auto it = activeRecords_.begin(); it != activeRecords_.end();) {
        const SpeakerVoiceTarget* wanted = nullptr;
        for (const auto& t : targets) {
            if (t.connectionId == it->connectionId && t.controllerIndex == it->controllerIndex &&
                t.lane == it->lane) {
                wanted = &t;
                break;
            }
        }
        if (wanted == nullptr || wanted->playbackDeviceName != it->deviceName ||
            wanted->slotId != it->slotId || wanted->deviceChannels != it->channels) {
            handlesToClose.push_back(it->handle);
            it = activeRecords_.erase(it);
        } else {
            ++it;
        }
    }
    detachAndCloseHandles(handlesToClose);

    for (const auto& t : targets) {
        if (t.connectionId.empty() || t.playbackDeviceName.empty()) { continue; }
        // A lane needs at least its own pair to exist at the offset it writes.
        if (t.deviceChannels < laneOffset(t.lane) + proto::kAudioSpeakerChannels) { continue; }
        const bool exists =
            std::any_of(activeRecords_.begin(), activeRecords_.end(), [&](const ActiveRecord& rec) {
                return rec.connectionId == t.connectionId &&
                       rec.controllerIndex == t.controllerIndex && rec.lane == t.lane;
            });
        if (exists) { continue; }
        const dish::audio::AudioLane lane = ledgerLaneOf(t.lane);
        const dish::audio::AudioEndpoint endpoint{t.playbackDeviceName, t.deviceChannels};
        if (refusals_.stands(t.slotId, lane, endpoint)) { continue; }

        auto voice = std::make_unique<Voice>();
        voice->connectionId = t.connectionId;
        voice->controllerIndex = t.controllerIndex;
        voice->slotId = t.slotId;
        voice->deviceName = t.playbackDeviceName;
        voice->lane = t.lane;
        voice->channels = t.deviceChannels;
        const std::size_t deviceWindow = static_cast<std::size_t>(proto::kAudioFrameSamples) *
                                         static_cast<std::size_t>(t.deviceChannels);
        voice->silence.assign(deviceWindow, 0);
        if (t.deviceChannels != proto::kAudioSpeakerChannels) {
            const std::size_t spreadCapacity =
                std::max(deviceWindow,
                         kMaxOpusFrameSamples * std::min(static_cast<std::size_t>(t.deviceChannels),
                                                         kMaxVoiceChannels));
            voice->spread.assign(spreadCapacity, 0);
        }
        voice->decoder = decoderFactory_();
        if (voice->decoder == nullptr) { continue; }
        voice->handle = gateway_->openPlayback(t.playbackDeviceName, t.deviceChannels);
        if (voice->handle == kNoAudioDevice) {
            if (refusals_.record(t.slotId, lane, endpoint)) { moved.insert(t.slotId); }
            continue;
        }
        if (refusals_.lift(t.slotId, lane)) { moved.insert(t.slotId); }

        ActiveRecord rec;
        rec.connectionId = t.connectionId;
        rec.controllerIndex = t.controllerIndex;
        rec.lane = t.lane;
        rec.handle = voice->handle;
        rec.slotId = t.slotId;
        rec.deviceName = t.playbackDeviceName;
        rec.channels = t.deviceChannels;

        ControlOp op;
        op.kind = ControlKind::AddVoice;
        op.addVoice = voice.release();
        dispatchControl(op);
        if (op.removedVoice != nullptr) {
            // Fixed voice table full: close handle cleanly on main thread.
            gateway_->closePlayback(rec.handle);
            continue;
        }
        activeRecords_.push_back(std::move(rec));
    }
    return moved;
}

// The platform dropped a device: every voice on it closes, so the next reconcile reopens on the
// fresh handle rather than keeping the dead one a same-named replug would hide.
dish::audio::RefusedSlots
SpeakerPlayoutEngine::closeOnDevicesAbsent(const std::vector<std::string>& presentDevices) {
    std::vector<int> handlesToClose;
    for (auto it = activeRecords_.begin(); it != activeRecords_.end();) {
        const bool present = std::find(presentDevices.begin(), presentDevices.end(),
                                       it->deviceName) != presentDevices.end();
        if (present) {
            ++it;
            continue;
        }
        handlesToClose.push_back(it->handle);
        it = activeRecords_.erase(it);
    }
    detachAndCloseHandles(handlesToClose);
    return refusals_.pruneAbsent(presentDevices);
}

void SpeakerPlayoutEngine::closeEverything() {
    for (auto& voice : voices_) {
        if (voice != nullptr && voice->handle != kNoAudioDevice) {
            gateway_->closePlayback(voice->handle);
        }
        voice.reset();
    }
    activeRecords_.clear();
}

// The receive thread's half: copy the frame onto the playout thread and return. The queue is
// bounded and the oldest frame goes first, so a stalled decode costs the freshest audio its
// oldest frames, never the receive thread its time.
void SpeakerPlayoutEngine::deliver(const std::string& connectionId, int controllerIndex,
                                   PlayoutLane lane, std::uint16_t seq, const std::uint8_t* opus,
                                   std::size_t opusLen) {
    if (opus == nullptr || opusLen == 0) { return; }
    if (dispatch_ == PlayoutDispatch::Inline) {
        decodeAndQueue(connectionId, controllerIndex, lane, seq, opus, opusLen);
        return;
    }
    if (connectionId.size() > kMaxConnectionIdBytes ||
        opusLen > dish::proto::kAudioWireMaxOpusBytes) {
        return;
    }
    const bool queued = pending_.push([&](PendingFrame& frame) {
        std::copy_n(connectionId.data(), connectionId.size(), frame.connectionId.data());
        frame.connectionIdLength = connectionId.size();
        frame.controllerIndex = controllerIndex;
        frame.lane = lane;
        frame.seq = seq;
        std::copy_n(opus, opusLen, frame.opus.data());
        frame.opusLength = opusLen;
    });
    if (queued) { wake_.notify(); }
}

// The playout thread: one frame at a time, in the order the wire delivered them; it finishes
// what it was handed before it stops, so a frame delivered is a frame played or dropped on its
// merits, never lost to a teardown.
void SpeakerPlayoutEngine::workerLoop() {
    const thread::ScopedThreadRole role(thread::ThreadRole::Playout);
    if (priority_ != nullptr) { priority_->request(thread::ThreadRole::Playout); }
    for (;;) {
        wake_.sleepUnless([this] {
            return stopping_.load(std::memory_order_seq_cst) || !pending_.empty() ||
                   !controlQueue_.empty();
        });
        drainControlOnWorker();
        PendingFrame frame;
        while (pending_.pop(frame)) {
            drainControlOnWorker();
            decodeAndQueue(std::string_view(frame.connectionId.data(), frame.connectionIdLength),
                           frame.controllerIndex, frame.lane, frame.seq, frame.opus.data(),
                           frame.opusLength);
        }
        drainControlOnWorker();
        if (stopping_.load(std::memory_order_seq_cst) && pending_.empty() &&
            controlQueue_.empty()) {
            return;
        }
    }
}

// A late frame is ordinarily reordering, dropped; a run of them is a stream that restarted under
// this voice, and the frame that proves it primes a fresh window.
void SpeakerPlayoutEngine::decodeAndQueue(std::string_view connectionId, int controllerIndex,
                                          PlayoutLane lane, std::uint16_t seq,
                                          const std::uint8_t* opus, std::size_t opusLen) {
    using Accept = dish::audio::AudioJitterWindow::Accept;
    Voice* matched = nullptr;
    for (const auto& candidate : voices_) {
        if (candidate != nullptr && candidate->controllerIndex == controllerIndex &&
            candidate->lane == lane && candidate->connectionId == connectionId) {
            matched = candidate.get();
            break;
        }
    }
    if (matched == nullptr || matched->handle == kNoAudioDevice) { return; }
    Voice& voice = *matched;
    const std::size_t frameBytes = frameBytesFor(voice.channels);

    auto result = voice.window.push(seq, opus, opusLen);
    switch (result.accept) {
    case Accept::Ok:
        voice.lateRun = 0;
        break;
    case Accept::Late:
        voice.lateRun++;
        if (!dish::audio::playoutRestartNeeded(voice.lateRun)) { return; }
        voice.window.reset();
        voice.lateRun = 0;
        result = voice.window.push(seq, opus, opusLen);
        break;
    case Accept::Duplicate:
    case Accept::Rejected:
        break;
    }
    std::array<std::int16_t, kWindowSamples> pcm{};
    for (int i = 0; i < result.count; i++) {
        const auto& event = result.events[i];
        std::size_t frames = 0;
        if (event.kind == dish::audio::AudioJitterWindow::Event::Kind::Packet) {
            frames = voice.decoder->decode(event.data, event.len, pcm.data(),
                                           static_cast<std::size_t>(proto::kAudioFrameSamples));
        } else {
            // The gap path takes FEC unconditionally: whether the carrier
            // packet really holds a redundant copy is an encoder decision this
            // end cannot see, and the decoder degrades to plain concealment on
            // its own — a null carrier included.
            frames = voice.decoder->decodeFec(event.fecCarrier, event.fecCarrierLen, pcm.data(),
                                              static_cast<std::size_t>(proto::kAudioFrameSamples));
        }
        if (frames == 0) { continue; }

        // Queued audio is latency: a window the device has no room for is
        // dropped, decoded (the window's clock moved) but not queued.
        if (dish::audio::playoutQueueFull(gateway_->queuedPlaybackBytes(voice.handle),
                                          frameBytes)) {
            continue;
        }

        // A queue that drained mid-stream (a suppressed-silence stretch) gets
        // its cushion back as silence ahead of the resumed audio.
        const int refill = dish::audio::playoutRefillFrames(
            voice.started, gateway_->queuedPlaybackBytes(voice.handle));
        if (refill > 0) {
            for (int f = 0; f < refill; f++) {
                gateway_->queuePlayback(voice.handle, voice.silence.data(), voice.silence.size());
            }
        }

        // The wire's stereo into the lane's pair of the device's channels;
        // a stereo device takes the window as it is.
        const std::int16_t* out = pcm.data();
        std::size_t outCount = frames * static_cast<std::size_t>(proto::kAudioSpeakerChannels);
        if (voice.channels != proto::kAudioSpeakerChannels) {
            const auto stride = static_cast<std::size_t>(voice.channels);
            const auto off = static_cast<std::size_t>(laneOffset(voice.lane));
            const std::size_t maxFrames = stride > 0U ? (voice.spread.size() / stride) : 0U;
            const std::size_t safeFrames = std::min(frames, maxFrames);
            const std::size_t needed = safeFrames * stride;
            if (needed == 0U) { continue; }
            std::fill_n(voice.spread.data(), needed, std::int16_t{0});
            for (std::size_t f = 0; f < safeFrames; f++) {
                voice.spread[f * stride + off] = pcm[f * 2];
                voice.spread[f * stride + off + 1] = pcm[f * 2 + 1];
            }
            out = voice.spread.data();
            outCount = needed;
        }
        gateway_->queuePlayback(voice.handle, out, outCount);
        if (!voice.started &&
            gateway_->queuedPlaybackBytes(voice.handle) >=
                static_cast<std::size_t>(dish::audio::kPlayoutStartThresholdFrames) * frameBytes) {
            gateway_->resumePlayback(voice.handle);
            voice.started = true;
        }
    }
}

bool SpeakerPlayoutEngine::playingFor(const std::string& slotId, PlayoutLane lane) const {
    for (const auto& rec : activeRecords_) {
        if (rec.slotId == slotId && rec.lane == lane) { return true; }
    }
    return false;
}

bool SpeakerPlayoutEngine::playbackRefused(const std::string& slotId, PlayoutLane lane,
                                           const std::string& deviceName, int channels) const {
    const dish::audio::AudioEndpoint endpoint{deviceName, channels};
    return refusals_.stands(slotId, ledgerLaneOf(lane), endpoint);
}

} // namespace dish::source::audio
