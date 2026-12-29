// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Dish contributors.

#include "source/diagnostics/DiagnosticsBundleJson.h"

#include "core/controllerdb/Vocabulary.h"
#include "core/diagnostics/HostIdentity.h"
#include "core/diagnostics/MailHandoff.h"
#include "core/model/Protocol.h"
#include "source/system/DiagnosticsHandoff.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1Char>
#include <QString>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr int kBundleVersion = 1;
constexpr int kWordDigits = 4;
constexpr int kLongDigits = 8;
constexpr int kByteDigits = 2;

QString qtText(std::string_view sv) {
    return QString::fromUtf8(sv.data(), static_cast<qsizetype>(sv.size()));
}

QJsonValue orNullText(const std::string& text) {
    return text.empty() ? QJsonValue(QJsonValue::Null) : QJsonValue(qtText(text));
}

QJsonValue orNullOpt(const std::optional<std::string>& text) {
    return text.has_value() ? QJsonValue(qtText(*text)) : QJsonValue(QJsonValue::Null);
}

QJsonValue orNullInt(const std::optional<int>& value) {
    return value.has_value() ? QJsonValue(*value) : QJsonValue(QJsonValue::Null);
}

QJsonValue orNullBool(const std::optional<bool>& value) {
    return value.has_value() ? QJsonValue(*value) : QJsonValue(QJsonValue::Null);
}

QJsonValue roundedMs(double value) {
    if (!std::isfinite(value)) { return QJsonValue::Null; }
    return std::round(value * 1000.0) / 1000.0;
}

QString hexText(std::uint64_t value, int digits) {
    return QString::number(static_cast<qulonglong>(value), 16)
        .rightJustified(digits, QLatin1Char('0'));
}

bool isWordByte(char ch) {
    const auto byte = static_cast<unsigned char>(ch);
    return std::isalnum(byte) != 0 || byte >= 0x80U;
}

bool isDigit(char ch) { return ch >= '0' && ch <= '9'; }

bool standsAlone(std::string_view text, std::size_t at, std::size_t end, std::string_view name) {
    const bool startsWithAWord = isWordByte(name.front());
    const bool endsWithAWord = isWordByte(name.back());
    const bool wordBefore = at > 0 && isWordByte(text[at - 1]);
    const bool numberBefore =
        at > 1 && text[at - 1] == '.' && isDigit(text[at - 2]) && isDigit(name.front());
    const bool wordAfter = end < text.size() && isWordByte(text[end]);
    const bool numberAfter =
        end + 1 < text.size() && text[end] == '.' && isDigit(text[end + 1]) && isDigit(name.back());
    return (!startsWithAWord || (!wordBefore && !numberBefore)) &&
           (!endsWithAWord || (!wordAfter && !numberAfter));
}

class HostAliases {
  public:
    HostAliases(const std::vector<std::string>& labels, const std::vector<std::string>& addresses)
        : listed_(std::max(labels.size(), addresses.size())) {
        addNames(labels);
        addNames(addresses);
        std::stable_sort(names_.begin(), names_.end(), [](const Name& a, const Name& b) {
            return a.text.size() > b.text.size();
        });
    }

    std::string aliasFor(const std::string& name) {
        const auto listed = std::find_if(names_.begin(), names_.end(),
                                         [&name](const Name& n) { return n.text == name; });
        if (listed != names_.end()) { return dish::composer::hostAlias(listed->host); }
        const auto seen = std::find(unlisted_.begin(), unlisted_.end(), name);
        const auto offset = static_cast<std::size_t>(std::distance(unlisted_.begin(), seen));
        if (seen == unlisted_.end()) { unlisted_.push_back(name); }
        return dish::composer::hostAlias(listed_ + offset);
    }

    std::string scrubbed(std::string_view text) const {
        std::string out;
        std::size_t at = 0;
        while (at < text.size()) {
            const Name* found = nameAt(text, at);
            if (found == nullptr) {
                out.push_back(text[at]);
                ++at;
                continue;
            }
            out += dish::composer::hostAlias(found->host);
            at += found->text.size();
        }
        return out;
    }

  private:
    struct Name {
        std::string text;
        std::size_t host = 0;
    };

