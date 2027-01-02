// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/moonlight/MoonlightSession.h"

#include "core/Bits.h"
#include "core/moonlight/MoonlightHostIdentity.h"

#include "core/util/Hex.h"
#include "core/moonlight/MoonlightButtonMap.h"
#include "core/moonlight/MoonlightPairingCrypto.h"
#include "core/moonlight/MoonlightProtocol.h"
#include "source/moonlight/MoonlightXmlParser.h"
#include "source/moonlight/MoonlightLog.h"
#include "source/screen/ScreenMediaSocket.h"

#include <QMetaType>
#include <QPointer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>

#include <sodium.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <optional>

namespace dish::source::moon {
namespace {

QString stepStreamId(moonlight::RtspStep step) {
    switch (step) {
    case moonlight::RtspStep::SetupAudio:
        return QStringLiteral("audio");
    case moonlight::RtspStep::SetupVideo:
        return QStringLiteral("video");
    case moonlight::RtspStep::SetupControl:
        return QStringLiteral("control");
    default:
        return {};
    }
}

// Cadence of the RTP hole-punch pings, matching what real clients send. One
// datagram per port would be fragile: lose it and the host never learns our
// media address.
constexpr int kRtpPingIntervalMs = 500;

constexpr std::uint32_t kSpeakerFrontLeft = 0x1;
constexpr std::uint32_t kSpeakerFrontRight = 0x2;
constexpr std::uint32_t kStereoChannelCount = 2;

constexpr std::uint32_t surroundAudioInfo(std::uint32_t channelMask, std::uint32_t channelCount) {
    return (channelMask << 16U) | channelCount;
}

constexpr std::uint32_t kStereoAudio =
    surroundAudioInfo(kSpeakerFrontLeft | kSpeakerFrontRight, kStereoChannelCount);

// What the host said in the body of its reply, for one log line.
QString hostSays(const std::optional<moonxml::Status>& status) {
    if (!status) { return QStringLiteral("(no root element)"); }
    return QStringLiteral("%1 %2").arg(status->code).arg(QString::fromStdString(status->message));
}

QString failureToken(moonlight::SessionFailure failure) {
    switch (failure) {
    case moonlight::SessionFailure::Unreachable:
        return QStringLiteral("unreachable");
    case moonlight::SessionFailure::NotPaired:
        return QStringLiteral("notPaired");
    case moonlight::SessionFailure::TrustLost:
        return QStringLiteral("trustLost");
    case moonlight::SessionFailure::HostReplaced:
        return QStringLiteral("hostReplaced");
    case moonlight::SessionFailure::LaunchRejected:
        return QStringLiteral("launchRejected");
    case moonlight::SessionFailure::AppAlreadyRunning:
        return QStringLiteral("appAlreadyRunning");
    case moonlight::SessionFailure::ResumeFailed:
        return QStringLiteral("resumeFailed");
    case moonlight::SessionFailure::RtspRejected:
        return QStringLiteral("rtspRejected");
    case moonlight::SessionFailure::ControlLost:
        return QStringLiteral("controlLost");
    case moonlight::SessionFailure::Dropped:
        return QStringLiteral("dropped");
    case moonlight::SessionFailure::HostEnded:
    default:
        return QStringLiteral("hostEnded");
    }
}

} // namespace

MoonlightSession::MoonlightSession(MoonlightHttp* http, repository::MoonlightHost host,
                                   QObject* parent, const PriorityRequester* priority)
    : QObject(parent), http_(http), host_(std::move(host)),
      control_(std::make_unique<MoonlightControlStream>(priority)),
      rtsp_(std::make_unique<MoonlightRtspClient>()) {
    // Both handlers run on the control stream's service thread. A link change and
    // a TERMINATION only emit, and the queued connections below are what hop
    // onto the Qt loop; every other host event is applied there and then.
    control_->setLinkHandler([this](bool connected) { emit controlLinkChanged(connected); });
    control_->setEventHandler([this](const moonwire::HostEvent& event) { onHostEvent(event); });
    QObject::connect(
        this, &MoonlightSession::controlLinkChanged, this,
        [this](bool connected) {
            qCInfo(lcMoon) << "control link to" << host_.address << (connected ? "up" : "down");
            dispatch(connected ? moonlight::SessionEvent{moonlight::moon_event::ControlConnected{}}
                               : moonlight::SessionEvent{moonlight::moon_event::ControlLost{}});
        },
        Qt::QueuedConnection);
    QObject::connect(
        this, &MoonlightSession::hostTerminated, this,
        [this] {
            qCInfo(lcMoon) << host_.address << "sent TERMINATION";
            dispatch(moonlight::moon_event::HostTerminated{});
        },
        Qt::QueuedConnection);
    QObject::connect(
        this, &MoonlightSession::hdrModeChanged, this,
        [this](bool enabled) {
            if (mediaPipeline_ != nullptr) {
                if (mediaPipeline_->decoder != nullptr) {
                    mediaPipeline_->decoder->setStreamHdr10(enabled);
                }
                if (mediaPipeline_->counters != nullptr) {
                    mediaPipeline_->counters->hdr10Active.store(enabled, std::memory_order_relaxed);
                }
            }
        },
        Qt::QueuedConnection);

    QObject::connect(rtsp_.get(), &MoonlightRtspClient::connected, this,
                     [this] { dispatch(moonlight::moon_event::RtspReady{}); });
    QObject::connect(rtsp_.get(), &MoonlightRtspClient::transportError, this,
                     [this] { dispatch(moonlight::moon_event::RtspFailed{}); });

    rtpPingTimer_ = new QTimer(this);
    rtpPingTimer_->setInterval(kRtpPingIntervalMs);
    QObject::connect(rtpPingTimer_, &QTimer::timeout, this, &MoonlightSession::sendRtpPings);
}

MoonlightSession::~MoonlightSession() {
    // No /cancel from here: the shared HTTP gateway is a sibling child of the
    // manager and may already be gone. The manager stops every session first,
    // which is where a stranded app is handed back.
    launched_ = false;
    teardown();
}

MoonlightSession::MediaPipeline::~MediaPipeline() {
    // Stop receiver FIRST so MediaReceive joins and never signals wake fds or
    // pushes slots into decoderLink/soundLink while decoder/audio tear down.
    if (receiver != nullptr) { receiver->stop(); }
    if (decoder != nullptr) { decoder->stop(); }
    if (audio != nullptr) { audio->stop(); }
    receiver.reset();
    audio.reset();
    decoder.reset();
    if (decoderWakeFd >= 0) {
        ::close(decoderWakeFd);
        decoderWakeFd = -1;
    }
    if (audioWakeFd >= 0) {
        ::close(audioWakeFd);
        audioWakeFd = -1;
    }
}

void MoonlightSession::start(const QString& appId, const QString& appName) {
    ++reconfigureGen_;
    playMode_ = false;
    reconfiguring_ = false;
    frameExchange_ = nullptr;
    appId_ = appId;
    appName_ = appName;
    rtspCseq_ = 1;
    rikeyReady_ = false;
    launched_ = false;
    wentLive_ = false;
    everStarted_ = true;
    refusalMessage_.clear();
    stream_ = moonrtsp::StreamConfig{};
    qCInfo(lcMoon) << "session start on" << host_.address << "app" << appId_ << "pads"
                   << slots_.size();
    dispatch(moonlight::moon_event::StartRequested{});
}

void MoonlightSession::startPlayStream(const QString& appId, const QString& appName,
                                       const moonrtsp::StreamConfig& desiredConfig,
                                       screen::VideoFrameExchange* frameExchange,
                                       const screen::VideoCapabilities& videoCaps,
                                       PriorityRequester* priority) {
    ++reconfigureGen_;
    playMode_ = true;
    reconfiguring_ = false;
    desiredPlayStream_ = desiredConfig;
    frameExchange_ = frameExchange;
    videoCaps_ = videoCaps;
    mediaPriority_ = priority;
    appId_ = appId;
    appName_ = appName;
    rtspCseq_ = 1;
    rikeyReady_ = false;
    launched_ = false;
    wentLive_ = false;
    everStarted_ = true;
    refusalMessage_.clear();
    stream_ = desiredConfig;
    hdr10Active_.store(stream_.hdr10, std::memory_order_release);
    qCInfo(lcMoon) << "play stream start on" << host_.address << "app" << appId_ << "mode"
                   << stream_.width << "x" << stream_.height << "@" << stream_.fps;
    dispatch(moonlight::moon_event::StartRequested{});
}

bool MoonlightSession::reconfigurePlayStream(const moonrtsp::StreamConfig& desiredConfig) {
    if (!playMode_ || frameExchange_ == nullptr || appId_.isEmpty()) { return false; }
    ++reconfigureGen_;
    reconfiguring_ = true;
    desiredPlayStream_ = desiredConfig;
    stream_ = desiredConfig;
    hdr10Active_.store(stream_.hdr10, std::memory_order_release);

    // Tear down active media/control sockets WITHOUT cancelling the running app
    // or clearing VideoFrameExchange so the last picture stays mounted under
    // the "Switching…" pill while /resume + RTSP ANNOUNCE renegotiates.
    launched_ = false;
    wentLive_ = false;
    handBackOnTeardown_ = false;
    if (control_) {
        control_->stop(false);
        control_->setDiscardSockets(-1, -1);
    }
    stopMediaPipeline(/*clearExchange=*/false);
    if (rtsp_) { rtsp_->close(); }
    if (rtpPingTimer_ != nullptr) { rtpPingTimer_->stop(); }
    if (rtpVideoFd_ >= 0) {
        ::close(rtpVideoFd_);
        rtpVideoFd_ = -1;
    }
    if (rtpAudioFd_ >= 0) {
        ::close(rtpAudioFd_);
        rtpAudioFd_ = -1;
    }
    audioPingPayload_.clear();
    videoPingPayload_.clear();
    audioPort_ = 0;
    videoPort_ = 0;
    controlPort_ = 0;
    controlConnectData_ = 0;
    rtspSessionId_.clear();
    rtpPingSequence_ = 0;
    rtspCseq_ = 1;
    sodium_memzero(rikey_.data(), rikey_.size());
    rikeyReady_ = false;
    refusalMessage_.clear();
    machine_ = moonlight::SessionState{};

    qCInfo(lcMoon) << "reconfiguring play stream on" << host_.address << "app" << appId_ << "mode"
                   << stream_.width << "x" << stream_.height << "@" << stream_.fps
                   << "hdr:" << stream_.hdr10;
    dispatch(moonlight::moon_event::StartRequested{});
    return true;
}

moonwire::HdrMetadata MoonlightSession::hdrMetadata() const noexcept {
    // Acquire-order against onHostEvent()'s release store on hdr10Active_ so
    // mastering metadata loads observe the values published before hdr10Active_.
    static_cast<void>(hdr10Active_.load(std::memory_order_acquire));
    moonwire::HdrMetadata meta;
    meta.maxDisplayLuminance = hdrMaxLuminance_.load(std::memory_order_relaxed);
    meta.minDisplayLuminance = hdrMinLuminance_.load(std::memory_order_relaxed);
    meta.maxContentLightLevel = hdrMaxCll_.load(std::memory_order_relaxed);
    meta.maxFrameAverageLightLevel = hdrMaxFall_.load(std::memory_order_relaxed);
    return meta;
}

void MoonlightSession::sendKeyboard(bool pressed, std::uint16_t winVk, std::uint8_t modifiers) {
    if (control_) { control_->sendKeyboard(pressed, winVk, modifiers); }
}

void MoonlightSession::sendMouseMoveAbs(std::int16_t x, std::int16_t y, std::int16_t refWidth,
                                        std::int16_t refHeight) {
    if (control_) { control_->sendMouseMoveAbs(x, y, refWidth, refHeight); }
}

void MoonlightSession::sendMouseMoveRel(std::int16_t dx, std::int16_t dy) {
    if (control_) { control_->sendMouseMoveRel(dx, dy); }
}

void MoonlightSession::sendMouseButton(bool pressed, std::uint8_t button) {
    if (control_) { control_->sendMouseButton(pressed, button); }
}

void MoonlightSession::sendMouseScroll(std::int16_t amount) {
    if (control_) { control_->sendMouseScroll(amount); }
}

void MoonlightSession::sendMouseHScroll(std::int16_t amount) {
    if (control_) { control_->sendMouseHScroll(amount); }
}

void MoonlightSession::sendUtf8Text(const QString& text) {
    if (!control_ || text.isEmpty()) { return; }
    const QByteArray utf8 = text.toUtf8();
    qsizetype off = 0;
    while (off < utf8.size()) {
        const qsizetype chunk = std::min<qsizetype>(
            utf8.size() - off, static_cast<qsizetype>(moonwire::kUtf8TextMaxBytes));
        control_->sendUtf8Text(utf8.constData() + off, static_cast<std::size_t>(chunk));
        off += chunk;
    }
}

void MoonlightSession::stop(bool handBackApp) {
    qCInfo(lcMoon) << "session stop requested on" << host_.address << "hand back" << handBackApp;
    handBackOnTeardown_ = handBackApp;
    dispatch(moonlight::moon_event::StopRequested{});
    handBackOnTeardown_ = false;
}

MoonlightSession::PadDeclaration
MoonlightSession::declarationFor(std::uint8_t number, int storedType,
                                 const moonlight::SourceCapabilities& source) {
    PadDeclaration pad;
    pad.number = number;
    const auto arrival = moonlight::arrivalForBinding(storedType, source);
    pad.type = arrival.type;
    pad.capabilities = arrival.capabilities;
    pad.buttons = moonlight::declaredButtons(pad.capabilities);
    return pad;
}

std::optional<std::uint8_t>
MoonlightSession::attachController(const QString& slotId, int storedType,
                                   const moonlight::SourceCapabilities& source) {
    const auto number = slots_.assign(slotId.toStdString());
    if (!number) { return std::nullopt; }
    const PadDeclaration pad = declarationFor(*number, storedType, source);
    pads_.insert(slotId, pad);
    forgetTouchFrame(pad.number);
    activeMask_.store(slots_.activeMask(), std::memory_order_relaxed);
    qCInfo(lcMoon) << "pad" << slotId << "takes controller" << pad.number << "on" << host_.address
                   << "type" << pad.type << "caps" << pad.capabilities << "mask"
                   << activeMask_.load(std::memory_order_relaxed);
    announcePad(slotId);
    return number;
}

std::size_t MoonlightSession::detachController(const QString& slotId) {
    const auto released = slots_.release(slotId.toStdString());
    pads_.remove(slotId);
    if (released) { forgetTouchFrame(*released); }
    const std::uint16_t mask = slots_.activeMask();
    activeMask_.store(mask, std::memory_order_relaxed);
    // The unplug IS the packet: the controller is still named, its bit is gone.
    if (released && control_ && control_->isConnected()) {
        control_->sendControllerMulti(*released, mask, 0, 0, 0, 0, 0, 0, 0);
    }
    qCInfo(lcMoon) << "pad" << slotId << "left" << host_.address << "mask" << mask << "remaining"
                   << slots_.size();
    return slots_.size();
}

std::optional<std::uint8_t>
MoonlightSession::reannounceController(const QString& slotId, int storedType,
                                       const moonlight::SourceCapabilities& source) {
    const auto it = pads_.find(slotId);
    if (it == pads_.end()) { return std::nullopt; }
    const PadDeclaration wanted = declarationFor(it->number, storedType, source);
    const moonlight::AnnouncedPad held{it->type, it->capabilities};
    if (!moonlight::hostBuildsAnotherPad(held, {wanted.type, wanted.capabilities})) {
        qCInfo(lcMoon) << "pad" << slotId << "already rides" << host_.address << "as controller"
                       << wanted.number << "as the pad it asks for";
        return wanted.number;
    }
    *it = wanted;
    // The pad the host builds next has asked for no motion yet, and holds no contact.
    motionGate_.clear(wanted.number);
    forgetTouchFrame(wanted.number);
    replugPad(wanted);
    return wanted.number;
}

// A link not up yet has nothing to unplug: startStreaming announces the pad as it now stands.
void MoonlightSession::replugPad(const PadDeclaration& pad) {
    if (!control_ || !control_->isConnected()) {
        qCInfo(lcMoon) << "controller" << pad.number << "on" << host_.address
                       << "declared again before the link is up; held";
        return;
    }
    qCInfo(lcMoon) << "replugging controller" << pad.number << "on" << host_.address << "as type"
                   << pad.type << "caps" << pad.capabilities;
    const std::uint16_t mask = activeMask_.load(std::memory_order_relaxed);
    const auto otherPads = static_cast<std::uint16_t>(mask & ~(1U << pad.number));
    control_->sendControllerReplug(pad.number, otherPads, pad.type, pad.capabilities, pad.buttons);
    control_->sendControllerMulti(pad.number, mask, 0, 0, 0, 0, 0, 0, 0);
}

std::optional<std::uint8_t> MoonlightSession::controllerNumber(const QString& slotId) const {
    return slots_.numberFor(slotId.toStdString());
}

QString MoonlightSession::slotForController(std::uint8_t number) const {
    const auto slot = slots_.slotFor(number);
    return slot ? QString::fromStdString(*slot) : QString();
}

void MoonlightSession::announcePad(const QString& slotId) {
    if (!control_ || !control_->isConnected()) { return; }
    const auto it = pads_.constFind(slotId);
    if (it == pads_.constEnd()) { return; }
    control_->sendControllerArrival(it->number, it->type, it->capabilities, it->buttons);
    // And its first state, zeroed, carrying the active mask: a bound pad nobody
    // has touched yet is then a pad the game can see rather than a name the
    // host is still waiting to hear from.
    control_->sendControllerMulti(it->number, activeMask_.load(std::memory_order_relaxed), 0, 0, 0,
                                  0, 0, 0, 0);
}

void MoonlightSession::dispatch(const moonlight::SessionEvent& event) {
    run(moonlight::reduce(machine_, event));
}

void MoonlightSession::run(const moonlight::Reduction& reduction) {
    if (reduction.next) {
        machine_ = *reduction.next;
        switch (machine_.phase) {
        case moonlight::SessionPhase::Idle:
            setLinkState(MoonlightLinkState::Idle);
            break;
        case moonlight::SessionPhase::Streaming:
            setLinkState(MoonlightLinkState::Live);
            break;
        case moonlight::SessionPhase::Failed:
            setLinkState(MoonlightLinkState::Failed);
            break;
        default:
            setLinkState(MoonlightLinkState::Linking);
            break;
        }
    }
    for (const auto effect : reduction.effects) { runEffect(effect); }
}

void MoonlightSession::notifyFailure() {
    if (!machine_.failure) { return; }
    const QString token = failureToken(*machine_.failure);
    qCWarning(lcMoon) << "session on" << host_.address << "gave up:" << token;
    if (reconfiguring_) {
        reconfiguring_ = false;
        emit reconfigureFinished(false);
    }
    emit failed(token);
}

// One forward per effect the reducer can ask for. Long because the reducer names this many;
// the switch is what the compiler checks when it gains one.
void MoonlightSession::runEffect(moonlight::SessionEffect effect) {
    using moonlight::SessionEffect;
    switch (effect) {
    case SessionEffect::FetchServerInfo:
        fetchServerInfo();
        break;
    case SessionEffect::SendLaunch:
        sendLaunch();
        break;
    case SessionEffect::OpenRtsp:
        openRtsp();
        break;
    case SessionEffect::SendRtspOptions:
        sendRtspStep(moonlight::RtspStep::Options);
        break;
    case SessionEffect::SendRtspDescribe:
        sendRtspStep(moonlight::RtspStep::Describe);
        break;
    case SessionEffect::SendRtspSetupAudio:
        sendRtspStep(moonlight::RtspStep::SetupAudio);
        break;
    case SessionEffect::SendRtspSetupVideo:
        sendRtspStep(moonlight::RtspStep::SetupVideo);
        break;
    case SessionEffect::SendRtspSetupControl:
        sendRtspStep(moonlight::RtspStep::SetupControl);
        break;
    case SessionEffect::SendRtspAnnounce:
        sendRtspStep(moonlight::RtspStep::Announce);
        break;
    case SessionEffect::SendRtspPlay:
        sendRtspStep(moonlight::RtspStep::Play);
        break;
    case SessionEffect::ConnectControl:
        connectControl();
        break;
    case SessionEffect::StartStreaming:
        startStreaming();
        break;
    case SessionEffect::SendTermination:
        if (control_) { control_->stop(true); }
        break;
    case SessionEffect::Teardown:
        teardown();
        break;
    case SessionEffect::NotifyFailure:
        notifyFailure();
        break;
    }
}

void MoonlightSession::setLinkState(MoonlightLinkState state) {
    if (linkState_ == state) { return; }
    linkState_ = state;
    emit linkStateChanged();
}

MoonlightHttp::BodyCb MoonlightSession::guarded(MoonlightHttp::BodyCb cb) {
    QPointer<MoonlightSession> self(this);
    const std::uint64_t gen = reconfigureGen_;
    return [self, gen, cb = std::move(cb)](int status, const QByteArray& body) {
        auto* live = self.data();
        if (live == nullptr || live->reconfigureGen_ != gen) { return; }
        cb(status, body);
    };
}

// What the plaintext port can settle: whether anything answered, whether it is the host the record
// anchors, and - for a host never paired - the trust question too, since there is no certificate
// to ask it with. Everything else goes on to askTrust().
void MoonlightSession::onServerInfoReply(int status, const QByteArray& body) {
    if (status != 200) {
        qCWarning(lcMoon) << "serverinfo on" << host_.address << "answered HTTP" << status;
        dispatch(moonlight::moon_event::ServerInfoFailed{});
        return;
    }
    const std::string xml = body.toStdString();
    const auto info = moonxml::parseServerInfo(xml);
    if (!info) {
        qCWarning(lcMoon) << "serverinfo on" << host_.address << "unusable: host"
                          << hostSays(moonxml::parseStatus(xml));
        dispatch(moonlight::moon_event::ServerInfoFailed{});
        return;
    }
    if (moonlight::hostIdentityChanged(host_.uuid.toStdString(), info->uuid)) {
        // Another machine behind the address: the stored certificate anchors nothing, and a TLS
        // call would only fail less usefully.
        qCWarning(lcMoon) << host_.address << "answers as" << QString::fromStdString(info->uuid)
                          << "remembered as" << host_.uuid << ": host replaced";
        moonlight::moon_event::ServerInfoOk ev;
        ev.remembered = host_.paired();
        ev.identityChanged = true;
        dispatch(ev);
        return;
    }
    if (!host_.paired()) {
        qCInfo(lcMoon) << "serverinfo on" << host_.address << "answered; not paired";
        moonlight::moon_event::ServerInfoOk ev;
        ev.paired = false;
        ev.remembered = false;
        dispatch(ev);
        return;
    }
    askTrust();
}

// TWO QUESTIONS, TWO CALLS. The plaintext port answers whether anything is there and whether it is
// the host the record anchors, and nothing else: Sunshine computes PairStatus on the mutual-TLS
// route alone and hands every plaintext caller a 0, its own paired devices included, so a session
// gated on this flag never started against a live host, which no amount of pairing made visible.
// The trust question is asked by askTrust().
void MoonlightSession::fetchServerInfo() {
    http_->getPlain(
        host_.address, host_.httpPort, QStringLiteral("/serverinfo"), QUrlQuery(),
        guarded([this](int status, const QByteArray& body) { onServerInfoReply(status, body); }));
}

void MoonlightSession::askTrust() {
    http_->getTls(host_.address, host_.httpsPort, QStringLiteral("/serverinfo"), QUrlQuery(),
                  host_.serverCertPem, guarded([this](int status, const QByteArray& body) {
                      moonlight::moon_event::ServerInfoOk ev;
                      ev.remembered = true;
                      const auto info = status == 200 ? moonxml::parseServerInfo(body.toStdString())
                                                      : std::optional<moonxml::ServerInfo>{};
                      if (!info) {
                          // The plaintext port answered a moment ago, so this is
                          // the host declining the certificate, not a cable.
                          qCWarning(lcMoon) << host_.address << "refused mutual TLS (HTTP" << status
                                            << "): trust lost";
                          ev.paired = false;
                          dispatch(ev);
                          return;
                      }
                      ev.paired = info->pairStatus == 1;
                      ev.currentGame = info->currentGame;
                      hostCodecModeSupport_ = info->serverCodecModeSupport;
                      if (playMode_) {
                          // Intersect desired stream config with host's advertised codecs/HDR.
                          stream_ = desiredPlayStream_;
                          if (stream_.bitStreamFormat == 2 &&
                              (hostCodecModeSupport_ & moonproto::kCodecModeAv1) == 0U) {
                              stream_.bitStreamFormat =
                                  (hostCodecModeSupport_ & moonproto::kCodecModeHevc) != 0U ? 1 : 0;
                          }
                          if (stream_.bitStreamFormat == 1 &&
                              (hostCodecModeSupport_ & moonproto::kCodecModeHevc) == 0U &&
                              hostCodecModeSupport_ != 0U) {
                              stream_.bitStreamFormat = 0;
                          }
                          if (stream_.hdr10 && hostCodecModeSupport_ != 0U) {
                              const std::uint32_t hdrMask = stream_.bitStreamFormat == 2
                                                                ? moonproto::kCodecModeAv1Hdr10
                                                                : moonproto::kCodecModeHevcHdr10;
                              if ((hostCodecModeSupport_ & hdrMask) == 0U) {
                                  stream_.hdr10 = false;
                              }
                          }
                          stream_.doubleRefresh =
                              host_.doubleRefresh && info->supportsDoubleRefresh;
                      }
                      qCInfo(lcMoon)
                          << "serverinfo on" << host_.address << "over TLS: paired" << ev.paired
                          << "currentgame" << info->currentGame << "mode" << stream_.width << "x"
                          << stream_.height << "@" << stream_.fps;
                      dispatch(ev);
                  }));
}

// One control-stream key per attempt (Wolf keys the control AES-GCM on this rikey). The rikeyid is
// minted with it: nothing this client sends is keyed on it today, but a host is free to be, and the
// other two clients mint one, so a constant here would be an assumption about a host we do not
// control. A launch that promotes to /resume keeps both. False only when there is no entropy.
bool MoonlightSession::ensureRikey() {
    if (rikeyReady_) { return true; }
    std::array<std::uint8_t, 4> id{};
    if (!mooncrypto::randomBytes(rikey_.data(), rikey_.size()) ||
        !mooncrypto::randomBytes(id.data(), id.size())) {
        return false;
    }
    rikeyId_ = bits::loadLe32(id.data());
    rikeyReady_ = true;
    return true;
}

// Controller-only /resume carries only the key and the audio settings so the
// host's desktop stays untouched; Play-mode /launch and /resume carry mode,
// HDR, virtualDisplay, and surroundAudioInfo so mid-stream settings apply.
QUrlQuery MoonlightSession::launchQuery(bool resuming) const {
    QUrlQuery query;
    const bool useVirtualDisplay = stream_.virtualDisplayOverride.has_value()
                                       ? *stream_.virtualDisplayOverride
                                       : host_.virtualDisplay;
    const bool vendorSupportsVirtual =
        host_.vendor == QLatin1String("apollo") || host_.vendor == QLatin1String("vibepollo");
    if (!resuming) {
        query.addQueryItem(QStringLiteral("appid"), appId_);
        query.addQueryItem(
            QStringLiteral("mode"),
            QStringLiteral("%1x%2x%3").arg(stream_.width).arg(stream_.height).arg(stream_.fps));
        query.addQueryItem(QStringLiteral("additionalStates"), QStringLiteral("1"));
        query.addQueryItem(QStringLiteral("sops"),
                           playMode_ ? QStringLiteral("1") : QStringLiteral("0"));
        if (playMode_) {
            query.addQueryItem(QStringLiteral("hdrMode"),
                               stream_.hdr10 ? QStringLiteral("1") : QStringLiteral("0"));
            if (vendorSupportsVirtual) {
                query.addQueryItem(QStringLiteral("virtualDisplay"),
                                   useVirtualDisplay ? QStringLiteral("1") : QStringLiteral("0"));
                if (useVirtualDisplay && stream_.doubleRefresh) {
                    query.addQueryItem(QStringLiteral("double_refresh"), QStringLiteral("1"));
                }
            }
        }
    } else if (playMode_) {
        query.addQueryItem(
            QStringLiteral("mode"),
            QStringLiteral("%1x%2x%3").arg(stream_.width).arg(stream_.height).arg(stream_.fps));
        query.addQueryItem(QStringLiteral("sops"), QStringLiteral("1"));
        query.addQueryItem(QStringLiteral("hdrMode"),
                           stream_.hdr10 ? QStringLiteral("1") : QStringLiteral("0"));
        if (vendorSupportsVirtual) {
            query.addQueryItem(QStringLiteral("virtualDisplay"),
                               useVirtualDisplay ? QStringLiteral("1") : QStringLiteral("0"));
            if (useVirtualDisplay && stream_.doubleRefresh) {
                query.addQueryItem(QStringLiteral("double_refresh"), QStringLiteral("1"));
            }
        }
    }
    query.addQueryItem(QStringLiteral("rikey"),
                       QString::fromStdString(util::toHex(rikey_.data(), rikey_.size())));
    query.addQueryItem(QStringLiteral("rikeyid"), QString::number(rikeyId_));
    // Controller-only sessions keep host local audio on (1); Play sessions route
    // PC audio to Dish (0) with 2.0 / 5.1 / 7.1 surround negotiation.
    query.addQueryItem(QStringLiteral("localAudioPlayMode"),
                       playMode_ ? QStringLiteral("0") : QStringLiteral("1"));
    const std::uint32_t surround =
        !playMode_ ? kStereoAudio
                   : (stream_.audioChannels == 8   ? moonproto::kSurroundInfo71
                      : stream_.audioChannels == 6 ? moonproto::kSurroundInfo51
                                                   : moonproto::kSurroundInfoStereo);
    query.addQueryItem(QStringLiteral("surroundAudioInfo"), QString::number(surround));
    return query;
}

void MoonlightSession::onLaunchAccepted(const QString& path, const moonxml::LaunchResult& launch) {
    if (machine_.phase != moonlight::SessionPhase::Launching) {
        // THE LAUNCH WE WALKED AWAY FROM CAME GOOD ANYWAY. The last pad left while the reply was
        // in flight, so the reducer will not act on it and nothing is riding the session. The host
        // is holding an app on our behalf all the same: hand it straight back, or it sits there
        // refusing every later /launch.
        qCInfo(lcMoon) << path << "on" << host_.address
                       << "answered after the session closed; handing back";
        cancelStrandedApp();
        return;
    }
    rtspTarget_ = QStringLiteral("rtsp://%1:%2")
                      .arg(QString::fromStdString(launch.rtspHost))
                      .arg(launch.rtspPort);
    rtspPort_ = launch.rtspPort;
    // The host's launch reply may hand out a fake session IP; dial the host we already know, not
    // the parroted string.
    rtspHostAddress_ = host_.address;
    launched_ = true;
    dispatch(moonlight::moon_event::LaunchOk{});
}

// A HOST SAYS NO IN THE BODY, NOT IN THE STATUS LINE: a second /launch is answered HTTP 200
// carrying status_code="400" and "An app is already running on this host". Reading only the HTTP
// status turns that into a missing sessionUrl0 further down and names the wrong thing.
void MoonlightSession::onLaunchRefused(const QString& path, const QByteArray& body,
                                       const std::optional<moonxml::Status>& refusal) {
    if (refusal && refusal->appAlreadyRunning()) {
        qCInfo(lcMoon) << host_.address << "already has an app running; resume" << refusal->resume;
        dispatch(moonlight::moon_event::LaunchBusy{refusal->resume});
        return;
    }
    qCWarning(lcMoon) << path << "refused by" << host_.address << ":"
                      << QString::fromUtf8(body.left(512));
    if (refusal && !refusal->message.empty()) {
        refusalMessage_ = QString::fromStdString(refusal->message);
    } else if (refusal) {
        refusalMessage_ = QString::number(refusal->code);
    }
    dispatch(moonlight::moon_event::LaunchFailed{});
}

void MoonlightSession::onLaunchReply(const QString& path, int status, const QByteArray& body) {
    const std::string xml = body.toStdString();
    const auto refusal = moonxml::parseStatus(xml);
    const auto launch = moonxml::parseLaunch(xml);
    qCInfo(lcMoon) << path << "on" << host_.address << "HTTP" << status << "host"
                   << hostSays(refusal) << "rtsp port" << (launch ? launch->rtspPort : 0);
    if (status == 200 && launch && launch->launched) {
        onLaunchAccepted(path, *launch);
        return;
    }
    onLaunchRefused(path, body, refusal);
}

void MoonlightSession::sendLaunch() {
    if (!ensureRikey()) {
        qCWarning(lcMoon) << "launch on" << host_.address << "aborted: no entropy for the rikey";
        dispatch(moonlight::moon_event::LaunchFailed{});
        return;
    }
    const bool resuming = machine_.resuming;
    const QString path = resuming ? QStringLiteral("/resume") : QStringLiteral("/launch");
    http_->getTls(host_.address, host_.httpsPort, path, launchQuery(resuming), host_.serverCertPem,
                  guarded([this, path](int status, const QByteArray& body) {
                      onLaunchReply(path, status, body);
                  }));
}

void MoonlightSession::openRtsp() {
    qCInfo(lcMoon) << "rtsp handshake to" << rtspHostAddress_ << rtspPort_ << "target"
                   << rtspTarget_;
    rtsp_->open(rtspHostAddress_, rtspPort_);
}

// The request text for one handshake step. Every step takes the next CSeq, which is why this is
// not const: the host matches each reply to its request by it.
QString MoonlightSession::rtspRequestFor(moonlight::RtspStep step) {
    switch (step) {
    case moonlight::RtspStep::Options:
        return QString::fromStdString(
            moonrtsp::formatOptions(rtspCseq_++, rtspTarget_.toStdString()));
    case moonlight::RtspStep::Describe:
        return QString::fromStdString(
            moonrtsp::formatDescribe(rtspCseq_++, rtspTarget_.toStdString()));
    case moonlight::RtspStep::SetupAudio:
    case moonlight::RtspStep::SetupVideo:
    case moonlight::RtspStep::SetupControl:
        return QString::fromStdString(moonrtsp::formatSetup(
            rtspCseq_++, stepStreamId(step).toStdString(), rtspSessionId_.toStdString()));
    case moonlight::RtspStep::Announce:
        return QString::fromStdString(moonrtsp::formatAnnounce(
            rtspCseq_++, rtspSessionId_.toStdString(), moonrtsp::buildAnnouncePayload(stream_)));
    case moonlight::RtspStep::Play:
        return QString::fromStdString(moonrtsp::formatPlay(rtspCseq_++, rtspTarget_.toStdString(),
                                                           rtspSessionId_.toStdString()));
    }
    return {};
}

// The audio and video SETUPs leave the same two facts behind - the port the stream answers on and
// the payload its hole-punch pings must carry - and each one's arrival is what lets the pings
// start.
void MoonlightSession::absorbMediaSetup(const char* stream, const moonrtsp::Response& response,
                                        int& port, QByteArray& pingPayload) {
    port = moonrtsp::transportPort(response).value_or(0);
    pingPayload = QByteArray::fromStdString(moonrtsp::pingPayload(response).value_or(""));
    qCInfo(lcMoon) << "setup" << stream << "port" << port << "ping payload" << pingPayload.size()
                   << "bytes";
    ensureRtpPings();
}

// Absorb the per-step transport data the later phases need, then let the reducer advance.
void MoonlightSession::onRtspReply(moonlight::RtspStep step,
                                   const std::optional<moonrtsp::Response>& response) {
    if (!response || !response->ok()) {
        dispatch(moonlight::moon_event::RtspFailed{});
        return;
    }
    if (const auto id = moonrtsp::sessionId(*response); id && rtspSessionId_.isEmpty()) {
        rtspSessionId_ = QString::fromStdString(*id);
    }
    if (step == moonlight::RtspStep::Describe) {
        describeCaps_ = moonrtsp::parseDescribeCaps(response->payload);
        if (playMode_) {
            stream_.encryptionEnabled = moonproto::kEncControlV2;
            if ((describeCaps_.encryptionRequested & moonproto::kEncVideo) != 0U) {
                stream_.encryptionEnabled |= moonproto::kEncVideo;
            }
            if ((describeCaps_.encryptionRequested & moonproto::kEncAudio) != 0U) {
                stream_.encryptionEnabled |= moonproto::kEncAudio;
            }
            stream_.refPicInvalidation = true;
        }
    } else if (step == moonlight::RtspStep::SetupAudio) {
        absorbMediaSetup("audio", *response, audioPort_, audioPingPayload_);
    } else if (step == moonlight::RtspStep::SetupVideo) {
        absorbMediaSetup("video", *response, videoPort_, videoPingPayload_);
    } else if (step == moonlight::RtspStep::SetupControl) {
        controlPort_ = moonrtsp::transportPort(*response).value_or(0);
        controlConnectData_ = moonrtsp::connectData(*response).value_or(0);
        qCInfo(lcMoon) << "setup control port" << controlPort_ << "connect data"
                       << controlConnectData_;
    }
    dispatch(moonlight::moon_event::RtspStepOk{});
}

void MoonlightSession::sendRtspStep(moonlight::RtspStep step) {
    const std::uint64_t gen = reconfigureGen_;
    rtsp_->request(rtspRequestFor(step),
                   [this, step, gen](const std::optional<moonrtsp::Response>& response) {
                       if (reconfigureGen_ != gen) { return; }
                       onRtspReply(step, response);
                   });
}

void MoonlightSession::connectControl() {
    if (controlPort_ <= 0) {
        qCWarning(lcMoon) << "control setup named no port on" << host_.address;
        dispatch(moonlight::moon_event::ControlLost{});
        return;
    }
    if (!control_->start(host_.address.toStdString(), static_cast<std::uint16_t>(controlPort_),
                         controlConnectData_, rikey_)) {
        qCWarning(lcMoon) << "control stream would not start against" << host_.address
                          << controlPort_;
        dispatch(moonlight::moon_event::ControlLost{});
    }
    // Success/failure of the ENet connect arrives via the link handler.
}

void MoonlightSession::startStreaming() {
    // Announce EVERY attached pad so the host plugs one virtual controller per
    // binding. The media ports have been pinged since SETUP named them.
    wentLive_ = true;
    qCInfo(lcMoon) << "session live on" << host_.address << "announcing" << pads_.size() << "pads";
    for (auto it = pads_.constBegin(); it != pads_.constEnd(); ++it) {
        forgetTouchFrame(it->number);
        control_->sendControllerArrival(it->number, it->type, it->capabilities, it->buttons);
        control_->sendControllerMulti(it->number, activeMask_.load(std::memory_order_relaxed), 0, 0,
                                      0, 0, 0, 0, 0);
    }
    if (playMode_ && frameExchange_ != nullptr) {
        startMediaPipeline();
        if (reconfiguring_) {
            reconfiguring_ = false;
            emit reconfigureFinished(true);
        }
    } else {
        ensureRtpPings();
    }
}

void MoonlightSession::startMediaPipeline() {
    stopMediaPipeline();
    if (frameExchange_ == nullptr) { return; }

    const std::string addrStr = host_.address.toStdString();
    in_addr v4Check{};
    const int family = ::inet_pton(AF_INET, addrStr.c_str(), &v4Check) == 1 ? AF_INET : AF_INET6;
    if (rtpVideoFd_ < 0 && videoPort_ > 0) {
        rtpVideoFd_ = screen::openMediaSocket(family);
    } else if (rtpVideoFd_ >= 0) {
        screen::tuneMediaSocket(rtpVideoFd_, family);
    }
    if (rtpAudioFd_ < 0 && audioPort_ > 0) {
        rtpAudioFd_ = screen::openMediaSocket(family);
    } else if (rtpAudioFd_ >= 0) {
        screen::tuneMediaSocket(rtpAudioFd_, family);
    }
    if (control_) { control_->setDiscardSockets(-1, -1); }
    if (rtpPingTimer_ != nullptr) { rtpPingTimer_->stop(); }

    const auto codecId = stream_.bitStreamFormat == 2   ? screen::VideoCodecId::Av1
                         : stream_.bitStreamFormat == 1 ? screen::VideoCodecId::Hevc
                                                        : screen::VideoCodecId::H264;
    const screen::ProbedVideoCodec* probed = videoCaps_.find(codecId);
    if (probed == nullptr || probed->backends.empty()) {
        qCWarning(lcMoon) << "no video decoder available for negotiated moonlight codec";
        return;
    }

    auto pipe = std::make_unique<MediaPipeline>();
    pipe->decoderWakeFd = screen::openWakeFd();
    pipe->audioWakeFd = screen::openWakeFd();
    if (pipe->decoderWakeFd < 0 || pipe->audioWakeFd < 0) { return; }

    pipe->rxCtx =
        MediaPipeline::ReceiverWakeCtx{pipe->decoderWakeFd, pipe->audioWakeFd, control_.get()};
    pipe->decCtx = MediaPipeline::DecoderWakeCtx{control_.get()};

    pipe->clock = std::make_unique<dish::screen::StreamClock>();
    pipe->decoderLink = std::make_unique<dish::screen::DecoderLink>();
    pipe->soundLink = std::make_unique<dish::screen::SoundLink>();
    pipe->counters = std::make_unique<dish::screen::ViewerCounters>();
    hdr10Active_.store(stream_.hdr10, std::memory_order_release);
    pipe->counters->hdr10Active.store(stream_.hdr10, std::memory_order_relaxed);

    screen::ScreenVideoDecoder::Callbacks decCbs;
    decCbs.context = &pipe->decCtx;
    decCbs.requestRecoveryWake = [](void* ctx) {
        const auto* c = static_cast<const MediaPipeline::DecoderWakeCtx*>(ctx);
        if (c != nullptr && c->control != nullptr) { c->control->sendRequestIdr(); }
    };
    pipe->decoder = std::make_unique<screen::ScreenVideoDecoder>(
        codecId, probed->backends, stream_.fps > 0 ? static_cast<std::uint32_t>(stream_.fps) : 60U,
        *pipe->decoderLink, *pipe->clock, *frameExchange_, decCbs, pipe->decoderWakeFd,
        stream_.hdr10, 2U * 1024U * 1024U, mediaPriority_);
    if (!pipe->decoder->start()) {
        qCWarning(lcMoon) << "failed to start moonlight video decoder";
        return;
    }

    const std::size_t ch = (stream_.audioChannels == 6 || stream_.audioChannels == 8)
                               ? static_cast<std::size_t>(stream_.audioChannels)
                               : dish::screen::kSoundChannels;
    pipe->audio = std::make_unique<screen::ScreenAudioOutput>(
        *pipe->soundLink, screen::ScreenAudioOutput::DeviceLostCallback{}, mediaPriority_,
        pipe->audioWakeFd, ch, screen::ScreenAudioOutput::EndpointLossPolicy::AlwaysRecover);
    (void)pipe->audio->start(false);

    MoonlightMediaReceiver::Config rxCfg;
    rxCfg.videoSockFd = rtpVideoFd_;
    rxCfg.audioSockFd = rtpAudioFd_;
    if (const auto vp = screen::makeMediaPeer(addrStr, static_cast<std::uint16_t>(videoPort_))) {
        rxCfg.videoPeer = *vp;
    }
    if (const auto ap = screen::makeMediaPeer(addrStr, static_cast<std::uint16_t>(audioPort_))) {
        rxCfg.audioPeer = *ap;
    }
    rxCfg.videoPingPayload = videoPingPayload_.toStdString();
    rxCfg.audioPingPayload = audioPingPayload_.toStdString();
    rxCfg.rikey = rikey_;
    rxCfg.rikeyId = rikeyId_;
    rxCfg.encryptVideo = (stream_.encryptionEnabled & moonproto::kEncVideo) != 0U;
    rxCfg.encryptAudio = (stream_.encryptionEnabled & moonproto::kEncAudio) != 0U;
    rxCfg.hdr10Flag = &hdr10Active_;

    MoonlightMediaReceiver::Callbacks rxCbs;
    rxCbs.context = &pipe->rxCtx;
    rxCbs.frameReady = [](void* ctx) {
        const auto* c = static_cast<const MediaPipeline::ReceiverWakeCtx*>(ctx);
        if (c != nullptr) { screen::signalWakeFd(c->decoderWakeFd); }
    };
    rxCbs.soundReady = [](void* ctx) {
        const auto* c = static_cast<const MediaPipeline::ReceiverWakeCtx*>(ctx);
        if (c != nullptr) { screen::signalWakeFd(c->audioWakeFd); }
    };
    rxCbs.sendFecStatus = [](void* ctx, const moonrtp::VideoFrameFecReport& r) {
        const auto* c = static_cast<const MediaPipeline::ReceiverWakeCtx*>(ctx);
        if (c != nullptr && c->control != nullptr) {
            c->control->sendFrameFecStatus(r.frameIndex, r.highestRcvdSeq, r.nextContiguousSeq,
                                           r.missingBeforeHighest, r.totalData, r.totalParity,
                                           r.receivedData, r.receivedParity, r.fecPct, r.blockIndex,
                                           r.blockCount);
        }
    };
    rxCbs.requestIdr = [](void* ctx) {
        const auto* c = static_cast<const MediaPipeline::ReceiverWakeCtx*>(ctx);
        if (c != nullptr && c->control != nullptr) { c->control->sendRequestIdr(); }
    };
    rxCbs.invalidateRefFrames = [](void* ctx, std::uint32_t lostFrame) {
        const auto* c = static_cast<const MediaPipeline::ReceiverWakeCtx*>(ctx);
        if (c != nullptr && c->control != nullptr) {
            c->control->sendInvalidateRefFrames(lostFrame, lostFrame);
        }
    };

    pipe->receiver = std::make_unique<MoonlightMediaReceiver>(
        rxCfg, *pipe->clock, *pipe->decoderLink, *pipe->soundLink, *pipe->counters, rxCbs,
        mediaPriority_);
    if (!pipe->receiver->start()) { return; }
    if (pipe->audio != nullptr) { pipe->audio->setLocalMuted(localAudioMuted_); }
    mediaPipeline_ = std::move(pipe);
}

void MoonlightSession::setLocalAudioMuted(bool muted) noexcept {
    localAudioMuted_ = muted;
    if (mediaPipeline_ != nullptr && mediaPipeline_->audio != nullptr) {
        mediaPipeline_->audio->setLocalMuted(muted);
    }
}

void MoonlightSession::stopMediaPipeline(bool clearExchange) {
    mediaPipeline_.reset();
    if (clearExchange && playMode_ && frameExchange_ != nullptr) { frameExchange_->clear(); }
}

void MoonlightSession::setRumbleHandler(RumbleHandler handler) {
    const std::lock_guard<thread::TrackedMutex> lock(handlersMtx_);
    handlersDraft_.rumble = std::move(handler);
    handlersBox_.publish(std::make_unique<const DirectHandlers>(handlersDraft_));
}

void MoonlightSession::setLedHandler(LedHandler handler) {
    const std::lock_guard<thread::TrackedMutex> lock(handlersMtx_);
    handlersDraft_.led = std::move(handler);
    handlersBox_.publish(std::make_unique<const DirectHandlers>(handlersDraft_));
}

void MoonlightSession::setTriggerEffectsHandler(TriggerEffectsHandler handler) {
    const std::lock_guard<thread::TrackedMutex> lock(handlersMtx_);
    handlersDraft_.triggerEffects = std::move(handler);
    handlersBox_.publish(std::make_unique<const DirectHandlers>(handlersDraft_));
}

void MoonlightSession::setPlayerLedsHandler(PlayerLedsHandler handler) {
    const std::lock_guard<thread::TrackedMutex> lock(handlersMtx_);
    handlersDraft_.playerLeds = std::move(handler);
    handlersBox_.publish(std::make_unique<const DirectHandlers>(handlersDraft_));
}

void MoonlightSession::ensureRtpPings() {
    const std::string addrStr = host_.address.toStdString();
    in_addr v4{};
    const int family = ::inet_pton(AF_INET, addrStr.c_str(), &v4) == 1 ? AF_INET : AF_INET6;
    const auto makeSocket = [family](int port) -> int {
        if (port <= 0) { return -1; }
        const int fd = ::socket(family, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_UDP);
        if (fd >= 0) { screen::tuneMediaSocket(fd, family); }
        return fd;
    };
    if (rtpVideoFd_ < 0) { rtpVideoFd_ = makeSocket(videoPort_); }
    if (rtpAudioFd_ < 0) { rtpAudioFd_ = makeSocket(audioPort_); }
    if (rtpVideoFd_ < 0 && rtpAudioFd_ < 0) { return; }
    if (control_) { control_->setDiscardSockets(rtpVideoFd_, rtpAudioFd_); }
    sendRtpPings();
    if (!rtpPingTimer_->isActive()) { rtpPingTimer_->start(); }
}

void MoonlightSession::sendRtpPings() {
    std::uint8_t ping[moonwire::kRtpPingSize];
    const std::string addrStr = host_.address.toStdString();
    sockaddr_storage ss{};
    socklen_t ssLen = 0;
    in_addr v4{};
    in6_addr v6{};
    const bool isV4 = ::inet_pton(AF_INET, addrStr.c_str(), &v4) == 1;
    const bool isV6 = !isV4 && ::inet_pton(AF_INET6, addrStr.c_str(), &v6) == 1;
    if (!isV4 && !isV6) { return; }

    const auto punch = [&](int fd, int port, const QByteArray& payload) {
        if (fd < 0 || port <= 0) { return; }
        if (isV4) {
            auto* a4 = reinterpret_cast<sockaddr_in*>(&ss);
            std::memset(a4, 0, sizeof(*a4));
            a4->sin_family = AF_INET;
            a4->sin_addr = v4;
            a4->sin_port = htons(static_cast<std::uint16_t>(port));
            ssLen = sizeof(*a4);
        } else {
            auto* a6 = reinterpret_cast<sockaddr_in6*>(&ss);
            std::memset(a6, 0, sizeof(*a6));
            a6->sin6_family = AF_INET6;
            a6->sin6_addr = v6;
            a6->sin6_port = htons(static_cast<std::uint16_t>(port));
            ssLen = sizeof(*a6);
        }
        // The SETUP-provided payload identifies our session to the host; the
        // legacy 4-byte "PING" is the fallback when none was supplied.
        const std::size_t len = moonwire::encodeRtpPing(
            ping, payload.constData(), static_cast<std::size_t>(payload.size()), rtpPingSequence_);
        static_cast<void>(::sendto(fd, ping, len, MSG_NOSIGNAL | MSG_DONTWAIT,
                                   reinterpret_cast<const sockaddr*>(&ss), ssLen));
    };
    punch(rtpVideoFd_, videoPort_, videoPingPayload_);
    punch(rtpAudioFd_, audioPort_, audioPingPayload_);
    ++rtpPingSequence_;
}

void MoonlightSession::teardown() {
    // A launch that never reached Streaming left the host holding an app on our
    // behalf. Hand it back, or every later attempt is refused by our own
    // leftovers. A link that drops after going live is left alone: the host
    // will let us resume it, and closing somebody's game out from under them is
    // worse than the tidying is worth.
    if (moonlight::shouldHandBackApp(launched_, wentLive_, handBackOnTeardown_)) {
        cancelStrandedApp();
    }
    launched_ = false;
    wentLive_ = false;
    reconfiguring_ = false;
    // Stop control stream strictly BEFORE tearing down mediaPipeline_ so
    // MoonlightRx has joined before any shared pipeline state is destroyed.
    if (control_) {
        control_->stop(false);
        control_->setDiscardSockets(-1, -1);
    }
    stopMediaPipeline();
    frameExchange_ = nullptr;
    playMode_ = false;
    if (rtsp_) { rtsp_->close(); }
    if (rtpPingTimer_ != nullptr) { rtpPingTimer_->stop(); }
    if (rtpVideoFd_ >= 0) {
        ::close(rtpVideoFd_);
        rtpVideoFd_ = -1;
    }
    if (rtpAudioFd_ >= 0) {
        ::close(rtpAudioFd_);
        rtpAudioFd_ = -1;
    }
    audioPingPayload_.clear();
    videoPingPayload_.clear();
    audioPort_ = 0;
    videoPort_ = 0;
    controlPort_ = 0;
    controlConnectData_ = 0;
    rtspSessionId_.clear();
    rtpPingSequence_ = 0;
    sodium_memzero(rikey_.data(), rikey_.size());
    rikeyReady_ = false;
    // A new session is a new set of subscriptions: the host has forgotten the
    // old ones, so resuming them would stream to nobody.
    motionGate_.clearAll();
    rumbleMix_.fill(moonlight::RumbleMix{});
}

void MoonlightSession::cancelStrandedApp() {
    qCInfo(lcMoon) << "handing back the app" << host_.address << "started for us";
    http_->getTls(host_.address, host_.httpsPort, QStringLiteral("/cancel"), QUrlQuery(),
                  host_.serverCertPem,
                  [address = host_.address](int status, const QByteArray& body) {
                      const auto refusal = moonxml::parseStatus(body.toStdString());
                      qCInfo(lcMoon) << "cancel on" << address << "HTTP" << status << "host"
                                     << hostSays(refusal);
                  });
}

void MoonlightSession::sendControllerState(std::uint8_t controllerNumber,
                                           std::uint16_t internalButtons, std::uint8_t lt,
                                           std::uint8_t rt, std::int16_t lx, std::int16_t ly,
                                           std::int16_t rx, std::int16_t ry) {
    if (controllerNumber >= moonlight::kMaxPads) { return; }
    lastReport_[controllerNumber] = LastReport{internalButtons, lt, rt, lx, ly, rx, ry};
    const bool clickHeld =
        (clickMask_.load(std::memory_order_relaxed) & (1U << controllerNumber)) != 0;
    control_->sendControllerMulti(controllerNumber, activeMask_.load(std::memory_order_relaxed),
                                  moonmap::toMoonlightButtons(internalButtons) |
                                      moonmap::touchpadClick(clickHeld),
                                  lt, rt, lx, ly, rx, ry);
}

// SDL input thread. The pad's last frame, at rest before it has sent one, with the click as it
// now is.
void MoonlightSession::replayWithClick(std::uint8_t controllerNumber, bool clickHeld) {
    const LastReport& last = lastReport_[controllerNumber];
    control_->sendControllerMulti(controllerNumber, activeMask_.load(std::memory_order_relaxed),
                                  moonmap::toMoonlightButtons(last.internalButtons) |
                                      moonmap::touchpadClick(clickHeld),
                                  last.lt, last.rt, last.lx, last.ly, last.rx, last.ry);
}

std::optional<bool> MoonlightSession::flipClick(std::uint8_t controllerNumber, bool clickHeld) {
    const auto bit = static_cast<std::uint16_t>(1U << controllerNumber);
    const std::uint16_t before = clickHeld ? clickMask_.fetch_or(bit, std::memory_order_relaxed)
                                           : clickMask_.fetch_and(static_cast<std::uint16_t>(~bit),
                                                                  std::memory_order_relaxed);
    if (((before & bit) != 0) == clickHeld) { return std::nullopt; }
    return clickHeld;
}

bool MoonlightSession::sendMotion(std::uint8_t controllerNumber, std::uint8_t motionType, float x,
                                  float y, float z) {
    // Steady clock, not wall clock: a system time change must not open the gate
    // for a second or wedge it shut for an hour.
    const auto nowUs = std::chrono::duration_cast<std::chrono::microseconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
    const bool switchedOff =
        (motionOffMask_.load(std::memory_order_relaxed) & (1U << controllerNumber)) != 0;
    if (switchedOff) { return false; }
    if (!motionGate_.shouldSend(controllerNumber, motionType, nowUs)) { return false; }
    control_->sendControllerMotion(controllerNumber, motionType, x, y, z);
    return true;
}

void MoonlightSession::setMotionAllowed(std::uint8_t controllerNumber, bool allowed) {
    const std::uint32_t bit = 1U << bits::u32(controllerNumber);
    const std::uint32_t off = bits::u32(motionOffMask_.load(std::memory_order_relaxed));
    motionOffMask_.store(bits::low16(allowed ? (off & ~bit) : (off | bit)),
                         std::memory_order_relaxed);
}

void MoonlightSession::sendBattery(std::uint8_t controllerNumber, std::uint8_t state,
                                   std::uint8_t percentage) {
    control_->sendControllerBattery(controllerNumber, state, percentage);
}

void MoonlightSession::sendTouchFrame(std::uint8_t controllerNumber,
                                      const moonlight::TouchFinger& finger0,
                                      const moonlight::TouchFinger& finger1, bool buttonPressed) {
    if (controllerNumber >= moonlight::kMaxPads) { return; }
    const std::uint32_t resetGen = touchResetGen_[controllerNumber].load(std::memory_order_acquire);
    if (resetGen != lastTouchResetGen_[controllerNumber]) {
        touchDiffer_[controllerNumber].reset();
        lastTouchResetGen_[controllerNumber] = resetGen;
    }
    const bool reaches = !bits::anySet(bits::u32(touchOffMask_.load(std::memory_order_relaxed)),
                                       1U << bits::u32(controllerNumber));
    const moonlight::TouchFinger nothing;
    const moonlight::MoonlightTouchDiffer::TouchBatch batch =
        reaches ? touchDiffer_[controllerNumber].diffBatch(finger0, finger1)
                : touchDiffer_[controllerNumber].diffBatch(nothing, nothing);
    // A pad whose touches do not reach the host clicks nothing on it either.
    const std::optional<bool> clickEdge = flipClick(controllerNumber, buttonPressed && reaches);
    // The click first: it is a button in the pad frame, which the host reads before the finger
    // that made it.
    if (clickEdge.has_value()) { replayWithClick(controllerNumber, *clickEdge); }
    for (std::size_t i = 0; i < batch.count; ++i) {
        const auto& event = batch.events[i];
        control_->sendControllerTouch(controllerNumber, event.eventType, event.pointerId, event.x,
                                      event.y, event.pressure);
    }
}

void MoonlightSession::setTouchReaches(std::uint8_t controllerNumber, bool reaches) {
    if (controllerNumber >= moonlight::kMaxPads) { return; }
    const std::uint32_t bit = 1U << bits::u32(controllerNumber);
    const std::uint32_t off = bits::u32(touchOffMask_.load(std::memory_order_relaxed));
    touchOffMask_.store(bits::low16(reaches ? (off & ~bit) : (off | bit)),
                        std::memory_order_relaxed);
}

// The pad the host builds next under this number holds no contact and no click.
void MoonlightSession::forgetTouchFrame(std::uint8_t controllerNumber) {
    if (controllerNumber >= moonlight::kMaxPads) { return; }
    flipClick(controllerNumber, false);
    touchResetGen_[controllerNumber].fetch_add(1, std::memory_order_release);
}

void MoonlightSession::onHostEvent(const moonwire::HostEvent& event) {
    if (auto next = handlersBox_.take()) { rxHandlers_ = std::move(next); }
    switch (event.type) {
    case moonwire::HostEventType::Rumble:
    case moonwire::HostEventType::RumbleTriggers: {
        if (event.controllerNumber >= moonlight::kMaxPads) { break; }
        // The two streams both land on the pad's two motors, because no pad this
        // client can Direct-claim has impulse-trigger motors: xpad binds an Xbox
        // pad as evdev-only and publishes no hidraw node for it. Mixing per
        // motor by maximum is what stops a trigger update cancelling a body
        // rumble that is still running. See core/moonlight/MoonlightTriggerRumble.h.
        auto& mix = rumbleMix_[event.controllerNumber];
        mix = event.type == moonwire::HostEventType::RumbleTriggers
                  ? moonlight::withTriggerRumble(mix, event.rumbleLow, event.rumbleHigh)
                  : moonlight::withBodyRumble(mix, event.rumbleLow, event.rumbleHigh);
        const auto mixed = moonlight::mixRumble(mix);
        if (rxHandlers_->rumble) {
            rxHandlers_->rumble(static_cast<std::uint8_t>(event.controllerNumber), mixed.strong,
                                mixed.weak);
        }
        break;
    }
    case moonwire::HostEventType::RgbLed:
        if (event.controllerNumber >= moonlight::kMaxPads) { break; }
        if (rxHandlers_->led) {
            rxHandlers_->led(static_cast<std::uint8_t>(event.controllerNumber), event.red,
                             event.green, event.blue);
        }
        break;
    case moonwire::HostEventType::AdaptiveTriggers:
        if (event.controllerNumber >= moonlight::kMaxPads) { break; }
        if (rxHandlers_->triggerEffects) {
            rxHandlers_->triggerEffects(static_cast<std::uint8_t>(event.controllerNumber),
                                        event.triggerLeft, event.triggerRight);
        }
        break;
    case moonwire::HostEventType::PlayerLeds:
        if (event.controllerNumber >= moonlight::kMaxPads) { break; }
        if (rxHandlers_->playerLeds) {
            rxHandlers_->playerLeds(static_cast<std::uint8_t>(event.controllerNumber),
                                    event.playerLedMask);
        }
        break;
    case moonwire::HostEventType::HdrMode:
        // Store mastering metadata BEFORE release-publishing hdr10Active_ so
        // acquire readers always observe a consistent metadata snapshot.
        if (event.hdrEnabled) {
            hdrMaxLuminance_.store(event.hdrMeta.maxDisplayLuminance, std::memory_order_relaxed);
            hdrMinLuminance_.store(event.hdrMeta.minDisplayLuminance, std::memory_order_relaxed);
            hdrMaxCll_.store(event.hdrMeta.maxContentLightLevel, std::memory_order_relaxed);
            hdrMaxFall_.store(event.hdrMeta.maxFrameAverageLightLevel, std::memory_order_relaxed);
        }
        hdr10Active_.store(event.hdrEnabled, std::memory_order_release);
        emit hdrModeChanged(event.hdrEnabled);
        break;
    case moonwire::HostEventType::MotionRequest:
        // Per (pad, type) and at the requested rate; 0 stops that one stream.
        motionGate_.onMotionRequest(event.controllerNumber, event.motionRateHz, event.motionType);
        break;
    case moonwire::HostEventType::Termination:
        emit hostTerminated();
        break;
    case moonwire::HostEventType::Unknown:
        break;
    }
}

} // namespace dish::source::moon