    void addNames(const std::vector<std::string>& texts) {
        for (std::size_t host = 0; host < texts.size(); ++host) {
            if (!texts[host].empty()) { names_.push_back(Name{texts[host], host}); }
        }
    }

    const Name* nameAt(std::string_view text, std::size_t at) const {
        for (const Name& name : names_) {
            const std::size_t end = at + name.text.size();
            if (text.compare(at, name.text.size(), name.text) == 0 &&
                standsAlone(text, at, end, name.text)) {
                return &name;
            }
        }
        return nullptr;
    }

    std::size_t listed_ = 0;
    std::vector<Name> names_;
    std::vector<std::string> unlisted_;
};

QJsonValue scrubbedJson(const QJsonValue& value, const HostAliases& aliases) {
    if (value.isString()) { return qtText(aliases.scrubbed(value.toString().toStdString())); }
    if (value.isArray()) {
        QJsonArray out;
        const QJsonArray arr = value.toArray();
        for (const QJsonValue item : arr) { out.append(scrubbedJson(item, aliases)); }
        return out;
    }
    if (value.isObject()) {
        QJsonObject out;
        const QJsonObject obj = value.toObject();
        for (auto it = obj.begin(); it != obj.end(); ++it) {
            out.insert(qtText(aliases.scrubbed(it.key().toStdString())),
                       scrubbedJson(it.value(), aliases));
        }
        return out;
    }
    return value;
}

QJsonObject appJson(const dish::composer::BundleFacts& facts) {
    return {{QStringLiteral("name"), qtText(dish::diagnostics::kAppName)},
            {QStringLiteral("version"), qtText(facts.appVersion)},
            {QStringLiteral("build"), qtText(dish::diagnostics::buildCodeOf(facts.appVersion))},
            {QStringLiteral("flavor"), qtText(facts.flavor)}};
}

QJsonValue batteryJson(const std::optional<dish::diagnostics::BatteryFacts>& battery) {
    if (!battery.has_value()) { return QJsonValue::Null; }
    return QJsonObject{{QStringLiteral("level"), orNullInt(battery->level)},
                       {QStringLiteral("charging"), battery->charging}};
}

QJsonObject deviceJson(const dish::composer::BundleFacts& facts) {
    return {
        {QStringLiteral("model"), qtText(facts.model)},
        {QStringLiteral("os"), qtText(facts.os)},
        {QStringLiteral("arch"), qtText(facts.arch)},
        {QStringLiteral("battery"), batteryJson(facts.power.battery)},
        {QStringLiteral("thermal"),
         facts.thermal.has_value()
             ? QJsonValue(qtText(dish::diagnostics::thermalStateToken(*facts.thermal)))
             : QJsonValue::Null},
        {QStringLiteral("powerSave"), orNullBool(facts.power.powerSave)},
        {QStringLiteral("wifi"), QJsonValue::Null},
        {QStringLiteral("usbHost"), orNullBool(facts.usbHost)},
    };
}

QJsonObject reportJson(const dish::composer::BundleReport& report) {
    return {{QStringLiteral("category"), qtText(report.category)},
            {QStringLiteral("text"), qtText(report.text)},
            {QStringLiteral("controller"), orNullOpt(report.controller)}};
}

QJsonObject controllerDbJson(const dish::composer::BundleControllerDb& db) {
    return {
        {QStringLiteral("bundledVersion"), db.bundledVersion},
        {QStringLiteral("activeVersion"), db.activeVersion},
        {QStringLiteral("source"), qtText(db.source)},
        {QStringLiteral("lastCheckAt"), db.lastCheckAtMs > 0
                                            ? QJsonValue(dish::source::isoUtc(db.lastCheckAtMs))
                                            : QJsonValue::Null},
        {QStringLiteral("lastCheckResult"), orNullText(db.lastCheckResult)},
    };
}

QJsonValue endpointsJson(const dish::composer::BundleHardware& hw) {
    if (!hw.endpointsRead) { return QJsonValue::Null; }
    const auto ep = [](const std::optional<std::uint8_t>& addr) -> QJsonValue {
        return addr.has_value() ? QJsonValue(qtText(dish::diagnostics::hexByteText(*addr)))
                                : QJsonValue::Null;
    };
    return QJsonObject{{QStringLiteral("in"), ep(hw.endpointIn)},
                       {QStringLiteral("out"), ep(hw.endpointOut)}};
}

QJsonObject hardwareJson(const dish::composer::BundleHardware& hw) {
    return {
        {QStringLiteral("vid"), qtText(dish::controllerdb::hexWordText(hw.vendorId))},
        {QStringLiteral("pid"), qtText(dish::controllerdb::hexWordText(hw.productId))},
        {QStringLiteral("bcdDevice"),
         hw.bcdDevice.has_value() ? QJsonValue(qtText(dish::diagnostics::bcdText(*hw.bcdDevice)))
                                  : QJsonValue::Null},
        {QStringLiteral("product"), orNullText(hw.product)},
        {QStringLiteral("manufacturer"), orNullText(hw.manufacturer)},
        {QStringLiteral("interfaces"),
         hw.interfaces.has_value() ? QJsonValue(dish::diagnostics::interfacesJson(*hw.interfaces))
                                   : QJsonValue::Null},
        {QStringLiteral("endpoints"), endpointsJson(hw)},
        {QStringLiteral("descriptorSha256"), orNullOpt(hw.descriptorSha256)},
        {QStringLiteral("firmware"), QJsonValue::Null},
    };
}

QJsonValue lastWriteJson(const std::optional<dish::diagnostics::WriteVerdict>& verdict) {
    if (!verdict.has_value()) { return QJsonValue::Null; }
    return QJsonObject{
        {QStringLiteral("route"), qtText(dish::diagnostics::writeRouteToken(verdict->route))},
        {QStringLiteral("reportId"), qtText(dish::diagnostics::reportIdText(verdict->reportId))},
        {QStringLiteral("ok"), verdict->ok},
        {QStringLiteral("err"), orNullText(dish::diagnostics::osErrorName(verdict->osError))},
        {QStringLiteral("atMs"), static_cast<qint64>(verdict->atMs)},
    };
}

QJsonArray outcomesJson(const dish::diagnostics::OutcomeLog& outcomes) {
    QJsonArray out;
    for (const dish::diagnostics::TestOutcome& o : outcomes) {
        out.append(QJsonObject{{QStringLiteral("test"), qtText(o.test)},
                               {QStringLiteral("result"), qtText(o.result)},
                               {QStringLiteral("atMs"), static_cast<qint64>(o.atMs)}});
    }
    return out;
}

QJsonValue inputJson(const std::optional<dish::composer::BundleInput>& input) {
    if (!input.has_value()) { return QJsonValue::Null; }
    QJsonValue last(QJsonValue::Null);
    if (input->last.has_value()) {
        const auto& s = *input->last;
        last = QJsonObject{{QStringLiteral("buttons"), hexText(s.buttons, kWordDigits)},
                           {QStringLiteral("lx"), static_cast<int>(s.lx)},
                           {QStringLiteral("ly"), static_cast<int>(s.ly)},
                           {QStringLiteral("rx"), static_cast<int>(s.rx)},
                           {QStringLiteral("ry"), static_cast<int>(s.ry)},
                           {QStringLiteral("lt"), static_cast<int>(s.lt)},
                           {QStringLiteral("rt"), static_cast<int>(s.rt)},
                           {QStringLiteral("ext"), hexText(s.ext, kLongDigits)}};
    }
    return QJsonObject{{QStringLiteral("frames"), static_cast<qint64>(input->frames)},
                       {QStringLiteral("rateHz"), input->rateHz},
                       {QStringLiteral("last"), last}};
}

using LastValue = QJsonObject (*)(std::uint64_t packed);

QJsonObject rumbleLast(std::uint64_t packed) {
    return {{QStringLiteral("strong"), static_cast<int>(dish::diagnostics::rumbleStrongOf(packed))},
            {QStringLiteral("weak"), static_cast<int>(dish::diagnostics::rumbleWeakOf(packed))}};
}

QJsonObject rgbLast(std::uint64_t packed) {
    return {{QStringLiteral("r"), static_cast<int>(dish::diagnostics::rgbRedOf(packed))},
            {QStringLiteral("g"), static_cast<int>(dish::diagnostics::rgbGreenOf(packed))},
            {QStringLiteral("b"), static_cast<int>(dish::diagnostics::rgbBlueOf(packed))}};
}

QJsonObject maskLast(std::uint64_t packed) {
    return {{QStringLiteral("mask"), hexText(packed, kByteDigits)}};
}

QJsonObject stateLast(std::uint64_t packed) {
    return {{QStringLiteral("state"), static_cast<qint64>(packed)}};
}

QJsonObject whenOnlyLast(std::uint64_t /*packed*/) { return {}; }

QJsonObject laneJson(const dish::composer::BundleLane& lane, LastValue lastValue) {
    QJsonValue last(QJsonValue::Null);
    if (lane.sample.lastAtMs > 0) {
        QJsonObject obj = lastValue(lane.sample.last);
        obj.insert(QStringLiteral("atMs"), static_cast<qint64>(lane.sample.lastAtMs));
        last = obj;
    }
    return {{QStringLiteral("count"), static_cast<qint64>(lane.sample.count)},
            {QStringLiteral("target"), qtText(lane.target)},
            {QStringLiteral("last"), last}};
}

QJsonValue voiceJson(const std::optional<dish::composer::BundleVoice>& voice) {
    if (!voice.has_value()) { return QJsonValue::Null; }
    const bool open = voice->state == dish::diagnostics::VoiceState::Open;
    return QJsonObject{
        {QStringLiteral("voice"), qtText(dish::diagnostics::voiceStateToken(voice->state))},
        {QStringLiteral("device"),
         open && voice->onPad ? QJsonValue(QStringLiteral("pad")) : QJsonValue::Null},
        {QStringLiteral("frames"), QJsonValue::Null},
    };
}

QJsonValue outputJson(const dish::composer::BundleController& c) {
    if (!c.output.has_value()) { return QJsonValue::Null; }
    const auto& output = *c.output;
    QJsonObject rumble = laneJson(output.rumble, &rumbleLast);
    rumble.insert(QStringLiteral("lastWrite"), lastWriteJson(c.lastWrite));
    return QJsonObject{
        {QStringLiteral("rumble"), rumble},
        {QStringLiteral("triggerRumble"), QJsonValue::Null},
        {QStringLiteral("lightbar"), laneJson(output.lightbar, &rgbLast)},
        {QStringLiteral("playerLeds"), laneJson(output.playerLeds, &maskLast)},
        {QStringLiteral("triggerEffects"), laneJson(output.triggerEffects, &whenOnlyLast)},
        {QStringLiteral("micLed"), laneJson(output.micLed, &stateLast)},
        {QStringLiteral("speaker"), voiceJson(output.speaker)},
        {QStringLiteral("haptics"), voiceJson(output.haptics)},
    };
}

QJsonValue parseRawObjectOrNull(const std::optional<std::string>& rawJson) {
    if (!rawJson.has_value()) { return QJsonValue::Null; }
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(*rawJson));
    return doc.isObject() ? QJsonValue(doc.object()) : QJsonValue::Null;
}

QJsonObject controllerJson(const dish::composer::BundleController& c) {
    QJsonArray mismatches;
    for (const std::string& m : c.expectMismatch) { mismatches.append(qtText(m)); }
    QJsonValue bt(QJsonValue::Null);
    if (c.bluetooth.has_value()) {
        bt = QJsonObject{
            {QStringLiteral("profile"), qtText(c.bluetooth->profile)},
            {QStringLiteral("transportLayer"), orNullText(c.bluetooth->transportLayer)}};
    }
    return {
        {QStringLiteral("record"), orNullOpt(c.record)},
        {QStringLiteral("verification"), orNullOpt(c.verification)},
        {QStringLiteral("transport"), qtText(c.transport)},
        {QStringLiteral("path"), qtText(c.path)},
        {QStringLiteral("hardware"), hardwareJson(c.hardware)},
        {QStringLiteral("expectMismatch"), mismatches},
        {QStringLiteral("lastFeedback"), QJsonValue::Null},
        {QStringLiteral("lastWrite"), lastWriteJson(c.lastWrite)},
        {QStringLiteral("outcomes"), outcomesJson(c.outcomes)},
        {QStringLiteral("capture"), parseRawObjectOrNull(c.capture)},
        {QStringLiteral("input"), inputJson(c.input)},
        {QStringLiteral("output"), outputJson(c)},
        {QStringLiteral("bluetooth"), bt},
    };
}

template <typename Kind, std::size_t N>
QJsonObject wireCountsJson(const std::array<dish::diagnostics::WireKindRow<Kind>, N>& rows,
                           const std::array<std::uint64_t, N>& counts) {
    QJsonObject out;
    for (std::size_t i = 0; i < N; ++i) {
        out.insert(qtText(rows[i].token), static_cast<qint64>(counts[i]));
    }
    return out;
}

QJsonValue sessionJson(const std::optional<dish::composer::BundleSession>& session) {
    if (!session.has_value()) { return QJsonValue::Null; }
    QJsonArray rows;
    for (const auto& slot : session->controllerSlots) {
        rows.append(QJsonObject{{QStringLiteral("index"), orNullInt(slot.index)},
                                {QStringLiteral("record"), orNullOpt(slot.record)},
                                {QStringLiteral("requestedType"), orNullOpt(slot.requestedType)},
                                {QStringLiteral("appliedType"), orNullOpt(slot.appliedType)},
                                {QStringLiteral("backend"), orNullOpt(slot.backend)},
                                {QStringLiteral("result"), orNullOpt(slot.result)},
                                {QStringLiteral("touchpadMode"), orNullOpt(slot.touchpadMode)}});
    }
    QJsonValue ack(QJsonValue::Null);
    if (session->ack.has_value()) {
        ack = QJsonObject{
            {QStringLiteral("backendAvailable"), session->ack->backendAvailable},
            {QStringLiteral("activeControllers"), session->ack->activeControllers},
            {QStringLiteral("epoch"), session->ack->epoch},
            {QStringLiteral("activeBitmap"), hexText(session->ack->activeBitmap, kWordDigits)}};
    }
    QJsonValue rtt(QJsonValue::Null);
    if (session->rtt.has_value()) {
        rtt = QJsonObject{{QStringLiteral("p50Ms"), roundedMs(session->rtt->p50Ms)},
                          {QStringLiteral("p99Ms"), roundedMs(session->rtt->p99Ms)},
                          {QStringLiteral("samples"), session->rtt->samples}};
    }
    return QJsonObject{
        {QStringLiteral("slots"), rows},
        {QStringLiteral("ack"), ack},
        {QStringLiteral("rtt"), rtt},
        {QStringLiteral("sent"),
         session->wire.has_value()
             ? QJsonValue(wireCountsJson(dish::diagnostics::kSentKinds, session->wire->sent))
             : QJsonValue::Null},
        {QStringLiteral("received"),
         session->wire.has_value() ? QJsonValue(wireCountsJson(dish::diagnostics::kReceivedKinds,
                                                               session->wire->received))
                                   : QJsonValue::Null},
    };
}

QJsonObject capabilitiesJson(const dish::composer::BundleCapabilities& caps) {
    QJsonArray backends;
    for (const auto& b : caps.backends) {
        backends.append(QJsonObject{{QStringLiteral("id"), qtText(b.id)},
                                    {QStringLiteral("supported"), b.supported},
                                    {QStringLiteral("available"), b.available},
                                    {QStringLiteral("audio"), b.audio}});
    }
    QJsonValue audio(QJsonValue::Null);
    if (caps.controllerAudio.has_value()) {
        audio = QJsonObject{{QStringLiteral("enabled"), caps.controllerAudio->enabled},
                            {QStringLiteral("mic"), caps.controllerAudio->mic},
                            {QStringLiteral("speaker"), caps.controllerAudio->speaker},
                            {QStringLiteral("hapticAudio"), caps.controllerAudio->hapticAudio}};
    }
    return {
        {QStringLiteral("format"), qtText(dish::diagnostics::kCapabilitiesSnapshotFormat)},
        {QStringLiteral("serverVersion"), orNullText(caps.serverVersion)},
        {QStringLiteral("protocol"), QJsonArray{dish::proto::kProtocolVersionMin, caps.protocol}},
        {QStringLiteral("backends"), backends},
        {QStringLiteral("controllerAudio"), audio},
        {QStringLiteral("catalogVersion"), orNullInt(caps.catalogVersion)},
    };
}

QJsonValue snapshotJson(const dish::composer::BundleHost& host, const HostAliases& aliases) {
    if (host.moonlight.has_value()) {
        return QJsonObject{
            {QStringLiteral("format"), qtText(dish::diagnostics::kMoonlightSnapshotFormat)},
            {QStringLiteral("appVersion"), orNullOpt(host.moonlight->appVersion)},
            {QStringLiteral("state"), orNullOpt(host.moonlight->state)},
            {QStringLiteral("pairStatus"), orNullInt(host.moonlight->pairStatus)}};
    }
    if (host.hostSnapshot.has_value()) {
        const QJsonValue parsed = parseRawObjectOrNull(host.hostSnapshot);
        if (!parsed.isNull()) { return scrubbedJson(parsed, aliases); }
    }
    if (host.capabilities.has_value()) { return capabilitiesJson(*host.capabilities); }
    return QJsonValue::Null;
}

QJsonObject hostJson(const dish::composer::BundleHost& host, std::size_t index,
                     const HostAliases& aliases) {
    QJsonValue version(QJsonValue::Null);
    if (host.version.has_value()) {
        version = qtText(*host.version);
    } else if (host.capabilities.has_value()) {
        version = orNullText(host.capabilities->serverVersion);
    }
    QJsonValue grants(QJsonValue::Null);
    if (host.grantsKnown) {
        grants = QJsonObject{{QStringLiteral("mic"), host.mic},
                             {QStringLiteral("speaker"), host.speaker},
                             {QStringLiteral("hapticAudio"), host.hapticAudio}};
    }
    const auto error = dish::diagnostics::snapshotErrorToken(host.snapshotError);
    return {
        {QStringLiteral("alias"), qtText(dish::composer::hostAlias(index))},
        {QStringLiteral("kind"), qtText(host.kind)},
        {QStringLiteral("version"), version},
        {QStringLiteral("protocol"),
         host.protocol > 0 ? QJsonValue(host.protocol) : QJsonValue::Null},
        {QStringLiteral("link"), qtText(host.link)},
        {QStringLiteral("grants"), grants},
        {QStringLiteral("session"), sessionJson(host.session)},
        {QStringLiteral("snapshot"), snapshotJson(host, aliases)},
        {QStringLiteral("snapshotError"),
         error.has_value() ? QJsonValue(qtText(*error)) : QJsonValue::Null},
    };
}

std::string logMessage(const dish::composer::BundleLogEvent& event, HostAliases& aliases) {
    std::string message =
        event.subjectIsHost ? aliases.aliasFor(event.subject) : aliases.scrubbed(event.subject);
    for (const std::string& detail : event.details) {
        if (detail.empty()) { continue; }
        message += ' ';
        message += aliases.scrubbed(detail);
    }
    if (!event.host.empty()) {
        message += ' ';
        message += aliases.aliasFor(event.host);
    }
    return message;
}

} // namespace

namespace dish::diagnostics {

QJsonArray interfacesJson(const std::vector<UsbInterface>& interfaces) {
    QJsonArray out;
    for (const UsbInterface& intf : interfaces) {
        QJsonArray endpoints;
        for (const UsbEndpoint& ep : intf.endpoints) {
            endpoints.append(
                QJsonObject{{QStringLiteral("address"), qtText(hexOf(&ep.address, 1))},
                            {QStringLiteral("type"), qtText(endpointTypeToken(ep.type))},
                            {QStringLiteral("maxPacketSize"), static_cast<int>(ep.maxPacketSize)},
                            {QStringLiteral("interval"), static_cast<int>(ep.interval)}});
        }
        out.append(QJsonObject{{QStringLiteral("number"), static_cast<int>(intf.number)},
                               {QStringLiteral("alternate"), static_cast<int>(intf.alternate)},
                               {QStringLiteral("class"), qtText(hexOf(&intf.interfaceClass, 1))},
                               {QStringLiteral("subclass"), qtText(hexOf(&intf.subclass, 1))},
                               {QStringLiteral("protocol"), qtText(hexOf(&intf.protocol, 1))},
                               {QStringLiteral("endpoints"), endpoints}});
    }
    return out;
}

QJsonObject captureJsonObject(const UsbHardwareFacts& hardware,
                              const std::vector<RestReport>& reports) {
    const auto hexOrNull = [](const DescriptorBytes& bytes) -> QJsonValue {
        return bytes.empty() ? QJsonValue(QJsonValue::Null) : QJsonValue(qtText(hexOf(bytes)));
    };
    QJsonArray descriptors;
    if (hardware.reportDescriptor.has_value()) {
        const auto& d = *hardware.reportDescriptor;
        descriptors.append(
            QJsonObject{{QStringLiteral("interface"), d.interfaceNumber},
                        {QStringLiteral("hex"), qtText(hexOf(d.bytes))},
                        {QStringLiteral("source"), qtText(descriptorSourceToken(d.source))}});
    }
    QJsonArray rest;
    for (const RestReport& r : reports) {
        rest.append(QJsonObject{{QStringLiteral("atMs"), static_cast<qint64>(r.atMs)},
                                {QStringLiteral("hex"), qtText(hexOf(r.bytes))}});
    }
    return {
        {QStringLiteral("format"), qtText(kCaptureFormat)},
        {QStringLiteral("device"), hexOrNull(hardware.raw.device)},
        {QStringLiteral("configuration"), hexOrNull(hardware.raw.configuration)},
        {QStringLiteral("strings"),
         QJsonObject{{QStringLiteral("manufacturer"), orNullOpt(hardware.strings.manufacturer)},
                     {QStringLiteral("product"), orNullOpt(hardware.strings.product)}}},
        {QStringLiteral("hidReportDescriptors"), descriptors},
        {QStringLiteral("restReports"), rest},
    };
}

std::string captureJsonText(const UsbHardwareFacts& hardware,
                            const std::vector<RestReport>& reports) {
    return QJsonDocument(captureJsonObject(hardware, reports))
        .toJson(QJsonDocument::Compact)
        .toStdString();
}

} // namespace dish::diagnostics

namespace dish::composer {

std::string hostAlias(std::size_t index) { return "Host " + std::to_string(index + 1); }

std::string buildDiagnosticsBundle(const BundleFacts& facts) {
    HostAliases aliases(facts.hostLabels, facts.hostAddresses);
    QJsonObject bundle{
        {QStringLiteral("bundle"), kBundleVersion},
        {QStringLiteral("createdAt"), source::isoUtc(facts.createdAtMs)},
        {QStringLiteral("app"), appJson(facts)},
        {QStringLiteral("device"), deviceJson(facts)},
        {QStringLiteral("controllerDb"), controllerDbJson(facts.controllerDb)},
    };
    if (facts.report.has_value()) {
        bundle.insert(QStringLiteral("report"), reportJson(*facts.report));
    }
    QJsonArray controllers;
    for (const BundleController& c : facts.controllers) { controllers.append(controllerJson(c)); }
    bundle.insert(QStringLiteral("controllers"), controllers);
    QJsonArray hosts;
    for (std::size_t i = 0; i < facts.hosts.size(); ++i) {
        hosts.append(hostJson(facts.hosts[i], i, aliases));
    }
    bundle.insert(QStringLiteral("hosts"), hosts);
    QJsonArray log;
    for (const BundleLogEvent& e : facts.log) {
        log.append(QJsonObject{{QStringLiteral("atMs"), static_cast<qint64>(e.atMs)},
                               {QStringLiteral("tag"), qtText(e.kind)},
                               {QStringLiteral("message"), qtText(logMessage(e, aliases))}});
    }
    bundle.insert(QStringLiteral("log"), log);
    return QJsonDocument(bundle).toJson(QJsonDocument::Indented).toStdString();
}

} // namespace dish::composer
